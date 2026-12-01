#include "framework.h"
#include "StatsEditor.h"
#include "StatsSchema.h"
#include "ReportLog.h"
#include "StatsDdl.h"

#include <atomic>
#include <string>
#include <vector>

#if T7_STATS_DUMP_ENABLED

// Reading the whole tree, without ever stalling a frame.
//
// The first attempt walked the schema recursively inside the UI hook and
// froze the game: the leaf cap stopped the writing but not the walking, and
// with emblem icons[1024], backgrounds[800] and weaponstats[100] the
// expansion runs to millions of DDL calls on the main thread.
//
// So the work is split. Planning expands the schema into a list of recipes
// and touches nothing in the game. Running then executes a bounded batch of
// those recipes per frame - a few hundred, under a millisecond budget - and
// resumes on the next one.
//
// A recipe is at most three steps, which is all the walk shapes the game's
// own code uses can express:
//
//   Member(name)              a member of the current struct
//   LeafIndex(name, index)    an element of a leaf array
//   ElementMember(index,name) a member of element `index` of a struct array
namespace
{
	using DdlGetUInt = unsigned int(__fastcall*)(void* cursor, void* context);

	const auto ReadUInt = reinterpret_cast<DdlGetUInt>(REBASE(0x24A9480));

	using stats_ddl::Cursor;
	using stats_ddl::Index;
	using stats_ddl::Name;

	// Budgets. The per-frame pair is what keeps the menu responsive.
	constexpr std::size_t kMaxRecipes = 60000;
	constexpr int kMaxPerMember = 8000;
	constexpr int kBatchSize = 400;
	constexpr ULONGLONG kFrameBudgetMs = 2;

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
		return type >= 0 && type <= 3;
	}

	struct Recipe
	{
		std::string path;
		Step steps[3];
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

	// ---- planning: schema only, no game calls --------------------------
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

	// Members of a struct that sits directly under the root.
	void planStructMembers(Job& job, const DdlMember* members, const DdlStruct& child,
		const std::string& parentPath, const Step& parentStep)
	{
		int produced = 0;
		for (int j = 0; j < child.memberCount && produced < kMaxPerMember; ++j)
		{
			const DdlMember& leaf = members[child.firstMember + j];
			if (!leaf.name || leaf.type == 10)
			{
				continue;
			}
			if (leaf.type == 8)
			{
				++job.skippedDeep;   // another struct below: past three steps
				continue;
			}
			if (!readableType(leaf.type))
			{
				++job.skippedType;
				continue;
			}

			if (leaf.count <= 1)
			{
				const Step steps[2] = { parentStep, Step{ StepKind::Member, leaf.name, 0 } };
				addRecipe(job, parentPath + "/" + leaf.name, steps, 2);
				++produced;
				continue;
			}
			for (int k = 0; k < leaf.count && produced < kMaxPerMember; ++k)
			{
				const Step steps[2] = { parentStep,
					Step{ StepKind::LeafIndex, leaf.name, k } };
				addRecipe(job, parentPath + "/" + indexed(leaf.name, k), steps, 2);
				++produced;
			}
		}
	}

	// Trees this build carries a baked schema for.
	bool hasSchema(stats_ddl::Tree tree)
	{
		switch (tree)
		{
		case stats_ddl::Tree::Mp:
		case stats_ddl::Tree::Zm:
			return true;
#ifdef T7_HAVE_CP_SCHEMA
		case stats_ddl::Tree::Cp:
			return true;
#endif
		default:
			return false;
		}
	}

	void plan(Job& job)
	{
		// plan() only runs for a tree that hasSchema() accepted.
		const DdlStruct* structs = kMpStructs;
		const DdlMember* members = kMpMembers;
		int structCount = static_cast<int>(std::size(kMpStructs));
		if (job.tree == stats_ddl::Tree::Zm)
		{
			structs = kZmStructs;
			members = kZmMembers;
			structCount = static_cast<int>(std::size(kZmStructs));
		}
#ifdef T7_HAVE_CP_SCHEMA
		else if (job.tree == stats_ddl::Tree::Cp)
		{
			structs = kCpStructs;
			members = kCpMembers;
			structCount = static_cast<int>(std::size(kCpStructs));
		}
#endif

		const DdlStruct& root = structs[0];
		for (int i = 0; i < root.memberCount; ++i)
		{
			const DdlMember& member = members[root.firstMember + i];
			if (!member.name || member.type == 10)
			{
				continue;
			}

			if (member.type != 8 && !readableType(member.type))
			{
				++job.skippedType;
				continue;
			}

			// Plain scalar.
			if (member.type != 8 && member.count <= 1)
			{
				const Step steps[1] = { Step{ StepKind::Member, member.name, 0 } };
				addRecipe(job, member.name, steps, 1);
				continue;
			}

			// Leaf array.
			if (member.type != 8)
			{
				const int limit = member.count < kMaxPerMember ? member.count : kMaxPerMember;
				for (int k = 0; k < limit; ++k)
				{
					const Step steps[1] = { Step{ StepKind::LeafIndex, member.name, k } };
					addRecipe(job, indexed(member.name, k), steps, 1);
				}
				continue;
			}

			if (member.structIndex < 0 || member.structIndex >= structCount)
			{
				continue;
			}
			const DdlStruct& child = structs[member.structIndex];

			// A single struct: its members are one step below.
			if (member.count <= 1)
			{
				planStructMembers(job, members, child, member.name,
					Step{ StepKind::Member, member.name, 0 });
				continue;
			}

			// An array of structs: the element and its member are reached
			// together, which is the shape the game itself uses.
			const int limit = member.count < kMaxPerMember ? member.count : kMaxPerMember;
			int produced = 0;
			for (int index = 0; index < limit && produced < kMaxPerMember; ++index)
			{
				const std::string elementPath = indexed(member.name, index);
				for (int j = 0; j < child.memberCount && produced < kMaxPerMember; ++j)
				{
					const DdlMember& leaf = members[child.firstMember + j];
					if (!leaf.name || leaf.type == 10)
					{
						continue;
					}
					if (leaf.type == 8)
					{
						++job.skippedDeep;
						continue;
					}
					if (!readableType(leaf.type))
					{
						++job.skippedType;
						continue;
					}

					if (leaf.count <= 1)
					{
						const Step steps[2] = {
							Step{ StepKind::Member, member.name, 0 },
							Step{ StepKind::ElementMember, leaf.name, index } };
						addRecipe(job, elementPath + "/" + leaf.name, steps, 2);
						++produced;
						continue;
					}
					for (int k = 0; k < leaf.count && produced < kMaxPerMember; ++k)
					{
						const Step steps[2] = {
							Step{ StepKind::Member, member.name, 0 },
							Step{ StepKind::ElementMemberIndex, leaf.name, index, k } };
						addRecipe(job, elementPath + "/" + indexed(leaf.name, k), steps, 2);
						++produced;
					}
				}
			}
		}
	}

	// ---- running: a bounded batch per frame ----------------------------
	bool execute(const Recipe& recipe, void* root, void* context, unsigned int* value)
	{
		Cursor cursors[3];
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
		*value = ReadUInt(parent, context);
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

		// Only a tree with a baked schema can be walked; guessing one (as an earlier
		// version did for anything that was not multiplayer) reads the wrong paths.
		if (!hasSchema(slot.tree))
		{
			setReport(slot.tree == stats_ddl::Tree::Auto
				? "the stats tree was not recognised - nothing dumped"
				: "no schema is built into this patch for that stats tree yet - nothing dumped");
			return true;
		}

		const int usedMode = slot.mode;
		g_job = Job{};
		g_job.context = slot.context;
		g_job.root = slot.root;
		g_job.tree = slot.tree;
		g_job.mode = usedMode;
		g_job.started = GetTickCount64();
		plan(g_job);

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
			if (std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S",
				std::localtime(&now)) == 0)
			{
				stamp[0] = 0;
			}
			std::fprintf(file, "# t7patch stats dump %s\n", stamp);
			std::fprintf(file, "# tree=%s mode=%d paths=%zu\n",
				stats_ddl::TreeName(g_job.tree), usedMode, g_job.recipes.size());
			std::fprintf(file, "# edit a line and feed it back through unlock_custom\n");
			std::fclose(file);
		}

		char message[160]{};
		snprintf(message, sizeof(message), "%s tree, mode %d: reading %zu paths",
			stats_ddl::TreeName(g_job.tree), usedMode, g_job.recipes.size());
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
		// A job in flight takes priority: one bounded batch per frame.
		if (g_job.active)
		{
			runBatch();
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