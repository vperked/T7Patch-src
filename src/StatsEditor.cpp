#include "framework.h"
#include "StatsEditor.h"
#include "ReportLog.h"
#include "StatsDdl.h"

#include <atomic>
#include <string>
#include <vector>

#if T7_STATS_DUMP_ENABLED

// Reading the whole tree, without ever stalling a frame.
//
// Walking the schema recursively inside the UI hook freezes the game: with
// emblem icons[1024], backgrounds[800] and weaponstats[100] the expansion
// runs to millions of DDL calls on the main thread.
//
// So the work is split. Planning expands the schema into a list of recipes
// and touches nothing in the game. Running then executes a bounded batch of
// those recipes per frame - a few hundred, under a millisecond budget - and
// resumes on the next one.
//
// A recipe is at most two steps, each one walk in a shape the game's own code
// uses:
//
//   Member(name)                          a member of the current struct
//   LeafIndex(name, index)                an element of a leaf array
//   ElementMember(index, name)            a member of element `index` of a struct array
//   ElementMemberIndex(index, name, k)    element k of an array member of that element
namespace
{
	using stats_ddl::Cursor;
	using stats_ddl::Index;
	using stats_ddl::Name;

	// Budgets. The per-frame pair is what keeps the menu responsive.
	constexpr std::size_t kMaxRecipes = 60000;
	constexpr int kMaxPerMember = 8000;
	constexpr int kBatchSize = 400;
	constexpr ULONGLONG kFrameBudgetMs = 2;
	// Roughly a frame at 60 fps between batches.
	constexpr ULONGLONG kBatchSpacingMs = 16;

	enum class StepKind : unsigned char
	{
		Member,              // walk(parent, out, 1, name)
		LeafIndex,           // walk(parent, out, 2, name, index)
		ElementMember,       // walk(arrayCursor, out, 2, index, name)
		ElementMemberIndex,  // walk(arrayCursor, out, 3, index, name, second)
	};

	struct Step
	{
		StepKind kind = StepKind::Member;
		const char* name = nullptr;
		int index = 0;
		int second = 0;
	};

	// Leaves the 32-bit unsigned getter can read: byte, ushort, uint and int.
	// A float, fixed-point or string member walks into the game's type-mismatch
	// path, and a uint64 (xuids, session ids) would come back truncated.
	bool readableType(int type)
	{
		return type >= ddl_type::Byte && type <= ddl_type::Int;
	}

	constexpr int kMaxSteps = 2;

	struct Recipe
	{
		std::string path;
		Step steps[kMaxSteps];
		int stepCount = 0;
	};

	struct Job
	{
		bool active = false;
		std::vector<Recipe> recipes;
		std::size_t next = 0;
		void* context = nullptr;
		void* root = nullptr;
		stats_ddl::Tree tree = stats_ddl::Tree::Auto;
		int mode = 0;
		int written = 0;
		int missed = 0;
		int skippedDeep = 0;
		int skippedType = 0;
		ULONGLONG started = 0;
	};

	std::atomic<bool> g_pending{ false };
	std::atomic<unsigned> g_attempts{ 0 };
	std::atomic<unsigned long long> g_nextAttemptTick{ 0 };
	constexpr unsigned kMaxAttempts = 180;
	constexpr unsigned long long kRetryIntervalMs = 1000;

	Job g_job;

	t7::StatusReport g_report{ "no dump yet", "stats: ", "stats dump: " };

	void setReport(const std::string& text)
	{
		g_report.set(text);
	}

	std::string indexed(const char* name, int index)
	{
		char suffix[24]{};
		snprintf(suffix, sizeof(suffix), "[%d]", index);
		return std::string(name) + suffix;
	}

	// Planning: schema only, no game calls.
	void addRecipe(Job& job, const std::string& path, const Step* steps, int count)
	{
		if (job.recipes.size() >= kMaxRecipes)
		{
			return;
		}
		Recipe recipe;
		recipe.path = path;
		recipe.stepCount = count;
		for (int i = 0; i < count; ++i)
		{
			recipe.steps[i] = steps[i];
		}
		job.recipes.push_back(std::move(recipe));
	}

	// True when `leaf`, a member of a struct below the root, is one the getter
	// can read; otherwise false, with the reason tallied on the job.
	bool plannableLeaf(Job& job, const DdlMember& leaf)
	{
		if (!leaf.name || leaf.type == ddl_type::Pad)
		{
			return false;
		}
		if (leaf.type == ddl_type::Struct)
		{
			++job.skippedDeep;   // another struct below: past what a recipe reaches
			return false;
		}
		if (!readableType(leaf.type))
		{
			++job.skippedType;
			return false;
		}
		return true;
	}

	// The members of `child`, a struct directly under the root member
	// `parentName`. `element` is -1 when that member is a single struct, or the
	// element of a struct array, which is reached together with its member -
	// the shape the game itself uses. `produced` caps the paths one root member
	// yields at kMaxPerMember.
	void planStructMembers(Job& job, const DdlMember* members, const DdlStruct& child,
		const char* parentName, int element, int& produced)
	{
		const Step parentStep{ StepKind::Member, parentName, 0 };
		const std::string parentPath = element < 0
			? std::string(parentName) : indexed(parentName, element);

		for (int j = 0; j < child.memberCount && produced < kMaxPerMember; ++j)
		{
			const DdlMember& leaf = members[child.firstMember + j];
			if (!plannableLeaf(job, leaf))
			{
				continue;
			}

			if (leaf.count <= 1)
			{
				const Step steps[2] = { parentStep, element < 0
					? Step{ StepKind::Member, leaf.name, 0 }
					: Step{ StepKind::ElementMember, leaf.name, element } };
				addRecipe(job, parentPath + "/" + leaf.name, steps, 2);
				++produced;
				continue;
			}
			for (int k = 0; k < leaf.count && produced < kMaxPerMember; ++k)
			{
				const Step steps[2] = { parentStep, element < 0
					? Step{ StepKind::LeafIndex, leaf.name, k }
					: Step{ StepKind::ElementMemberIndex, leaf.name, element, k } };
				addRecipe(job, parentPath + "/" + indexed(leaf.name, k), steps, 2);
				++produced;
			}
		}
	}

	void plan(Job& job, const stats_check::SchemaTables& schema)
	{
		const DdlStruct* structs = schema.structs;
		const DdlMember* members = schema.members;

		const DdlStruct& root = structs[0];
		for (int i = 0; i < root.memberCount; ++i)
		{
			const DdlMember& member = members[root.firstMember + i];
			if (!member.name || member.type == ddl_type::Pad)
			{
				continue;
			}

			const int limit = member.count < kMaxPerMember ? member.count : kMaxPerMember;
			if (member.type != ddl_type::Struct)
			{
				if (!readableType(member.type))
				{
					++job.skippedType;
				}
				else if (member.count <= 1)
				{
					// Plain scalar.
					const Step steps[1] = { Step{ StepKind::Member, member.name, 0 } };
					addRecipe(job, member.name, steps, 1);
				}
				else
				{
					// Leaf array.
					for (int k = 0; k < limit; ++k)
					{
						const Step steps[1] = { Step{ StepKind::LeafIndex, member.name, k } };
						addRecipe(job, indexed(member.name, k), steps, 1);
					}
				}
				continue;
			}

			if (member.structIndex < 0 || member.structIndex >= schema.structCount)
			{
				continue;
			}
			const DdlStruct& child = structs[member.structIndex];

			int produced = 0;
			if (member.count <= 1)
			{
				// A single struct: its members are one step below.
				planStructMembers(job, members, child, member.name, -1, produced);
				continue;
			}
			// An array of structs: every element's members.
			for (int index = 0; index < limit && produced < kMaxPerMember; ++index)
			{
				planStructMembers(job, members, child, member.name, index, produced);
			}
		}
	}

	// Running: a bounded batch per frame.
	bool execute(const Recipe& recipe, void* root, void* context, unsigned int* value)
	{
		Cursor cursors[kMaxSteps];
		void* parent = root;
		for (int i = 0; i < recipe.stepCount; ++i)
		{
			const Step& step = recipe.steps[i];
			bool ok = false;
			switch (step.kind)
			{
			case StepKind::Member:
				ok = stats_ddl::Walk(parent, cursors[i], { Name(step.name) });
				break;
			case StepKind::LeafIndex:
				ok = stats_ddl::Walk(parent, cursors[i], { Name(step.name), Index(step.index) });
				break;
			case StepKind::ElementMember:
				ok = stats_ddl::Walk(parent, cursors[i], { Index(step.index), Name(step.name) });
				break;
			case StepKind::ElementMemberIndex:
				ok = stats_ddl::Walk(parent, cursors[i],
					{ Index(step.index), Name(step.name), Index(step.second) });
				break;
			}
			// A shape the tree does not have is a miss, never a fault.
			if (!ok)
			{
				return false;
			}
			parent = cursors[i].get();
		}
		*value = stats_ddl::ReadUInt(parent, context);
		return true;
	}

	void finish(Job& job)
	{
		char message[224]{};
		snprintf(message, sizeof(message),
			"%s tree, mode %d: %d values (%d unreachable, %d too deep, %d unreadable type) "
			"in %llu ms",
			stats_ddl::TreeName(job.tree), job.mode, job.written, job.missed, job.skippedDeep,
			job.skippedType, GetTickCount64() - job.started);
		setReport(message);
		job = Job{};
	}

	void runBatch()
	{
		Job& job = g_job;
		std::FILE* file = std::fopen(STATS_DUMP_NAME, "a");
		if (!file)
		{
			setReport("could not append to " STATS_DUMP_NAME);
			job = Job{};
			return;
		}

		const ULONGLONG deadline = GetTickCount64() + kFrameBudgetMs;
		int done = 0;
		while (job.next < job.recipes.size() && done < kBatchSize)
		{
			const Recipe& recipe = job.recipes[job.next++];
			unsigned int value = 0;
			if (execute(recipe, job.root, job.context, &value))
			{
				std::fprintf(file, "%s=%u\n", recipe.path.c_str(), value);
				++job.written;
			}
			else
			{
				++job.missed;
			}
			++done;

			// Checked every 64 entries: a clock read per leaf would cost more
			// than the walk it is guarding.
			if ((done & 63) == 0 && GetTickCount64() >= deadline)
			{
				break;
			}
		}
		std::fclose(file);

		if (job.next >= job.recipes.size())
		{
			finish(job);
		}
	}

	// Sets a job up; false means the tree is not there yet.
	bool startJob()
	{
		// `statsmode` picks the tree; auto dumps whatever the game is in.
		const stats_ddl::Tree want = stats_ddl::TargetTree().load();
		stats_ddl::TreeSlot slot;
		if (!stats_ddl::FindTree(want, slot))
		{
			setReport(want == stats_ddl::Tree::Auto
				? std::string("waiting for the stats tree")
				: std::string("waiting for the ") + stats_ddl::TreeName(want) +
					" stats tree - play or open that mode once so the game loads it");
			return false;
		}

		// Only a tree with a baked schema can be walked; guessing one reads the
		// wrong paths.
		stats_check::SchemaTables schema;
		if (!stats_ddl::SchemaFor(slot.tree, schema))
		{
			setReport(slot.tree == stats_ddl::Tree::Auto
				? "the stats tree was not recognised - nothing dumped"
				: "no schema is built into this patch for that stats tree yet - nothing dumped");
			return true;
		}

		g_job = Job{};
		g_job.context = slot.context;
		g_job.root = slot.root;
		g_job.tree = slot.tree;
		g_job.mode = slot.mode;
		g_job.started = GetTickCount64();
		plan(g_job, schema);

		if (g_job.recipes.empty())
		{
			setReport("the schema produced no paths - nothing to read");
			g_job = Job{};
			return true;
		}

		if (std::FILE* file = std::fopen(STATS_DUMP_NAME, "w"))
		{
			const std::time_t now = std::time(nullptr);
			char stamp[32]{};
			const std::tm* local = std::localtime(&now);
			if (!local || std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", local) == 0)
			{
				stamp[0] = 0;
			}
			std::fprintf(file, "# t7patch stats dump %s\n", stamp);
			std::fprintf(file, "# tree=%s mode=%d paths=%zu\n",
				stats_ddl::TreeName(g_job.tree), g_job.mode, g_job.recipes.size());
			std::fprintf(file, "# edit a line and feed it back through unlock_custom\n");
			std::fclose(file);
		}

		char message[160]{};
		snprintf(message, sizeof(message), "%s tree, mode %d: reading %zu paths",
			stats_ddl::TreeName(g_job.tree), g_job.mode, g_job.recipes.size());
		setReport(message);
		g_job.active = true;
		return true;
	}
}

namespace stats_editor
{
	void Request(Mode mode)
	{
		if (mode == Mode::Off)
		{
			g_pending.store(false, std::memory_order_release);
			return;
		}
		g_pending.store(true, std::memory_order_release);
		g_attempts.store(0, std::memory_order_release);
		g_nextAttemptTick.store(0, std::memory_order_release);
	}

	void DrainPending()
	{
		// A job in flight takes priority: one bounded batch per frame. This is
		// called for every UI string, many times a frame, so "per frame" is
		// enforced by the clock rather than assumed, or the 2 ms budget would be
		// spent once per call.
		if (g_job.active)
		{
			static ULONGLONG nextBatch = 0;
			const ULONGLONG now = GetTickCount64();
			if (now >= nextBatch)
			{
				nextBatch = now + kBatchSpacingMs;
				runBatch();
			}
			return;
		}

		if (!g_pending.load(std::memory_order_acquire))
		{
			return;
		}

		const unsigned long long now = GetTickCount64();
		if (now < g_nextAttemptTick.load(std::memory_order_acquire))
		{
			return;
		}
		g_nextAttemptTick.store(now + kRetryIntervalMs, std::memory_order_release);

		if (startJob())
		{
			g_pending.store(false, std::memory_order_release);
			return;
		}
		if (g_attempts.fetch_add(1, std::memory_order_acq_rel) + 1 >= kMaxAttempts)
		{
			g_pending.store(false, std::memory_order_release);
			setReport("gave up - the stats tree never appeared");
		}
	}

	std::string LastReport()
	{
		return g_report.get();
	}
}

#endif // T7_STATS_DUMP_ENABLED