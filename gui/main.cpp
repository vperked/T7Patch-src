// T7 Patch settings: the window for everything the patch reads out of
// t7patch.conf, plus the button that puts the patch into the game.
//
// The patch itself is T7Patch.dll, which has to be running inside
// BlackOps3.exe: its DllMain does nothing, so this window loads it and calls
// zbr_run_gamemode_lui() once the game is ready (see gui/inject.cpp). After
// that the patch re-reads t7patch.conf whenever its timestamp changes, so a
// change here lands in a running game within a second.
//
// Everything is drawn by hand on a flat dark ground - GDI+ for the
// anti-aliased shapes, GDI for text, hairlines instead of boxes. The only
// real child controls are the two text fields.

#include "config.h"
#include "inject.h"
#include "theme.h"
#include "update.h"
#include "util.h"
#include "StatNames.h"
#include "StatNamesCp.h"
#include "version.h"   // written by build.ps1

#include <shellapi.h>
#include <windowsx.h>

// Declared only for newer SDK targets; handled when the OS sends it and
// ignored otherwise.
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{
	using util::narrow;
	using util::Stopwatch;
	using util::widen;

	// The version comes from build\version.h, which build.ps1 writes from
	// ZBR_VERSION_FULL in src/framework.h, so it cannot fall behind the release
	// and make the update check report an update that is not there.
#define T7_WIDE_STR2(x) L"" #x
#define T7_WIDE_STR(x) T7_WIDE_STR2(x)
	constexpr const wchar_t* kVersionLabel =
		L"Version " T7_WIDE_STR(T7_VER_MAJOR) L"." T7_WIDE_STR(T7_VER_MINOR) L" · updated by perked";

	// Layout is in logical pixels at 96 DPI; scale() converts to the monitor.
	constexpr int kWindowWidth = 600;
	constexpr int kWindowHeight = 672;

	// One left margin and one right edge for every row of content, so the
	// three tabs line up with each other and with the header and footer.
	constexpr int kMargin = 32;
	constexpr int kRight = kWindowWidth - kMargin;

	// The editor list: how many stat rows are drawn at once.
	constexpr int kStatRows = 6;

	constexpr int kEditName = 1001;
	constexpr int kEditPassword = 1002;
	constexpr int kEditSearch = 1003;
	constexpr int kEditValue = 1004;
	constexpr int kEditLevel = 1005;
	constexpr int kEditPrestige = 1006;
	constexpr int kEditSpins = 1008;

	// The patch never queues more than this many factory spins in one run
	// (kMaximumSpins in src/LootSpin.cpp).
	constexpr unsigned long long kMaxSpins = 1000;

	// Every stat the editor writes lands in a `statvalue` member, which the
	// baked schema records as a 32-bit uint (src/StatsSchema.h). That is the
	// ceiling when the game itself has no tighter one, and it is also why the
	// boxes cannot go through `long` (32 bits signed on Windows).
	constexpr unsigned long long kStatValueMax = 4294967295ull;
	// The game's own progression caps, shown in the hint and enforced on Apply.
	// Prestige 11 is Prestige Master. Per-mode level limits are in LevelTable.
	constexpr unsigned long long kMaxPrestige = 11;
	// Highest raw `rank` / `paragon_rank` in any mode (multiplayer 0..54,
	// zombies 0..964), for the stats list's bounds; Set level uses LevelTable.
	constexpr unsigned long long kMaxRankIndex = 54;
	constexpr unsigned long long kMaxParagonRankIndex = 964;

	// The game's rank tables, read out of the September 2026 build's loaded
	// gamedata/tables/<mode>/<mode>_ranktable.csv and _paragonranktable.csv.
	//
	// What the stats mean, which is not what their names suggest:
	//   rank            0-based row of the rank table (level 1 is rank 0)
	//   rankxp          TOTAL XP, and the game recomputes rank from it
	//   paragon_rank    0-based Prestige Master row (its first level is
	//                   rankCount + 1: 36 in zombies, 56 in multiplayer)
	//   paragon_rankxp  TOTAL Prestige Master XP; paragon_rank follows it
	// So a level only sticks when its XP is written with it: writing
	// paragon_rank 943 with paragon_rankxp 0 comes back as the first Prestige
	// Master level.
	struct LevelTable
	{
		const unsigned* rankMinXp;    // XP at the start of each regular level
		int rankCount;                // regular levels 1..rankCount
		unsigned rankCapXp;           // XP at the top of the last regular level
		unsigned paragonStepXp;       // XP per Prestige Master level; 0 = none
		int paragonCount;             // Prestige Master rows 0..paragonCount-1

		constexpr int maxLevel() const { return rankCount + paragonCount; }
	};

	constexpr unsigned kZmRankMinXp[] = {
		0, 3300, 13743, 29260, 48709, 71372, 96752, 124486, 154295, 185962,
		219308, 254189, 290480, 328077, 366890, 406841, 447861, 489888, 532868, 576752,
		621496, 667060, 713407, 760505, 808322, 856831, 906004, 955819, 1006252, 1057283,
		1108892, 1161060, 1213771, 1267008, 1320756,
	};
	constexpr unsigned kMpRankMinXp[] = {
		0, 4000, 8600, 13800, 19600, 26000, 33000, 40600, 48800, 57600,
		67200, 77600, 88800, 100800, 113600, 127200, 141600, 156800, 172800, 189600,
		207200, 225600, 244800, 264800, 285600, 307200, 329600, 352800, 376800, 401600,
		427200, 454000, 482000, 511200, 541600, 573200, 606000, 640000, 675200, 711600,
		749200, 788000, 828000, 869200, 911600, 955200, 1000000, 1046000, 1093200, 1141600,
		1191200, 1242000, 1294000, 1347200, 1401600,
	};
	constexpr unsigned kCpRankMinXp[] = {
		0, 6000, 14858, 26235, 39416, 54972, 72463, 92442, 114957, 140050,
		167260, 197123, 229673, 264440, 301455, 341244, 383834, 429249, 477514, 528651,
	};

	constexpr LevelTable kZmLevels{ kZmRankMinXp, 35, 1375000, 54244, 965 };   // 1..1000
	constexpr LevelTable kMpLevels{ kMpRankMinXp, 55, 1457200, 55600, 945 };   // 1..1000
	constexpr LevelTable kCpLevels{ kCpRankMinXp, 20, 581651, 0, 0 };          // 1..20
	static_assert(std::size(kZmRankMinXp) == 35 && kZmLevels.maxLevel() == 1000);
	static_assert(std::size(kMpRankMinXp) == 55 && kMpLevels.maxLevel() == 1000);
	static_assert(std::size(kCpRankMinXp) == 20 && kCpLevels.maxLevel() == 20);

	// What the patch assumes when t7patch.conf does not say.
	constexpr const char* kDefaultPlayerName = "Unknown Soldier";

	constexpr UINT WM_INJECT_DONE = WM_APP + 1;
	constexpr UINT WM_UPDATE_DONE = WM_APP + 2;
	constexpr UINT WM_INSTALL_DONE = WM_APP + 3;

	// Which stats tree the editor is pointed at. The patch has a statsmode
	// key with the same three choices, written on Apply so the value lands
	// in the tree whose names you were reading. Indexes kStatsTrees.
	enum class StatsTree
	{
		Zombies,
		Multiplayer,
		Campaign,
	};

	// Level and prestige. Both are ordinary playerstatslist entries, but
	// nobody would find them: prestige is stored as `plevel`, not under any
	// name containing the word. Indices differ per tree; -1 = the tree has no
	// such stat (zombies has no hasprestiged, campaign no Prestige Master
	// levels).
	struct RankStats
	{
		int rank;
		int prestige;
		int rankXp;
		int hasPrestiged;
		int paragonRank;
		int paragonRankXp;
	};

	// Everything that differs between the three stats trees.
	struct StatsTreeInfo
	{
		const wchar_t* label;
		const char* mode;            // the statsmode value the patch understands
		const char* const* names;    // playerstatslist names in index order
		int nameCount;
		RankStats rank;
		const LevelTable* levels;
	};

	constexpr StatsTreeInfo kStatsTrees[] = {
		{ L"Zombies", "zm", kZmStatNames, static_cast<int>(std::size(kZmStatNames)),
			RankStats{ 23, 18, 2, -1, 226, 227 }, &kZmLevels },
		{ L"Multiplayer", "mp", kMpStatNames, static_cast<int>(std::size(kMpStatNames)),
			RankStats{ 641, 637, 642, 129, 611, 612 }, &kMpLevels },
		{ L"Campaign", "cp", kCpStatNames, static_cast<int>(std::size(kCpStatNames)),
			RankStats{ 303, 300, 304, 89, -1, -1 }, &kCpLevels },
	};

	constexpr int kStatsTreeCount = static_cast<int>(std::size(kStatsTrees));

	const StatsTreeInfo& treeInfo(StatsTree tree)
	{
		return kStatsTrees[static_cast<int>(tree)];
	}

	// In tab-strip order; IdTabSetup..IdTabFactory follow the same order.
	enum class Tab
	{
		Setup,
		Unlocks,
		Stats,
		Maps,
		Factory,
	};

	constexpr int kTabCount = 5;

	enum WidgetId
	{
		IdNone = 0,
		IdTabSetup,
		IdTabUnlocks,
		IdTabStats,
		IdTabMaps,
		IdTabFactory,
		IdMapApply,
		IdInject,
		IdFriends,
		IdMods,
		IdAuto,
		IdAutoUpdate,
		IdAutoReload,
		IdUnlock,
		IdWriteItems,
		IdWriteLevels,
		IdWritePro,
		IdWriteCamos,
		IdWriteBits,
		IdWriteMusic,
		IdWriteMarket,
		IdWriteMissions,
		IdWriteHistory,
		IdWriteProfile,
		IdUpdate,
		IdSave,
		IdClose,
		IdTree,        // which stats tree the names belong to
		IdApplyStat,
		IdSetRank,
		IdSpin,
		IdSpinStop,
		IdStatRow,     // + row offset, see kStatRowBase
	};

	constexpr int kStatRowBase = 1000;
	// Map picker rows and the six per-map stats, on the Maps tab.
	constexpr int kMapRowBase = 2000;
	constexpr int kMapStatRowBase = 3000;

	// True when `id` is one of the `count` row widgets numbered from `base`.
	bool isRow(int id, int base, int count)
	{
		return id >= base && id < base + count;
	}

	enum class WidgetKind
	{
		TabStop,
		Switch,
		Hero,
		Chip,
		Button,
	};

	struct Widget
	{
		WidgetId id;
		WidgetKind kind;
		RECT bounds{};
		std::wstring label;
		bool primary = false;
	};

	// One line in the activity box.
	enum class Result
	{
		Info,     // happened, nothing to time or fail
		Ok,       // an action that worked
		Failed,   // an action that did not, with the reason in the text
	};

	struct Activity
	{
		std::wstring text;
		Result result = Result::Info;
		bool timed = false;
		unsigned ms = 0;
		SYSTEMTIME at{};
	};

	// Per-map zombies stats
	//
	// playerstatsbymap[map]/stats[stat]/statvalue, where both indices come
	// from the zombies DDL's own enums (maps_e and mapsstats_e, read out of
	// the live asset). The list below is those enums in order - the index IS
	// the position, so do not reorder either array.
	//
	// The friendly names are what players call the maps and are what the
	// window shows; the raw zm_ names tie each row to its maps_e entry.
	struct ZmMap
	{
		const char* id;
		const wchar_t* name;
	};

	constexpr ZmMap kZmMaps[] = {
		{ "zm_zod",        L"Shadows of Evil" },
		{ "zm_factory",    L"The Giant" },
		{ "zm_castle",     L"Der Eisendrache" },
		{ "zm_island",     L"Zetsubou No Shima" },
		{ "zm_stalingrad", L"Gorod Krovi" },
		{ "zm_genesis",    L"Revelations" },
		{ "zm_asylum",     L"Verruckt" },
		{ "zm_cosmodrome", L"Ascension" },
		{ "zm_moon",       L"Moon" },
		{ "zm_prototype",  L"Nacht der Untoten" },
		{ "zm_sumpf",      L"Shi No Numa" },
		{ "zm_temple",     L"Shangri-La" },
		{ "zm_theater",    L"Kino der Toten" },
		{ "zm_tomb",       L"Origins" },
	};

	constexpr const wchar_t* kZmMapStats[] = {
		L"score",
		L"games played",
		L"rounds survived",
		L"highest round",
		L"time played",
		L"downs",
	};

	constexpr int kMapCount = static_cast<int>(std::size(kZmMaps));
	constexpr int kMapStatCount = static_cast<int>(std::size(kZmMapStats));

	// Lines drawn in the box, and how many entries are kept behind it.
	constexpr int kActivityLines = 5;
	constexpr std::size_t kActivityMax = 400;

	// Every rectangle the window draws into, so both paint passes and the hit
	// testing agree. Filled in by layout().
	struct Layout
	{
		RECT title{}, version{}, tabSetup{}, tabUnlocks{}, tabStats{}, tabMaps{}, tabFactory{};
		RECT headerRule{};

		// Factory
		RECT factoryIntro{}, factorySteps[3]{}, factoryRule{};
		RECT spinsLabel{}, spinsField{}, spinsHint{};
		// Maps
		RECT mapsIntro{}, mapListLabel{}, mapStatListLabel{};
		RECT mapRows[kMapCount]{}, mapStatRows[kMapStatCount]{};
		RECT mapValueRule{}, mapValueLabel{}, mapValueField{}, mapHint{};

		// Setup
		RECT stateDot{}, stateLine{}, gateLine{}, setupRule1{};
		RECT nameLabel{}, nameHint{}, nameField{};
		RECT passwordLabel{}, passwordHint{}, passwordField{}, setupRule2{};
		RECT optionLabels[5]{}, optionHints[5]{};

		// Unlocks
		RECT heroHint{}, unlockRule{}, writeLabel{}, writeHint{};
		RECT writeRows[9]{};
		RECT actionRule{};

		// Stats editor
		RECT statsIntro{}, searchLabel{}, searchField{}, treeChip{}, listRule{};
		RECT statRows[kStatRows]{};
		RECT valueRule{}, valueLabel{}, valueField{}, statHint{};
		RECT rankRule{}, levelLabel{}, levelField{}, prestigeLabel{}, prestigeField{};

		// Shared footer
		RECT footerRule{}, unsaved{};
		RECT activityLabel{}, activityBox{}, activityLines[kActivityLines]{};
	};

	struct Ui
	{
		HWND window = nullptr;
		HWND nameField = nullptr;
		HWND passwordField = nullptr;
		HBRUSH fieldBrush = nullptr;
		// Kept between paints and rebuilt only when the client size changes:
		// every hover repaints, and a full-window bitmap each time adds up.
		HBITMAP backBuffer = nullptr;
		SIZE backBufferSize{};

		HFONT fontTitle = nullptr;
		HFONT fontHero = nullptr;
		HFONT fontBody = nullptr;
		HFONT fontTab = nullptr;
		HFONT fontMicro = nullptr;
		HFONT fontLabel = nullptr;
		HFONT fontSub = nullptr;

		int dpi = 96;
		Tab tab = Tab::Setup;
		Layout box;
		std::vector<Widget> widgets;
		WidgetId hovered = IdNone;
		WidgetId pressed = IdNone;
		POINT lastClick{};

		cfg::Config config;
		std::uint64_t lastModified = 0;

		bool friendsOnly = true;
		bool autoInstallMods = false;
		bool autoInject = false;
		bool autoUpdate = false;
		// Watch the DLL on disk and hot-swap a new build into the running game.
		// A development convenience, so the Setup row says as much and it stays
		// off until asked for.
		bool autoReload = false;

		// What a stats write should touch.
		bool writeItems = true;
		bool writeLevels = true;
		bool writePro = true;
		bool writeBits = true;
		bool writeMusic = true;
		// Both off by default: they reach much further into the tree than the
		// categories above.
		bool writeCamos = false;
		bool writeMissions = false;
		// Black market cosmetics (unlock_blackmarket). On, like the patch's
		// own default for a config without the key.
		bool writeMarket = true;
		// Faked career counters, also through unlock_custom.
		bool fakeHistory = false;

		std::wstring patchDll;
		inject::Status patch;
		bool injecting = false;
		// Close was asked for while injecting; done once it finishes.
		bool closeWhenInjected = false;
		// The injection in flight is replacing a patch already running.
		bool replacing = false;
		Stopwatch injectWatch;   // spans startInjection -> WM_INJECT_DONE
		bool injectWhenGameAppears = false;
		unsigned long lastTriedPid = 0;
		// Last-seen write stamp of ui.patchDll. When auto-inject is on and a
		// patch is already live, a change here means a new build landed on
		// disk, so the timer hot-swaps it into the running game. Rebased on
		// every injection so a swap never immediately re-triggers itself.
		std::uint64_t patchDllStamp = 0;
		// A build in progress is a file still being written. These hold the
		// stamp of a change we have seen but not acted on yet, and how many
		// ticks it has sat unchanged, so a half-linked image is never mapped.
		std::uint64_t patchDllPending = 0;
		int patchDllStableTicks = 0;
		// How many consecutive ticks the gate has been open. Measured against
		// the live game: uiRunning (s_runningUILevel) is 1 at the menu and 0 in
		// a match, so ready() already keeps a swap out of a match - but a swap
		// queued during one would otherwise fire the instant the player got
		// back to the menu, which is the match/menu transition where the lobby
		// object is remade and the stale-vtable hazard lives. Waiting for the
		// gate to settle keeps the swap away from that moment.
		int gateReadyTicks = 0;

		// Stats editor
		HWND searchField = nullptr;
		HWND valueField = nullptr;
		HWND levelField = nullptr;
		HWND prestigeField = nullptr;
		HWND spinsField = nullptr;
		StatsTree statsTree = StatsTree::Zombies;   // which name table is in use
		int statScroll = 0;               // first visible match
		int statSelected = -1;            // index into the name table
		int mapSelected = 0;              // Maps tab: which map
		int mapStatSelected = 3;          // Maps tab: highest round by default
		std::vector<int> statMatches;     // indices matching the search
		// Lower-cased copies of the name table in view. Built once per tree
		// rather than re-lowering 763 names on every keystroke.
		std::vector<std::string> statSearchKeys;
		std::vector<int> commonStats;     // the shortlist, resolved for this tree
		StatsTree statSearchKeysTree = StatsTree::Zombies;
		bool statSearchKeysValid = false;

		std::vector<Activity> activity;
		int activityScroll = 0;   // 0 = pinned to the newest line
		// hasUnsavedChanges() reads both edit boxes and rescans the config,
		// so it is answered from here during paint and refreshed on the timer
		// and after anything that could change it.
		bool unsavedCache = false;
		std::wstring unlockLog;
		// Watchdog: the patch only reports through its log, so a requested
		// write that produces no line within a few seconds did not happen.
		bool writeWatchArmed = false;
		Stopwatch writeWatch;
		// Answers read from the log so far; the watchdog compares counts, so
		// two identical answers in a row still count as an answer.
		unsigned long long unlockLogLines = 0;
		unsigned long long writeWatchLines = 0;
		// How far into the log has been read.
		std::uint64_t unlockLogOffset = 0;
		std::uint64_t unlockLogStamp = 0;
		std::wstring unlockLogPath;

		// Update check
		bool updateAvailable = false;
		std::wstring updateLatest;
		std::wstring updateUrl;
	};

	Ui ui;

	int scale(int value)
	{
		return MulDiv(value, ui.dpi, 96);
	}

	RECT makeRect(int left, int top, int right, int bottom)
	{
		return RECT{ scale(left), scale(top), scale(right), scale(bottom) };
	}

	// The nth of three equal segments across a control.
	RECT statsSegment(const RECT& bounds, int index)
	{
		const int width = bounds.right - bounds.left;
		const int from = bounds.left + (width * index) / kStatsTreeCount;
		const int to = bounds.left + (width * (index + 1)) / kStatsTreeCount;
		return RECT{ from, bounds.top, to, bounds.bottom };
	}

	bool inside(const RECT& bounds, POINT point)
	{
		return point.x >= bounds.left && point.x < bounds.right &&
			point.y >= bounds.top && point.y < bounds.bottom;
	}

	std::wstring fieldText(HWND field)
	{
		const int length = GetWindowTextLengthW(field);
		if (length <= 0)
		{
			return {};
		}
		std::wstring out(static_cast<std::size_t>(length) + 1, L'\0');
		GetWindowTextW(field, out.data(), length + 1);
		out.resize(static_cast<std::size_t>(length));
		return out;
	}

	// Fonts and layout
	HFONT createFont(int points, int weight)
	{
		LOGFONTW desc{};
		desc.lfHeight = -MulDiv(points, ui.dpi, 72);
		desc.lfWeight = weight;
		desc.lfQuality = CLEARTYPE_QUALITY;
		desc.lfCharSet = DEFAULT_CHARSET;
		lstrcpynW(desc.lfFaceName, L"Segoe UI", LF_FACESIZE);
		return CreateFontIndirectW(&desc);
	}

	void createFonts()
	{
		ui.fontTitle = createFont(12, FW_SEMIBOLD);
		ui.fontHero = createFont(13, FW_SEMIBOLD);
		ui.fontBody = createFont(10, FW_NORMAL);
		ui.fontTab = createFont(9, FW_SEMIBOLD);
		ui.fontLabel = createFont(9, FW_SEMIBOLD);
		ui.fontMicro = createFont(7, FW_SEMIBOLD);
		ui.fontSub = createFont(8, FW_NORMAL);
	}

	void destroyFonts()
	{
		for (HFONT* font : { &ui.fontTitle, &ui.fontHero, &ui.fontBody,
			&ui.fontTab, &ui.fontLabel, &ui.fontMicro, &ui.fontSub })
		{
			if (*font)
			{
				DeleteObject(*font);
				*font = nullptr;
			}
		}
	}

	std::wstring patchStateText()
	{
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			return L"The patch is running in your game";
		case inject::State::PatchNotLoaded:
			return L"Black Ops III is running without the patch";
		case inject::State::GameNotRunning:
		default:
			return L"Black Ops III is not running";
		}
	}

	// The second line under the state: what the tool is waiting for, in words
	// a player can act on. The patch can only start once the game is far
	// enough along, so each condition gets its own plain sentence.
	std::wstring patchStateDetail()
	{
		if (ui.patch.state == inject::State::PatchLoaded)
		{
			return L"Everything here takes effect within a second.";
		}
		if (ui.patch.state == inject::State::GameNotRunning)
		{
			return L"Start the game and the patch goes in on its own.";
		}

		const inject::Gate& gate = ui.patch.gate;
		if (!gate.buildSupported)
		{
			return L"This version of the game is not one the patch knows.";
		}
		if (!gate.oldEnough)
		{
			return L"The game is still starting up…";
		}
		if (!gate.hasWindow)
		{
			return L"Waiting for the game window…";
		}
		if (!gate.lobbyReady)
		{
			return L"Waiting for the game to go online…";
		}
		if (!gate.uiRunning)
		{
			return L"Waiting for the main menu…";
		}
		return L"Ready — the patch can go in now.";
	}

	// Where a saved change lands, given the state of the game.
	std::wstring describeTarget()
	{
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			return L"The patch is running — this takes effect right away.";
		case inject::State::PatchNotLoaded:
			return L"The game is running without the patch — turn it on in Setup.";
		case inject::State::GameNotRunning:
		default:
			return L"Saved for the next time you start the game.";
		}
	}

	std::wstring injectButtonLabel()
	{
		if (ui.injecting)
		{
			return ui.replacing ? L"Reloading…" : L"Starting…";
		}
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			return L"Reload build";
		case inject::State::PatchNotLoaded:
			return L"Turn on patch";
		case inject::State::GameNotRunning:
		default:
			return ui.injectWhenGameAppears ? L"Waiting for game…" : L"Start game";
		}
	}

	const char* const* statNames()
	{
		return treeInfo(ui.statsTree).names;
	}

	int statNameCount()
	{
		return treeInfo(ui.statsTree).nameCount;
	}

	// The statsmode value the patch understands for the current tree.
	const char* statsTreeKey()
	{
		return treeInfo(ui.statsTree).mode;
	}

	std::wstring statsTreeLabel(StatsTree tree)
	{
		return treeInfo(tree).label;
	}

	std::string lowered(const std::string& text)
	{
		std::string out = text;
		for (char& c : out)
		{
			c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
		}
		return out;
	}

	// The stats most people actually want, in plain words
	//
	// The engine's own names are what the list holds - `plevel` is prestige,
	// `rankxp` is progress to the next level - so nobody would find them by
	// searching. These are matched by raw name against whichever tree is in
	// view, so each one only appears where it exists: no wins in zombies, no
	// downs in multiplayer, and the indices differ per tree on their own.
	//
	// With the search box empty this is the whole list. Type anything and
	// the full table comes back.
	//
	// `lowest`/`highest` are enforced on Apply and are what the hint prints,
	// so the number on screen and the number allowed cannot drift apart.
	// `note` is for anything a range cannot say, like the unit.
	struct CommonStat
	{
		const char* raw;
		const wchar_t* label;
		const wchar_t* note;
		unsigned long long lowest;
		unsigned long long highest;
	};

	constexpr CommonStat kCommonStats[] = {
		{ "rank",              L"Rank",                  L"level minus 1; follows rankxp, so use Set level", 0, kMaxRankIndex },
		{ "plevel",            L"Prestige",              L"11 is Prestige Master", 0, kMaxPrestige },
		{ "rankxp",            L"Total XP",              L"sets the level", 0, kStatValueMax },
		{ "paragon_rank",      L"Prestige Master rank",  L"0 is the first PM level; follows paragon_rankxp, so use Set level", 0, kMaxParagonRankIndex },
		{ "kills",             L"Kills",                 L"",           0, kStatValueMax },
		{ "deaths",            L"Deaths",                L"",           0, kStatValueMax },
		{ "headshots",         L"Headshots",             L"",           0, kStatValueMax },
		{ "assists",           L"Assists",               L"",           0, kStatValueMax },
		{ "downs",             L"Downs",                 L"",           0, kStatValueMax },
		{ "revives",           L"Revives",               L"",           0, kStatValueMax },
		{ "wins",              L"Wins",                  L"",           0, kStatValueMax },
		{ "losses",            L"Losses",                L"",           0, kStatValueMax },
		{ "ties",              L"Ties",                  L"",           0, kStatValueMax },
		{ "score",             L"Score",                 L"",           0, kStatValueMax },
		{ "career_score",      L"Career score",          L"",           0, kStatValueMax },
		{ "time_played_total", L"Time played",           L"in seconds", 0, kStatValueMax },
		{ "killsconfirmed",    L"Kills confirmed",       L"",           0, kStatValueMax },
		{ "captures",          L"Captures",              L"",           0, kStatValueMax },
		{ "defends",           L"Defends",               L"",           0, kStatValueMax },
		{ "suicides",          L"Suicides",              L"",           0, kStatValueMax },
		{ "teamkills",         L"Team kills",            L"",           0, kStatValueMax },
		{ "hits",              L"Shots hit",             L"",           0, kStatValueMax },
		{ "misses",            L"Shots missed",          L"",           0, kStatValueMax },
	};

	// The curated entry for a stat by its engine name, or nullptr when it is
	// not one of them.
	const CommonStat* commonNamed(const char* raw)
	{
		for (const CommonStat& entry : kCommonStats)
		{
			if (std::strcmp(entry.raw, raw) == 0)
			{
				return &entry;
			}
		}
		return nullptr;
	}

	// The same, for an index into the tree in view.
	const CommonStat* commonFor(int index)
	{
		if (index < 0 || index >= statNameCount())
		{
			return nullptr;
		}
		return commonNamed(statNames()[index]);
	}

	struct Bounds
	{
		unsigned long long lowest = 0;
		unsigned long long highest = kStatValueMax;
	};

	// What Apply will accept for a stat: the game's cap where one is known,
	// the member's own width otherwise.
	Bounds boundsFor(int index)
	{
		if (const CommonStat* common = commonFor(index))
		{
			return Bounds{ common->lowest, common->highest };
		}
		return Bounds{};
	}

	Bounds boundsNamed(const char* raw, unsigned long long fallbackMax)
	{
		if (const CommonStat* common = commonNamed(raw))
		{
			return Bounds{ common->lowest, common->highest };
		}
		return Bounds{ 0, fallbackMax };
	}

	// Highest playerstatslist index the editor will offer: the last one in the
	// tree in view. The patch refuses an index the live array does not have,
	// so this only stops the editor offering rows that could never be written.
	int maxStatIndex()
	{
		return statNameCount() - 1;
	}

	bool isRawIndex(int index)
	{
		return index >= statNameCount();
	}

	// Name for a row, or a placeholder when it is an index with no name.
	std::wstring statLabel(int index)
	{
		if (const CommonStat* common = commonFor(index))
		{
			return common->label;
		}
		if (isRawIndex(index))
		{
			wchar_t raw[64]{};
			_snwprintf(raw, 63, L"stat %d (no name in this list)", index);
			return raw;
		}
		wchar_t wide[128]{};
		MultiByteToWideChar(CP_UTF8, 0, statNames()[index], -1, wide, 127);
		return wide;
	}

	// The search keys for the tree in view, rebuilt only when it changes.
	const std::vector<std::string>& statSearchKeys()
	{
		if (!ui.statSearchKeysValid || ui.statSearchKeysTree != ui.statsTree)
		{
			const char* const* names = statNames();
			const int count = statNameCount();
			ui.statSearchKeys.clear();
			ui.statSearchKeys.reserve(static_cast<std::size_t>(count));
			for (int i = 0; i < count; ++i)
			{
				ui.statSearchKeys.push_back(lowered(names[i]));
			}
			// Resolve the plain-English shortlist for this tree at the same
			// time, in kCommonStats order.
			ui.commonStats.clear();
			for (const CommonStat& entry : kCommonStats)
			{
				const auto found = std::find_if(names, names + count,
					[&](const char* name) { return std::strcmp(name, entry.raw) == 0; });
				if (found != names + count)
				{
					ui.commonStats.push_back(static_cast<int>(found - names));
				}
			}
			ui.statSearchKeysTree = ui.statsTree;
			ui.statSearchKeysValid = true;
		}
		return ui.statSearchKeys;
	}

	// Recomputes which stats match the search box.
	void refilterStats()
	{
		const std::string needle = lowered(narrow(fieldText(ui.searchField)));
		const std::vector<std::string>& keys = statSearchKeys();   // also resolves commonStats
		ui.statMatches.clear();

		if (needle.empty())
		{
			// Nothing typed: the ones people actually want, in plain words.
			ui.statMatches = ui.commonStats;
			ui.statScroll = 0;
			return;
		}

		// A plain number also reaches the stat at that index, listed first.
		int typedIndex = -1;
		if (needle.find_first_not_of("0123456789") == std::string::npos)
		{
			const long typed = strtol(needle.c_str(), nullptr, 10);
			if (typed >= 0 && typed <= maxStatIndex())
			{
				typedIndex = static_cast<int>(typed);
				ui.statMatches.push_back(typedIndex);
			}
		}
		const int count = static_cast<int>(keys.size());
		for (int i = 0; i < count; ++i)
		{
			if (i != typedIndex && keys[i].find(needle) != std::string::npos)
			{
				ui.statMatches.push_back(i);
			}
		}
		if (ui.statScroll < 0 || ui.statScroll > static_cast<int>(ui.statMatches.size()) - 1)
		{
			ui.statScroll = 0;
		}
	}

	// Shows or hides an edit control and fits it inside the field box drawn
	// for it. Before createWindow has made the controls there is nothing to do.
	void placeField(HWND field, const RECT& box, bool visible)
	{
		if (!field)
		{
			return;
		}
		ShowWindow(field, visible ? SW_SHOW : SW_HIDE);
		const int pad = scale(12);
		MoveWindow(field, box.left + pad, box.top + scale(7),
			(box.right - box.left) - pad * 2, (box.bottom - box.top) - scale(14), TRUE);
		SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
	}

	void layout()
	{
		Layout& box = ui.box;

		// Header: wordmark, version, the tabs, one hairline.
		box.title = makeRect(kMargin, 16, 320, 42);
		box.version = makeRect(300, 20, kRight, 40);
		box.tabSetup = makeRect(kMargin, 50, kMargin + 50, 78);
		box.tabUnlocks = makeRect(kMargin + 74, 50, kMargin + 140, 78);
		box.tabStats = makeRect(kMargin + 164, 50, kMargin + 212, 78);
		box.tabMaps = makeRect(kMargin + 236, 50, kMargin + 284, 78);
		box.tabFactory = makeRect(kMargin + 308, 50, kMargin + 372, 78);
		box.headerRule = makeRect(0, 78, kWindowWidth, 79);

		// Setup: where the patch stands, then the two fields, then options.
		box.stateDot = makeRect(kMargin, 105, kMargin + 8, 113);
		box.stateLine = makeRect(kMargin + 18, 95, 384, 117);
		box.gateLine = makeRect(kMargin + 18, 117, 384, 137);
		box.setupRule1 = makeRect(kMargin, 150, kRight, 151);
		box.nameLabel = makeRect(kMargin, 158, 300, 176);
		box.nameHint = makeRect(300, 158, kRight, 176);
		box.nameField = makeRect(kMargin, 180, kRight, 212);
		box.passwordLabel = makeRect(kMargin, 222, 300, 240);
		box.passwordHint = makeRect(300, 222, kRight, 240);
		box.passwordField = makeRect(kMargin, 244, kRight, 276);
		box.setupRule2 = makeRect(kMargin, 292, kRight, 293);

		// Each option is a label with its own one-line explanation. The fifth
		// row ends at 486, clear of the footer rule at 504.
		const int optionTops[5] = { 300, 338, 376, 414, 452 };
		for (int i = 0; i < 5; ++i)
		{
			box.optionLabels[i] = makeRect(kMargin, optionTops[i], 496, optionTops[i] + 18);
			box.optionHints[i] = makeRect(kMargin, optionTops[i] + 18, 496, optionTops[i] + 34);
		}

		// Unlocks: the hero, then the list of what a profile write includes.
		box.heroHint = makeRect(kMargin, 155, kRight, 173);
		box.unlockRule = makeRect(kMargin, 181, kRight, 182);
		box.writeLabel = makeRect(kMargin, 187, 400, 205);
		box.writeHint = makeRect(kMargin, 205, kRight, 223);
		const int writeTops[9] = { 229, 255, 281, 307, 333, 359, 385, 411, 437 };
		for (int i = 0; i < 9; ++i)
		{
			box.writeRows[i] = makeRect(kMargin, writeTops[i], 496, writeTops[i] + 20);
		}

		box.actionRule = makeRect(kMargin, 460, kRight, 461);

		// Factory: what it does, how to use it, then the one count and its buttons.
		box.factoryIntro = makeRect(kMargin, 92, kRight, 128);
		for (int i = 0; i < 3; ++i)
		{
			const int top = 140 + i * 22;
			box.factorySteps[i] = makeRect(kMargin, top, kRight, top + 20);
		}
		box.factoryRule = makeRect(kMargin, 214, kRight, 215);
		box.spinsLabel = makeRect(kMargin, 226, 100, 258);
		box.spinsField = makeRect(104, 226, 184, 258);
		box.spinsHint = makeRect(kMargin, 268, kRight, 304);

		// Stats editor: search, the pair of name tables, the list, one value.
		box.statsIntro = makeRect(kMargin, 90, kRight, 108);
		box.searchLabel = makeRect(kMargin, 112, kRight, 130);
		box.searchField = makeRect(kMargin, 134, 300, 166);
		box.treeChip = makeRect(312, 134, kRight, 166);
		box.listRule = makeRect(kMargin, 178, kRight, 179);
		for (int i = 0; i < kStatRows; ++i)
		{
			const int top = 186 + i * 26;
			box.statRows[i] = makeRect(kMargin, top, kRight, top + 24);
		}
		box.valueRule = makeRect(kMargin, 348, kRight, 349);
		box.valueLabel = makeRect(kMargin, 354, 78, 386);
		box.valueField = makeRect(82, 354, 222, 386);
		box.statHint = makeRect(344, 354, kRight, 386);
		box.rankRule = makeRect(kMargin, 394, kRight, 395);
		box.levelLabel = makeRect(kMargin, 400, 78, 432);
		box.levelField = makeRect(82, 400, 160, 432);
		box.prestigeLabel = makeRect(168, 400, 236, 432);
		box.prestigeField = makeRect(240, 400, 318, 432);

		// Maps: pick a map on the left, a stat on the right, set a value.
		box.mapsIntro = makeRect(kMargin, 90, kRight, 108);
		box.mapListLabel = makeRect(kMargin, 114, 300, 132);
		for (int i = 0; i < kMapCount; ++i)
		{
			const int top = 136 + i * 20;
			box.mapRows[i] = makeRect(kMargin, top, 300, top + 19);
		}
		box.mapStatListLabel = makeRect(312, 114, kRight, 132);
		for (int i = 0; i < kMapStatCount; ++i)
		{
			const int top = 136 + i * 26;
			box.mapStatRows[i] = makeRect(312, top, kRight, top + 24);
		}
		box.mapValueRule = makeRect(312, 306, kRight, 307);
		box.mapValueLabel = makeRect(312, 314, 370, 346);
		box.mapValueField = makeRect(374, 314, kRight, 346);
		box.mapHint = makeRect(312, 396, kRight, 440);

		// Footer: the save pair and one line of status.
		box.footerRule = makeRect(0, 504, kWindowWidth, 505);
		box.unsaved = makeRect(kMargin, 514, 392, 538);

		// The activity box: same on every tab.
		box.activityLabel = makeRect(kMargin, 546, kRight, 562);
		box.activityBox = makeRect(kMargin, 566, kRight, 658);
		for (int i = 0; i < kActivityLines; ++i)
		{
			const int top = 574 + i * 15;
			box.activityLines[i] = makeRect(kMargin, top, kRight, top + 15);
		}

		ui.widgets.clear();
		ui.widgets.push_back({ IdTabSetup, WidgetKind::TabStop, box.tabSetup, L"Setup" });
		ui.widgets.push_back({ IdTabUnlocks, WidgetKind::TabStop, box.tabUnlocks, L"Unlocks" });
		ui.widgets.push_back({ IdTabStats, WidgetKind::TabStop, box.tabStats, L"Stats" });
		ui.widgets.push_back({ IdTabMaps, WidgetKind::TabStop, box.tabMaps, L"Maps" });
		ui.widgets.push_back({ IdTabFactory, WidgetKind::TabStop, box.tabFactory, L"Factory" });

		if (ui.tab == Tab::Setup)
		{
			ui.widgets.push_back({ IdInject, WidgetKind::Button,
				makeRect(396, 96, kRight, 130), injectButtonLabel(), true });
			const WidgetId options[5] = { IdFriends, IdMods, IdAuto, IdAutoUpdate,
				IdAutoReload };
			for (int i = 0; i < 5; ++i)
			{
				ui.widgets.push_back({ options[i], WidgetKind::Switch,
					makeRect(528, optionTops[i], kRight, optionTops[i] + 22) });
			}
		}
		else if (ui.tab == Tab::Unlocks)
		{
			ui.widgets.push_back({ IdUnlock, WidgetKind::Hero,
				makeRect(kMargin, 92, kRight, 150) });
			const WidgetId rows[9] = { IdWriteItems, IdWriteLevels, IdWritePro,
				IdWriteCamos, IdWriteBits, IdWriteMusic, IdWriteMarket,
				IdWriteMissions, IdWriteHistory };
			for (int i = 0; i < 9; ++i)
			{
				ui.widgets.push_back({ rows[i], WidgetKind::Switch,
					makeRect(528, writeTops[i] - 1, kRight, writeTops[i] + 21) });
			}
			ui.widgets.push_back({ IdWriteProfile, WidgetKind::Button,
				makeRect(392, 466, kRight, 498), L"Save to my profile" });
		}
		else if (ui.tab == Tab::Stats)
		{
			ui.widgets.push_back({ IdTree, WidgetKind::Chip, box.treeChip });
			for (int i = 0; i < kStatRows; ++i)
			{
				ui.widgets.push_back({ static_cast<WidgetId>(kStatRowBase + i),
					WidgetKind::Button, box.statRows[i] });
			}
			ui.widgets.push_back({ IdApplyStat, WidgetKind::Button,
				makeRect(230, 354, 338, 386), L"Apply", true });
			ui.widgets.push_back({ IdSetRank, WidgetKind::Button,
				makeRect(326, 400, 450, 432), L"Set level" });
		}
		else if (ui.tab == Tab::Maps)
		{
			for (int i = 0; i < kMapCount; ++i)
			{
				ui.widgets.push_back({ static_cast<WidgetId>(kMapRowBase + i),
					WidgetKind::Button, box.mapRows[i] });
			}
			for (int i = 0; i < kMapStatCount; ++i)
			{
				ui.widgets.push_back({ static_cast<WidgetId>(kMapStatRowBase + i),
					WidgetKind::Button, box.mapStatRows[i] });
			}
			ui.widgets.push_back({ IdMapApply, WidgetKind::Button,
				makeRect(312, 356, 440, 388), L"Apply", true });
		}
		else if (ui.tab == Tab::Factory)
		{
			ui.widgets.push_back({ IdSpin, WidgetKind::Button,
				makeRect(196, 226, 296, 258), L"Spin", true });
			ui.widgets.push_back({ IdSpinStop, WidgetKind::Button,
				makeRect(304, 226, 404, 258), L"Stop" });
		}

		if (ui.updateAvailable)
		{
			ui.widgets.push_back({ IdUpdate, WidgetKind::TabStop, box.version });
		}

		ui.widgets.push_back({ IdSave, WidgetKind::Button, makeRect(398, 510, 482, 542),
			L"Save", true });
		ui.widgets.push_back({ IdClose, WidgetKind::Button, makeRect(490, 510, kRight, 542),
			L"Close" });

		const bool setup = ui.tab == Tab::Setup;
		const bool stats = ui.tab == Tab::Stats;
		const bool maps = ui.tab == Tab::Maps;
		const bool factory = ui.tab == Tab::Factory;
		placeField(ui.nameField, box.nameField, setup);
		placeField(ui.passwordField, box.passwordField, setup);
		placeField(ui.spinsField, box.spinsField, factory);
		placeField(ui.searchField, box.searchField, stats);
		placeField(ui.levelField, box.levelField, stats);
		placeField(ui.prestigeField, box.prestigeField, stats);
		// One value box, shared: the Stats tab and the Maps tab both use it.
		placeField(ui.valueField, maps ? box.mapValueField : box.valueField, stats || maps);
	}

	// The widget with this id on the current tab, or nullptr.
	Widget* findWidget(WidgetId id)
	{
		for (Widget& widget : ui.widgets)
		{
			if (widget.id == id)
			{
				return &widget;
			}
		}
		return nullptr;
	}

	void refreshInjectLabel()
	{
		if (Widget* button = findWidget(IdInject))
		{
			button->label = injectButtonLabel();
		}
	}

	bool* switchValue(WidgetId id)
	{
		switch (id)
		{
		case IdFriends:		return &ui.friendsOnly;
		case IdMods:		return &ui.autoInstallMods;
		case IdAuto:		return &ui.autoInject;
		case IdAutoUpdate:	return &ui.autoUpdate;
		case IdAutoReload:	return &ui.autoReload;
		case IdWriteItems:	return &ui.writeItems;
		case IdWriteLevels:	return &ui.writeLevels;
		case IdWritePro:	return &ui.writePro;
		case IdWriteCamos:	return &ui.writeCamos;
		case IdWriteBits:	return &ui.writeBits;
		case IdWriteMusic:	return &ui.writeMusic;
		case IdWriteMarket:	return &ui.writeMarket;
		case IdWriteMissions:	return &ui.writeMissions;
		case IdWriteHistory:	return &ui.fakeHistory;
		default:			return nullptr;
		}
	}

	const Widget* widgetAt(POINT point)
	{
		for (const Widget& widget : ui.widgets)
		{
			if (inside(widget.bounds, point))
			{
				return &widget;
			}
		}
		return nullptr;
	}

	// The activity box
	//
	// Every action the window performs lands here: what it was, whether it
	// worked, how long it took, and the reason when it did not. One line per
	// entry, newest at the bottom, scrollable with the wheel. The box is on
	// every tab, so a result is never hidden behind the tab you are not on.
	void append(const std::wstring& text, Result result, bool timed, unsigned ms)
	{
		Activity entry;
		entry.text = text;
		entry.result = result;
		entry.timed = timed;
		entry.ms = ms;
		GetLocalTime(&entry.at);

		ui.activity.push_back(std::move(entry));
		if (ui.activity.size() > kActivityMax)
		{
			ui.activity.erase(ui.activity.begin());
		}
		ui.activityScroll = 0;   // a new line pulls the view back to newest
		if (ui.window)
		{
			InvalidateRect(ui.window, nullptr, FALSE);
		}
	}

	// Something happened, with nothing to time and nothing to fail.
	void noteInfo(const std::wstring& text)
	{
		append(text, Result::Info, false, 0);
	}

	// An action that failed, and why.
	void noteFail(const std::wstring& text)
	{
		append(text, Result::Failed, false, 0);
	}

	void noteFail(const std::wstring& text, const Stopwatch& watch)
	{
		append(text, Result::Failed, true, watch.ms());
	}

	// An action that worked, and how long it took.
	void noteOk(const std::wstring& text, const Stopwatch& watch)
	{
		append(text, Result::Ok, true, watch.ms());
	}

	void noteOk(const std::wstring& text)
	{
		append(text, Result::Ok, false, 0);
	}

	// Updates (the check and the install live in gui/update.cpp)
	void openReleasePage()
	{
		const std::wstring url = ui.updateUrl.empty() ? update::kReleasesPage : ui.updateUrl;
		ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		noteInfo(L"Opened the download page in your browser.");
	}

	// Black market: the old calling card entries
	//
	// unlock_blackmarket covers these two arrays, so these four legacy
	// unlock_custom entries are never written: the next save drops them.
	//
	// Everything else in unlock_custom is the user's own (the stats editor
	// appends there too), so a save removes exactly these four.
	const char* const kCardEntries[] = {
		"emblemstats/icons[*]/unlocked=1",
		"emblemstats/icons[*]/purchased=1",
		"emblemstats/backgrounds[*]/unlocked=1",
		"emblemstats/backgrounds[*]/purchased=1",
	};

	std::string trimmed(const std::string& text)
	{
		const auto first = text.find_first_not_of(" \t");
		if (first == std::string::npos)
		{
			return {};
		}
		const auto last = text.find_last_not_of(" \t");
		return text.substr(first, last - first + 1);
	}

	// unlock_custom is a list of `path=value` entries separated by ';' or ','.
	std::vector<std::string> splitCustom(const std::string& spec)
	{
		std::vector<std::string> out;
		std::string entry;
		const auto flush = [&]
		{
			if (std::string clean = trimmed(entry); !clean.empty())
			{
				out.push_back(std::move(clean));
			}
			entry.clear();
		};
		for (const char c : spec)
		{
			if (c == ';' || c == ',')
			{
				flush();
			}
			else
			{
				entry += c;
			}
		}
		flush();
		return out;
	}

	// Adds one entry to a spec, in the "; "-separated form the window writes.
	void appendEntry(std::string& spec, const std::string& entry)
	{
		if (entry.empty())
		{
			return;
		}
		if (!spec.empty())
		{
			spec += "; ";
		}
		spec += entry;
	}

	// The spec rewritten without the entries `drop` picks out.
	template <typename Predicate>
	std::string withoutEntries(const std::string& spec, Predicate drop)
	{
		std::string out;
		for (const std::string& entry : splitCustom(spec))
		{
			if (!drop(entry))
			{
				appendEntry(out, entry);
			}
		}
		return out;
	}

	bool isCardEntry(const std::string& entry)
	{
		return std::find(std::begin(kCardEntries), std::end(kCardEntries), entry) !=
			std::end(kCardEntries);
	}



	// Faked career stats
	//
	// Unlock All on its own leaves a profile that owns everything and has
	// played nothing, which reads as fake at a glance. This fills the career
	// counters instead, with numbers that hang together: deaths follow kills
	// through a K/D, hits and misses follow a plausible accuracy, wins and
	// losses and ties add up to the games played, time played follows the
	// game count. Everything is derived from one roll of games played, so no
	// two counters can contradict each other.
	//
	// Indices are into playerstatslist (gui/StatNames.h). Only plain career
	// counters are touched: challenge, contract and medal counters are left
	// alone so nothing is left half-completed. accuracy[0] is skipped too -
	// its scale is not documented anywhere in the tree, and a wrong one is
	// more obvious than a missing one.
	enum HistoryStat
	{
		StatAssists = 25, StatCaptures = 36, StatCareerScore = 37,
		StatWinStreak = 63, StatDeaths = 66, StatDefends = 70,
		StatHeadshots = 133, StatHits = 137, StatKills = 250,
		StatKillsConfirmed = 268, StatKillsDenied = 269, StatLosses = 291,
		StatMisses = 587, StatPlants = 636, StatRank = 641,
		StatRevives = 646, StatScore = 648, StatSuicides = 689,
		StatTeamKills = 694, StatTies = 697, StatTimeAlive = 698,
		StatTimeTotal = 704, StatWins = 723,
	};

	constexpr int kHistoryStats[] = {
		StatAssists, StatCaptures, StatCareerScore, StatWinStreak, StatDeaths,
		StatDefends, StatHeadshots, StatHits, StatKills, StatKillsConfirmed,
		StatKillsDenied, StatLosses, StatMisses, StatPlants, StatRank,
		StatRevives, StatScore, StatSuicides, StatTeamKills, StatTies,
		StatTimeAlive, StatTimeTotal, StatWins,
	};

	// Ceiling for a generated counter: fits a 32-bit `long` and the 32-bit
	// statvalue member alike.
	constexpr long kHistoryValueCap = 2000000000;

	// The unlock_custom path of one playerstatslist entry's value.
	std::string statPath(int index)
	{
		return "playerstatslist[" + std::to_string(index) + "]/statvalue";
	}

	// The career counters are multiplayer playerstatslist indices, and the
	// same index is a different stat in the zombies and campaign trees. So
	// every one goes out tagged `mp:`, which the patch writes into the
	// multiplayer tree only, whichever tree the rest of the write lands in.
	constexpr const char* kHistoryTag = "mp:";

	// "<statPath>=" for each faked counter, untagged. Built once: the
	// unsaved-changes check tests every unlock_custom entry against all of
	// them each tick.
	const std::vector<std::string>& historyPrefixes()
	{
		static const std::vector<std::string> prefixes = []
		{
			std::vector<std::string> out;
			for (const int index : kHistoryStats)
			{
				out.push_back(statPath(index) + "=");
			}
			return out;
		}();
		return prefixes;
	}

	bool startsWithAnyHistoryPrefix(const std::string& text)
	{
		for (const std::string& prefix : historyPrefixes())
		{
			if (text.compare(0, prefix.size(), prefix) == 0)
			{
				return true;
			}
		}
		return false;
	}

	// One roll of games played, everything else derived from it.
	std::string generateHistory()
	{
		LARGE_INTEGER tick{};
		QueryPerformanceCounter(&tick);
		std::mt19937 rng(static_cast<unsigned>(tick.QuadPart) ^
			(GetCurrentProcessId() << 8));
		const auto pick = [&rng](double low, double high)
		{
			return std::uniform_real_distribution<double>(low, high)(rng);
		};
		const auto whole = [](double value) -> long
		{
			if (!(value > 0.0))
			{
				return 0;
			}
			return value > kHistoryValueCap
				? kHistoryValueCap : static_cast<long>(value);
		};

		const double games = pick(800.0, 2400.0);
		const double wins = games * pick(0.46, 0.57);
		const double ties = games * pick(0.0, 0.01);
		const double losses = games - wins - ties;
		const double kills = games * pick(12.0, 22.0);
		const double deaths = kills / pick(0.85, 1.35);
		const double assists = kills * pick(0.10, 0.22);
		const double headshots = kills * pick(0.07, 0.16);
		const double hits = kills * pick(3.2, 5.0);
		const double shots = hits / pick(0.17, 0.28);
		const double misses = shots - hits;
		const double captures = games * pick(0.15, 0.70);
		const double defends = games * pick(0.20, 0.90);
		const double plants = games * pick(0.05, 0.30);
		const double revives = games * pick(0.0, 0.20);
		const double timeTotal = games * pick(330.0, 520.0);
		const double timeAlive = timeTotal * pick(0.45, 0.70);
		const double score = kills * 100.0 + assists * 50.0 +
			captures * 200.0 + defends * 100.0;

		struct Written
		{
			int index;
			long value;
		};
		const Written values[] = {
			{ StatKills, whole(kills) },
			{ StatDeaths, whole(deaths) },
			{ StatAssists, whole(assists) },
			{ StatHeadshots, whole(headshots) },
			{ StatHits, whole(hits) },
			{ StatMisses, whole(misses) },
			{ StatWins, whole(wins) },
			{ StatLosses, whole(losses) },
			{ StatTies, whole(ties) },
			{ StatCaptures, whole(captures) },
			{ StatDefends, whole(defends) },
			{ StatPlants, whole(plants) },
			{ StatRevives, whole(revives) },
			{ StatKillsConfirmed, whole(kills * pick(0.25, 0.50)) },
			{ StatKillsDenied, whole(kills * pick(0.10, 0.25)) },
			{ StatSuicides, whole(deaths * pick(0.005, 0.02)) },
			{ StatTeamKills, whole(deaths * pick(0.002, 0.01)) },
			{ StatWinStreak, whole(pick(0.0, 7.0)) },
			{ StatScore, whole(score) },
			{ StatCareerScore, whole(score * pick(1.0, 1.15)) },
			{ StatTimeTotal, whole(timeTotal) },
			{ StatTimeAlive, whole(timeAlive) },
			{ StatRank, static_cast<long>(kMpLevels.rankCount - 1) },   // a long career at level 3 reads false
		};

		std::string out;
		for (const Written& written : values)
		{
			appendEntry(out, kHistoryTag + statPath(written.index) + "=" +
				std::to_string(written.value));
		}
		return out;
	}

	// A career counter as this build writes it: `mp:playerstatslist[i]/...`.
	bool isHistoryEntry(const std::string& entry)
	{
		const std::size_t tag = std::strlen(kHistoryTag);
		return entry.compare(0, tag, kHistoryTag) == 0 &&
			startsWithAnyHistoryPrefix(entry.substr(tag));
	}

	// Builds before the tag wrote the career untagged, and so into whatever
	// tree the write landed in. Stat edits no longer live in unlock_custom
	// (they go through stat_writes), so an untagged entry at one of these
	// indices is that old career: it keeps its numbers and gains the tag.
	std::string withHistoryTagged(const std::string& spec)
	{
		std::string out;
		for (const std::string& entry : splitCustom(spec))
		{
			appendEntry(out, startsWithAnyHistoryPrefix(entry) ? kHistoryTag + entry : entry);
		}
		return out;
	}

	bool customHasHistory(const std::string& spec)
	{
		const std::vector<std::string> entries = splitCustom(withHistoryTagged(spec));
		return std::any_of(entries.begin(), entries.end(), isHistoryEntry);
	}

	std::string withHistory(const std::string& raw, bool on)
	{
		const std::string spec = withHistoryTagged(raw);
		// Already faked: keep the numbers, so repeated saves do not reroll a
		// career the user has already uploaded.
		if (on && customHasHistory(spec))
		{
			return spec;
		}

		std::string out = withoutEntries(spec, isHistoryEntry);
		if (on)
		{
			appendEntry(out, generateHistory());
		}
		return out;
	}

	// Sets one path in unlock_custom, replacing any entry already there for
	// the same path instead of stacking another copy.
	std::string withPath(const std::string& spec, const std::string& path,
		unsigned long long value)
	{
		const std::string head = path + "=";
		std::string out = withoutEntries(spec,
			[&](const std::string& entry) { return entry.compare(0, head.size(), head) == 0; });
		appendEntry(out, head + std::to_string(value));
		return out;
	}

	std::string withStat(const std::string& spec, int index, unsigned long long value)
	{
		return withPath(spec, statPath(index), value);
	}

	// What builds before stat_writes left in unlock_custom from the Stats,
	// Level and Maps tabs: `playerstatslist[N]/statvalue=` and
	// `playerstatsbymap[M]/stats[S]/statvalue=`, untagged. They were written
	// for one tree and replayed into whichever tree every later profile write
	// went to, so they are dropped. Called after withHistoryTagged, which has
	// already kept the career counters by tagging them.
	bool isOldStatEdit(const std::string& entry)
	{
		const auto statvalue = [&](const char* head)
		{
			const std::size_t at = entry.find('=');
			const std::string path = at == std::string::npos ? entry : trimmed(entry.substr(0, at));
			const std::string tail = "/statvalue";
			return path.compare(0, std::strlen(head), head) == 0 &&
				path.size() > tail.size() &&
				path.compare(path.size() - tail.size(), tail.size(), tail) == 0;
		};
		return statvalue("playerstatslist[") || statvalue("playerstatsbymap[");
	}

	// Both owned blocks in one call, in a fixed order so the file is stable.
	std::string withExtras(const std::string& spec, bool history)
	{
		// The card entries go unconditionally: unlock_blackmarket owns them now.
		const std::string tagged = withHistoryTagged(spec);
		return withHistory(withoutEntries(tagged,
			[](const std::string& entry) { return isCardEntry(entry) || isOldStatEdit(entry); }),
			history);
	}

	// Switches that map straight onto a config flag, with the default the
	// patch uses when the key is missing.
	struct FlagSwitch
	{
		const char* key;
		bool fallback;
		bool Ui::*value;
	};

	// The Setup tab's options.
	constexpr FlagSwitch kOptionFlags[] = {
		{ "isfriendsonly", true, &Ui::friendsOnly },
		{ "autoinstallmods", false, &Ui::autoInstallMods },
		{ "autoinject", false, &Ui::autoInject },
		{ "autoupdate", false, &Ui::autoUpdate },
		// Off by default, and deliberately its own switch rather than riding on
		// autoinject: swapping the DLL under a running game is a developer's
		// want, not something a player asks for by turning autoinject on.
		{ "autoreload", false, &Ui::autoReload },
	};

	// The categories a profile write covers. Career stats is a switch too,
	// but it lives in unlock_custom (see withExtras).
	constexpr FlagSwitch kCategoryFlags[] = {
		{ "unlock_items", true, &Ui::writeItems },
		{ "unlock_levels", true, &Ui::writeLevels },
		{ "unlock_pro", true, &Ui::writePro },
		{ "unlock_camos", false, &Ui::writeCamos },
		{ "unlock_bits", true, &Ui::writeBits },
		{ "unlock_music", true, &Ui::writeMusic },
		{ "unlock_blackmarket", true, &Ui::writeMarket },
		{ "unlock_missions", false, &Ui::writeMissions },
	};

	std::string configName()
	{
		return ui.config.get("playername", kDefaultPlayerName);
	}

	void adoptConfig()
	{
		for (const FlagSwitch& flag : kOptionFlags)
		{
			ui.*flag.value = ui.config.flag(flag.key, flag.fallback);
		}
		for (const FlagSwitch& flag : kCategoryFlags)
		{
			ui.*flag.value = ui.config.flag(flag.key, flag.fallback);
		}
		const std::string custom = ui.config.get("unlock_custom");
		ui.fakeHistory = customHasHistory(custom);
		ui.lastModified = ui.config.modified();
	}

	// Puts the name and password from the config into their boxes.
	void showConfigText()
	{
		SetWindowTextW(ui.nameField, widen(configName()).c_str());
		SetWindowTextW(ui.passwordField, widen(ui.config.get("networkpassword")).c_str());
	}

	// Writes the profile-write selection: the category flags, then the
	// owned blocks of unlock_custom.
	void putSelection(cfg::Config& config)
	{
		for (const FlagSwitch& flag : kCategoryFlags)
		{
			config.setFlag(flag.key, ui.*flag.value);
		}
		config.set("unlock_custom",
			withExtras(config.get("unlock_custom"), ui.fakeHistory));
	}

	// Saves an edited copy of the config and makes it the one the window
	// shows. Every write starts from a fresh load, so keys the window does
	// not know about - and edits made by hand - survive.
	bool saveAndAdopt(cfg::Config& fresh)
	{
		if (!fresh.save())
		{
			return false;
		}
		ui.config = std::move(fresh);
		ui.lastModified = ui.config.modified();
		return true;
	}

	// The patch's limits are in bytes of UTF-8 (its name buffer is 16 bytes),
	// while an edit box counts UTF-16 characters, so an accented name can fit
	// the box and still be cut short in the game. Checked before saving.
	constexpr std::size_t kMaxNameBytes = 15;
	constexpr std::size_t kMaxPasswordBytes = 1023;

	// Empty when the name and password fit; otherwise what to tell the user.
	std::wstring textFieldProblem()
	{
		const std::size_t nameBytes = narrow(fieldText(ui.nameField)).size();
		if (nameBytes > kMaxNameBytes)
		{
			return L"the name is " + std::to_wstring(nameBytes) + L" bytes and the game holds " +
				std::to_wstring(kMaxNameBytes) + L" — accented and other non-English letters "
				L"take two or more each.";
		}
		const std::size_t passwordBytes = narrow(fieldText(ui.passwordField)).size();
		if (passwordBytes > kMaxPasswordBytes)
		{
			return L"the password is " + std::to_wstring(passwordBytes) + L" bytes; " +
				std::to_wstring(kMaxPasswordBytes) + L" is the most the patch reads.";
		}
		return {};
	}

	bool writeEverything()
	{
		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			return false;
		}

		// An empty box means "no custom name": the key goes, and the patch and
		// this window both fall back to the default.
		const std::string name = narrow(fieldText(ui.nameField));
		if (name.empty())
		{
			fresh.erase("playername");
		}
		else
		{
			fresh.set("playername", name);
		}
		fresh.set("networkpassword", narrow(fieldText(ui.passwordField)));
		for (const FlagSwitch& flag : kOptionFlags)
		{
			fresh.setFlag(flag.key, ui.*flag.value);
		}
		// Left behind by builds that spoofed ownership; the patch ignores them.
		fresh.erase("unlockall");
		fresh.erase("unlockallkey");
		fresh.erase("gumcount");
		fresh.erase("itemcount");
		putSelection(fresh);
		return saveAndAdopt(fresh);
	}

	// The name or password box differs from what the config holds.
	bool textFieldsDirty()
	{
		return narrow(fieldText(ui.nameField)) != configName() ||
			narrow(fieldText(ui.passwordField)) != ui.config.get("networkpassword");
	}

	bool hasUnsavedChanges()
	{
		if (textFieldsDirty())
		{
			return true;
		}
		for (const FlagSwitch& flag : kOptionFlags)
		{
			if (ui.*flag.value != ui.config.flag(flag.key, flag.fallback))
			{
				return true;
			}
		}
		for (const FlagSwitch& flag : kCategoryFlags)
		{
			if (ui.*flag.value != ui.config.flag(flag.key, flag.fallback))
			{
				return true;
			}
		}
		const std::string custom = ui.config.get("unlock_custom");
		if (ui.fakeHistory != customHasHistory(custom))
		{
			return true;
		}
		return false;
	}

	void reloadFromDisk()
	{
		const Stopwatch watch;
		const bool textDirty = textFieldsDirty();

		// Switches the user has flipped but not saved survive the reload, the
		// same way typed text does: a hand edit to the file, or a write the
		// window made itself from another tab, must not quietly undo them.
		struct Kept
		{
			bool Ui::*value;
			bool mine;
		};
		std::vector<Kept> kept;
		const auto keepIfChanged = [&](const FlagSwitch& flag)
		{
			if (ui.*flag.value != ui.config.flag(flag.key, flag.fallback))
			{
				kept.push_back({ flag.value, ui.*flag.value });
			}
		};
		for (const FlagSwitch& flag : kOptionFlags)
		{
			keepIfChanged(flag);
		}
		for (const FlagSwitch& flag : kCategoryFlags)
		{
			keepIfChanged(flag);
		}
		const bool historyChanged = ui.fakeHistory != customHasHistory(ui.config.get("unlock_custom"));
		const bool history = ui.fakeHistory;

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			return;
		}
		ui.config = std::move(fresh);
		adoptConfig();
		for (const Kept& keep : kept)
		{
			ui.*keep.value = keep.mine;
		}
		if (historyChanged)
		{
			ui.fakeHistory = history;
		}
		if (!textDirty)
		{
			showConfigText();
		}
		noteOk(kept.empty() && !historyChanged && !textDirty
			? L"Reloaded — the settings file changed on disk."
			: L"Reloaded — the settings file changed on disk; your unsaved changes are kept.",
			watch);
	}

	// Injection
	DWORD WINAPI injectThread(LPVOID)
	{
		std::wstring message;
		const bool ok = ui.replacing
			? inject::reload(ui.patchDll, message)
			: inject::run(ui.patchDll, message);
		PostMessageW(ui.window, WM_INJECT_DONE, ok ? 1 : 0,
			reinterpret_cast<LPARAM>(new std::wstring(std::move(message))));
		return 0;
	}

	void startInjection(bool replacing = false)
	{
		if (ui.injecting)
		{
			return;
		}
		ui.injecting = true;
		ui.replacing = replacing;
		// Whatever is on disk now is the build we are about to put in, so take
		// its stamp as the baseline: the next change after this is the next
		// build, not the one this injection already carried.
		ui.patchDllStamp = util::fileStamp(ui.patchDll);
		ui.injectWatch = Stopwatch{};
		ui.injectWhenGameAppears = false;
		refreshInjectLabel();
		noteInfo(replacing
			? L"Swapping the new build in - the old one is unloaded first…"
			: L"Starting the patch inside the game…");

		const HANDLE thread = CreateThread(nullptr, 0, injectThread, nullptr, 0, nullptr);
		if (!thread)
		{
			ui.injecting = false;
			refreshInjectLabel();
			noteFail(L"Could not start the patch — the loader thread would not start.");
			return;
		}
		CloseHandle(thread);
	}

	bool refreshPatchStatus()
	{
		const inject::State previousState = ui.patch.state;
		const unsigned long previousPid = ui.patch.pid;
		const bool previousReady = ui.patch.gate.ready();
		ui.patch = inject::status(ui.patchDll);
		const bool changed = previousState != ui.patch.state ||
			previousPid != ui.patch.pid || previousReady != ui.patch.gate.ready();
		if (changed)
		{
			refreshInjectLabel();
		}
		return changed;
	}

	void onInjectClicked()
	{
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			// A patch is live, so this is a hot-swap: unload it and bring the
			// build on disk in without restarting the game.
			startInjection(true);
			return;
		case inject::State::PatchNotLoaded:
			startInjection();
			return;
		case inject::State::GameNotRunning:
		default:
		{
			const Stopwatch watch;
			std::wstring message;
			const bool asked = inject::launchGame(message);
			if (asked)
			{
				ui.injectWhenGameAppears = true;
			}
			refreshInjectLabel();
			if (asked)
			{
				noteOk(message, watch);
			}
			else
			{
				noteFail(message, watch);
			}
			return;
		}
		}
	}

	// An integer sitting just before `marker`, e.g. 5 in "5 custom writes".
	int numberBefore(const std::wstring& text, const wchar_t* marker)
	{
		const std::size_t at = text.find(marker);
		if (at == std::wstring::npos || at == 0)
		{
			return 0;
		}
		std::size_t end = at;
		while (end > 0 && text[end - 1] == L' ')
		{
			--end;
		}
		std::size_t start = end;
		while (start > 0 && iswdigit(text[start - 1]))
		{
			--start;
		}
		return start == end ? 0 : _wtoi(text.substr(start, end - start).c_str());
	}

	bool startsWith(const std::wstring& text, const wchar_t* head)
	{
		return text.rfind(head, 0) == 0;
	}

	// Every feature reports into the same log, so the window sees factory
	// spins and stats dumps on this path too - not just profile writes. They
	// are shown as they come, since the unlock reduction below would find
	// none of its markers in them.
	bool noteOtherFeatureLine(const std::wstring& text)
	{
		if (startsWith(text, L"stats dump: "))
		{
			noteInfo(L"Stats: " + text.substr(12));
			return true;
		}
		const bool spin = startsWith(text, L"spinning") || startsWith(text, L"spun ") ||
			startsWith(text, L"factory spin: ") || startsWith(text, L"no spin") ||
			startsWith(text, L"no spins");
		if (!spin)
		{
			return false;
		}
		// The line already says it is a spin; the box puts "Spin: " in front,
		// so the patch's own lead-in would read "Spin: spinning: 2 done".
		std::wstring body = text;
		if (startsWith(body, L"spinning: "))
		{
			body = body.substr(10);
		}
		else if (startsWith(body, L"spinning "))
		{
			body = body.substr(9);
		}
		else if (startsWith(body, L"factory spin: "))
		{
			body = L"captured " + body.substr(14);
		}

		// "spun 12 times" ends a run; a refusal or a missing capture ends it
		// badly. Everything else is progress.
		if (startsWith(text, L"spun "))
		{
			noteOk(L"Spin: " + body);
		}
		else if (text.find(L"stopped after") != std::wstring::npos ||
			startsWith(text, L"no spin captured yet"))
		{
			noteFail(L"Spin: " + body);
		}
		else
		{
			noteInfo(L"Spin: " + body);
		}
		return true;
	}

	// The patch reports one long line into its log, and the part that says
	// whether the write landed sits at the very end, past what the box can
	// show. Reduce it to a verdict and the counts, and let
	// the dot carry pass or fail. Returns true when the line answers
	// something the window asked for (a write, a spin, a dump), which is what
	// the watchdog waits for; network notes and the like do not count.
	bool notePatchLine(const std::wstring& raw)
	{
		std::wstring text = raw;
		if (!text.empty() && text.front() == L'[')
		{
			const std::size_t close = text.find(L"] ");
			if (close != std::wstring::npos)
			{
				text = text.substr(close + 2);   // the box has its own clock
			}
		}

		// Lines from the protection side: worth seeing, never a verdict on a
		// write.
		if (startsWith(text, L"network: ") || startsWith(text, L"ip privacy: "))
		{
			noteInfo(text);
			return false;
		}
		if (startsWith(text, L"patch: "))
		{
			noteFail(L"Patch: " + text.substr(7));   // it did not start
			return false;
		}

		if (noteOtherFeatureLine(text))
		{
			return true;
		}

		// Profile writes. Builds before 3.27 had no prefix.
		if (startsWith(text, L"unlocks: "))
		{
			text = text.substr(9);
		}

		if (text.find(L"waiting for") != std::wstring::npos)
		{
			noteInfo(L"Patch: " + text);
			return true;
		}
		if (text.find(L"nothing new to write") != std::wstring::npos)
		{
			noteInfo(L"Patch: nothing new — these settings were already written");
			return true;
		}

		// Which tree it resolved to, from "(zm tree)". Only the summary of a
		// write that reached the tree has one; everything else the writer
		// says is a reason it stopped ("gave up after", "did not read back",
		// "nothing was selected"), so it is shown as the failure it is.
		const std::size_t treeAt = text.find(L" tree): ");
		if (treeAt == std::wstring::npos)
		{
			noteFail(L"Patch: " + text);
			return true;
		}
		std::wstring where;
		if (const std::size_t open = text.rfind(L'(', treeAt); open != std::wstring::npos)
		{
			where = text.substr(open + 1, treeAt - open - 1) + L": ";
		}

		// An entry the path check refused, named after ". Rejected: ".
		std::wstring rejected;
		if (const std::size_t at = text.find(L". Rejected: "); at != std::wstring::npos)
		{
			const std::size_t from = at + 12;
			std::size_t to = text.find(L". ", from);
			rejected = text.substr(from, to == std::wstring::npos ? std::wstring::npos : to - from);
		}

		wchar_t line[220]{};
		const int refused = numberBefore(text, L" custom entries wrote nothing") +
			numberBefore(text, L" custom entry wrote nothing");
		if (refused > 0)
		{
			_snwprintf(line, 219, L"Patch: %ls%d custom entr%ls REFUSED — the tree "
				L"rejected the path", where.c_str(), refused, refused == 1 ? L"y" : L"ies");
			noteFail(line);
			if (const std::size_t at = text.find(L"first: "); at != std::wstring::npos)
			{
				noteInfo(L"    " + text.substr(at));
			}
			if (!rejected.empty())
			{
				noteFail(L"    Not a valid entry: " + rejected);
			}
			return true;
		}

		// The patch only names these three when they were asked for, so a zero
		// here means "not selected" and they stay off the line.
		wchar_t extra[96]{};
		const int camo = numberBefore(text, L" camo");
		const int mission = numberBefore(text, L" mission");
		const int market = numberBefore(text, L" black market");
		if (camo > 0 || mission > 0 || market > 0)
		{
			_snwprintf(extra, 95, L", %d camo, %d mission, %d market",
				camo, mission, market);
		}
		_snwprintf(line, 219, L"Patch: %ls%d custom, %d items, %d lvl, %d pro, %d bits, %d music%ls",
			where.c_str(),
			numberBefore(text, L" custom writes"),
			numberBefore(text, L" purchased"),
			numberBefore(text, L" at level"),
			numberBefore(text, L" pro flags"),
			numberBefore(text, L" unlock bytes"),
			numberBefore(text, L" music"),
			extra);
		if (!rejected.empty())
		{
			// Part of the write went in; one entry did not.
			noteOk(line);
			noteFail(L"    Not a valid entry, skipped: " + rejected);
		}
		else
		{
			noteOk(line);
		}
		if (text.find(L"Campaign missions were not written") != std::wstring::npos)
		{
			noteFail(L"    Campaign missions need the campaign tree — set statsmode=cp "
				L"and open the campaign once.");
		}
		return true;
	}

	// Writes into the profile
	//
	// Everything below asks the running patch to write into the live stats
	// tree: it puts entries in t7patch.conf and sets unlockprofile, and the
	// patch reports back through t7patch.unlocks.log.

	// Every Apply on every tab reads its number through here.
	//
	// ES_NUMBER keeps the boxes to digits but still lets empty, over-long
	// and out-of-range entries through, so they are caught here. A rejected
	// entry says the range rather than clamping silently, so what lands in
	// the profile is always the number that was typed.
	bool readValue(HWND field, const std::wstring& what, Bounds bounds,
		unsigned long long& out)
	{
		const std::wstring text = fieldText(field);
		if (text.empty())
		{
			noteFail(what + L" — type a number first.");
			return false;
		}
		if (text.size() > 10)
		{
			noteFail(what + L" — too many digits.");
			return false;
		}
		unsigned long long value = 0;
		for (const wchar_t c : text)
		{
			if (c < L'0' || c > L'9')
			{
				noteFail(what + L" — whole numbers only, no spaces or signs.");
				return false;
			}
			value = value * 10 + static_cast<unsigned long long>(c - L'0');
		}
		if (value < bounds.lowest || value > bounds.highest)
		{
			wchar_t said[200]{};
			_snwprintf(said, 199, L"%ls — use %llu to %llu.", what.c_str(),
				bounds.lowest, bounds.highest);
			noteFail(said);
			return false;
		}
		out = value;
		return true;
	}

	// Arms the watchdog: if the patch logs nothing before this expires, the
	// box says so rather than leaving a success line standing.
	void expectPatchWrite()
	{
		ui.writeWatchArmed = true;
		ui.writeWatch = Stopwatch{};
		ui.writeWatchLines = ui.unlockLogLines;
	}

	// Writes only reach the profile through the running patch. Notes why
	// `action` cannot go ahead when it is not running.
	bool requirePatch(const std::wstring& action)
	{
		if (ui.patch.state == inject::State::PatchLoaded)
		{
			return true;
		}
		noteFail(action + L" — the patch is not running in the game.");
		return false;
	}

	// A fresh copy of the config to edit; notes the failure when it cannot
	// be read.
	bool loadForEdit(cfg::Config& fresh, const Stopwatch& watch)
	{
		if (fresh.load(ui.config.path()))
		{
			return true;
		}
		noteFail(L"Could not read " + ui.config.path(), watch);
		return false;
	}

	// A value that differs on every press, so the patch can tell a new
	// request from one it has already carried out.
	std::string freshRequestId()
	{
		static unsigned long long last = 0;
		unsigned long long now = GetTickCount64();
		if (now <= last)
		{
			now = last + 1;
		}
		last = now;
		return std::to_string(now);
	}

	// Asks for one stat edit: exactly these entries, into `statsMode`'s tree,
	// once. The category switches are not written, and the entries are not
	// added to unlock_custom - which every later profile write replays - so a
	// value set today is not written back over the profile next week.
	void queueStatWrite(cfg::Config& fresh, const std::string& entries, const char* statsMode)
	{
		fresh.set("stat_writes", entries);
		fresh.set("stat_mode", statsMode);
		fresh.set("stat_request", freshRequestId());
	}

	// Asks for one write of the profile selection (the switches plus
	// unlock_custom). The patch acts on a new unlock_request value only, so
	// nothing is written again when the game is next started.
	void queueProfileWrite(cfg::Config& fresh)
	{
		putSelection(fresh);
		// Left at 1 by builds that wrote on every load; the patch now only
		// acts on it being switched on, so 0 is the resting state.
		fresh.setFlag("unlockprofile", false);
		fresh.set("unlock_request", freshRequestId());
	}

	// Saves an edited copy and arms the watchdog for the patch's answer;
	// notes the failure when the file cannot be written.
	bool commitProfileWrite(cfg::Config& fresh, const Stopwatch& watch)
	{
		if (!saveAndAdopt(fresh))
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return false;
		}
		expectPatchWrite();
		return true;
	}

	std::wstring groupCount(int count)
	{
		return std::to_wstring(count) + (count == 1 ? L" group" : L" groups");
	}

	// Lists what a profile write covers, one line per group, so the box says
	// what is being unlocked rather than only that something was. Written
	// before the summary line, so the outcome stays the newest line.
	int noteSelection()
	{
		struct Group
		{
			bool on;
			const wchar_t* text;
		};
		const Group groups[] = {
			{ ui.writeItems,  L"Weapons, gear and camos — every item marked bought" },
			{ ui.writeLevels, L"Weapon levels and XP — every weapon at max level" },
			{ ui.writePro,    L"Pro versions of weapons and perks" },
			{ ui.writeCamos,  L"Camo challenges — gold, diamond and dark matter" },
			{ ui.writeBits,   L"Everything else marked as unlocked" },
			{ ui.writeMusic,  L"Music tracks" },
			{ ui.writeMarket, L"Black market — calling cards, emblem icons, "
			                  L"paintshop layers, clan tag features" },
			{ ui.writeMissions, L"Campaign missions — every difficulty, accolades, "
			                    L"collectibles (campaign tree only)" },
			{ ui.fakeHistory, L"Random career stats — 23 counters" },
		};

		int chosen = 0;
		for (const Group& group : groups)
		{
			if (group.on)
			{
				noteInfo(std::wstring(L"    ") + group.text);
				++chosen;
			}
		}
		return chosen;
	}

	// Unlock All: turns every group on and asks the patch to write them all
	// into the profile, the same write "Save to my profile" makes. Everything
	// it touches is profile stats, so it stays without the patch. DLC, maps,
	// gobblegums and Divinium are owned on the server and are not touched.
	void onUnlockClicked()
	{
		const Stopwatch watch;
		if (!requirePatch(L"Unlock All"))
		{
			return;
		}
		for (const FlagSwitch& flag : kCategoryFlags)
		{
			ui.*flag.value = true;
		}
		ui.fakeHistory = true;

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		queueProfileWrite(fresh);
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		const int chosen = noteSelection();
		noteOk(L"Unlock All — writing " + groupCount(chosen) +
			L" into your profile — lands at the next menu refresh.", watch);
	}

	void onSaveClicked()
	{
		const Stopwatch watch;
		if (const std::wstring problem = textFieldProblem(); !problem.empty())
		{
			noteFail(L"Not saved — " + problem, watch);
			return;
		}
		if (!writeEverything())
		{
			noteFail(L"Save failed — could not write " + ui.config.path(), watch);
			return;
		}
		showConfigText();   // an emptied name box shows the default again
		noteOk(L"Saved. " + describeTarget(), watch);
	}

	// Asks the patch to write the selected unlocks into the running game.
	void onWriteProfileClicked()
	{
		const Stopwatch watch;
		if (!requirePatch(L"Save to my profile"))
		{
			return;
		}
		const bool anySelected = std::any_of(std::begin(kCategoryFlags), std::end(kCategoryFlags),
			[](const FlagSwitch& flag) { return ui.*flag.value; });
		if (!anySelected && !ui.fakeHistory)
		{
			noteFail(L"Save to my profile — nothing is selected. Turn on a group first.");
			return;
		}

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		queueProfileWrite(fresh);
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		const int chosen = noteSelection();
		noteOk(L"Writing " + groupCount(chosen) +
			L" into your profile — lands at the next menu refresh.", watch);
	}

	// Asks the patch to write `playerstatslist[<index>]/statvalue=<value>`
	// once. Same engine the unlock write uses, so the value goes into the
	// live tree and is uploaded with it.
	void onApplyStatClicked()
	{
		const Stopwatch watch;
		if (ui.statSelected < 0 || ui.statSelected > maxStatIndex())
		{
			noteFail(L"Apply — pick a stat from the list first.");
			return;
		}
		unsigned long long value = 0;
		if (!readValue(ui.valueField, statLabel(ui.statSelected),
			boundsFor(ui.statSelected), value))
		{
			return;
		}
		if (!requirePatch(L"Apply"))
		{
			return;
		}

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		// Target the tree whose names are on screen, so the index means what
		// the list said it meant. The patch only writes a named mode into a
		// tree that identifies as that mode.
		queueStatWrite(fresh, withStat({}, ui.statSelected, value), statsTreeKey());
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		noteOk(L"Set " + statLabel(ui.statSelected) + L" to " + std::to_wstring(value) +
			L" — it lands the next time the menu refreshes.", watch);
	}

	// Writes rank, prestige and the XP that goes with them into the tree the
	// Stats tab is pointed at.
	void onSetRankClicked()
	{
		const Stopwatch watch;
		const std::wstring levelText = fieldText(ui.levelField);
		const std::wstring prestigeText = fieldText(ui.prestigeField);
		if (levelText.empty() && prestigeText.empty())
		{
			noteFail(L"Set level — type a level, a prestige, or both.");
			return;
		}
		if (!requirePatch(L"Set level"))
		{
			return;
		}

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}

		const StatsTreeInfo& tree = treeInfo(ui.statsTree);
		const RankStats& where = tree.rank;
		const LevelTable& levels = *tree.levels;
		const bool hasParagon = where.paragonRank >= 0 && levels.paragonCount > 0;
		const unsigned long long regularLevels = static_cast<unsigned long long>(levels.rankCount);

		// Read and bound both boxes before writing either, so a bad prestige
		// cannot leave a level half-applied.
		unsigned long long level = 0;
		unsigned long long prestige = 0;
		const Bounds levelBounds{ 1, static_cast<unsigned long long>(
			hasParagon ? levels.maxLevel() : levels.rankCount) };
		if (!levelText.empty() &&
			!readValue(ui.levelField, L"Level", levelBounds, level))
		{
			return;
		}
		if (!prestigeText.empty() &&
			!readValue(ui.prestigeField, L"Prestige",
				boundsNamed("plevel", kMaxPrestige), prestige))
		{
			return;
		}

		// Levels past the last regular one (35 in zombies, 55 in multiplayer)
		// only exist at Prestige Master, so they take it with them unless a
		// different prestige was asked for, which cannot work.
		const bool paragonLevel = level > regularLevels;
		if (paragonLevel)
		{
			if (!prestigeText.empty() && prestige != kMaxPrestige)
			{
				noteFail(L"Set level — levels above " + std::to_wstring(regularLevels) +
					L" need prestige 11 (Prestige Master).");
				return;
			}
			prestige = kMaxPrestige;
		}
		const bool writePrestige = !prestigeText.empty() || paragonLevel;

		std::string custom;
		std::wstring said;

		if (!levelText.empty())
		{
			// The game recomputes both ranks from their total XP, so each
			// rank goes in with the XP at the start of that level.
			const unsigned long long rankIndex = std::min(level, regularLevels) - 1;
			custom = withStat(custom, where.rank, rankIndex);
			custom = withStat(custom, where.rankXp, paragonLevel
				? levels.rankCapXp : levels.rankMinXp[rankIndex]);
			if (hasParagon)
			{
				const unsigned long long paragonIndex = paragonLevel ? level - regularLevels - 1 : 0;
				custom = withStat(custom, where.paragonRank, paragonIndex);
				custom = withStat(custom, where.paragonRankXp, paragonIndex * levels.paragonStepXp);
			}
			said = L"level " + std::to_wstring(level);
		}
		if (writePrestige)
		{
			custom = withStat(custom, where.prestige, prestige);
			if (where.hasPrestiged >= 0)
			{
				custom = withStat(custom, where.hasPrestiged, prestige > 0 ? 1 : 0);
			}
			if (!said.empty())
			{
				said += L", ";
			}
			said += L"prestige " + std::to_wstring(prestige);
		}

		queueStatWrite(fresh, custom, statsTreeKey());
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		noteOk(L"Setting " + said + L" in the " + statsTreeLabel(ui.statsTree) +
			L" tree — lands at the next menu refresh.", watch);
	}

	// Maps tab: one per-map zombies stat.
	void onMapApplyClicked()
	{
		const Stopwatch watch;
		if (!requirePatch(L"Apply"))
		{
			return;
		}
		unsigned long long value = 0;
		if (!readValue(ui.valueField, kZmMapStats[ui.mapStatSelected], Bounds{}, value))
		{
			return;
		}

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		const std::string path = "playerstatsbymap[" + std::to_string(ui.mapSelected) +
			"]/stats[" + std::to_string(ui.mapStatSelected) + "]/statvalue";
		// Per-map stats are zombies only.
		queueStatWrite(fresh, withPath({}, path, value), "zm");
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		noteOk(std::wstring(L"Set ") + kZmMaps[ui.mapSelected].name + L" " +
			kZmMapStats[ui.mapStatSelected] + L" to " + std::to_wstring(value) +
			L" — lands at the next menu refresh.", watch);
	}

	// Factory tab: asks the patch to repeat the last factory spin it saw,
	// `gumspin` times. Each spin is a real purchase the server makes, so it
	// spends Liquid Divinium the account really has and the gums stay. A new
	// gumspin_request each press is what makes the same count run again.
	void onSpinClicked()
	{
		const Stopwatch watch;
		if (!requirePatch(L"Spin"))
		{
			return;
		}
		unsigned long long count = 0;
		if (!readValue(ui.spinsField, L"Spins", Bounds{ 1, kMaxSpins }, count))
		{
			return;
		}

		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		fresh.set("gumspin", std::to_string(count));
		fresh.set("gumspin_request", std::to_string(GetTickCount64()));
		if (!commitProfileWrite(fresh, watch))
		{
			return;
		}
		noteOk(L"Asked the patch for " + std::to_wstring(count) +
			(count == 1 ? L" spin" : L" spins") +
			L" — each one spends real Liquid Divinium.", watch);
	}

	void onSpinStopClicked()
	{
		const Stopwatch watch;
		cfg::Config fresh;
		if (!loadForEdit(fresh, watch))
		{
			return;
		}
		fresh.set("gumspin", "0");
		if (!saveAndAdopt(fresh))
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		noteOk(L"Asked the patch to stop spinning.", watch);
	}

	// Closing while the loader thread is mid-injection would end this process
	// with remote calls into the game half done: a reload could be left with
	// the old patch unloaded and the new one never started. So the window
	// stays until the injection reports back.
	void closeWindow()
	{
		if (ui.injecting)
		{
			noteInfo(L"Still starting the patch — the window closes once it is done.");
			ui.closeWhenInjected = true;
			InvalidateRect(ui.window, nullptr, FALSE);
			return;
		}
		DestroyWindow(ui.window);
	}

	void showTab(Tab tab)
	{
		ui.tab = tab;
		layout();
		if (tab == Tab::Stats)
		{
			refilterStats();
		}
	}

	void activate(const Widget& widget)
	{
		switch (widget.id)
		{
		case IdTabSetup:
		case IdTabUnlocks:
		case IdTabStats:
		case IdTabMaps:
		case IdTabFactory:
			ui.hovered = IdNone;
			showTab(static_cast<Tab>(widget.id - IdTabSetup));
			break;
		case IdTree:
		{
			// One segment per tree: clicking one picks that list of names.
			int wanted = static_cast<int>(ui.statsTree);
			for (int seg = 0; seg < kStatsTreeCount; ++seg)
			{
				if (inside(statsSegment(widget.bounds, seg), ui.lastClick))
				{
					wanted = seg;
					break;
				}
			}
			if (wanted != static_cast<int>(ui.statsTree))
			{
				ui.statsTree = static_cast<StatsTree>(wanted);
				ui.statSelected = -1;
				ui.statScroll = 0;
				refilterStats();
				noteInfo(L"Showing " + statsTreeLabel(ui.statsTree) +
					L" stat names — Apply writes into that tree.");
			}
			break;
		}
		case IdApplyStat:
			onApplyStatClicked();
			break;
		case IdMapApply:
			onMapApplyClicked();
			break;
		case IdSetRank:
			onSetRankClicked();
			break;
		case IdSpin:
			onSpinClicked();
			break;
		case IdSpinStop:
			onSpinStopClicked();
			break;
		case IdInject:
			onInjectClicked();
			break;
		case IdFriends:
		case IdMods:
		case IdAuto:
		case IdAutoUpdate:
		case IdAutoReload:
		case IdWriteItems:
		case IdWriteLevels:
		case IdWritePro:
		case IdWriteCamos:
		case IdWriteBits:
		case IdWriteMusic:
		case IdWriteMarket:
		case IdWriteMissions:
		case IdWriteHistory:
			if (bool* value = switchValue(widget.id))
			{
				*value = !*value;
			}
			noteInfo(L"Changed — press Save to apply it.");
			break;
		case IdUnlock:
			onUnlockClicked();
			break;
		case IdWriteProfile:
			onWriteProfileClicked();
			break;
		case IdUpdate:
			openReleasePage();
			break;
		case IdSave:
			onSaveClicked();
			break;
		case IdClose:
			closeWindow();
			break;
		default:
			if (isRow(widget.id, kMapRowBase, kMapCount))
			{
				ui.mapSelected = widget.id - kMapRowBase;
				noteInfo(std::wstring(L"Map: ") + kZmMaps[ui.mapSelected].name);
				break;
			}
			if (isRow(widget.id, kMapStatRowBase, kMapStatCount))
			{
				ui.mapStatSelected = widget.id - kMapStatRowBase;
				noteInfo(std::wstring(L"Stat: ") + kZmMapStats[ui.mapStatSelected]);
				break;
			}
			if (isRow(widget.id, kStatRowBase, kStatRows))
			{
				const int row = widget.id - kStatRowBase;
				const int match = ui.statScroll + row;
				if (match >= 0 && match < static_cast<int>(ui.statMatches.size()))
				{
					ui.statSelected = ui.statMatches[match];
					noteInfo(L"Stat picked — type a number and press Apply.");
				}
			}
			break;
		}
		ui.unsavedCache = hasUnsavedChanges();
		InvalidateRect(ui.window, nullptr, FALSE);
	}

	// Painting
	void drawText(HDC dc, const std::wstring& text, HFONT font, theme::Rgb colour,
		RECT bounds, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE, int tracking = 0)
	{
		SelectObject(dc, font);
		SetTextColor(dc, colour.ref());
		SetBkMode(dc, TRANSPARENT);
		SetTextCharacterExtra(dc, tracking ? scale(tracking) : 0);
		DrawTextW(dc, text.c_str(), -1, &bounds, format);
		SetTextCharacterExtra(dc, 0);
	}

	// Oldest visible entry, honouring the scroll offset.
	int activityFirstVisible()
	{
		const int total = static_cast<int>(ui.activity.size());
		int first = total - kActivityLines - ui.activityScroll;
		if (first < 0)
		{
			first = 0;
		}
		return first;
	}

	theme::Rgb activityColour(const Activity& entry)
	{
		switch (entry.result)
		{
		case Result::Ok:		return theme::live;
		case Result::Failed:	return theme::danger;
		case Result::Info:
		default:			return theme::idle;
		}
	}

	theme::Rgb patchColour()
	{
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			return theme::live;
		case inject::State::PatchNotLoaded:
			return theme::accent;
		case inject::State::GameNotRunning:
		default:
			return theme::idle;
		}
	}

	void fillRect(Gdiplus::Graphics& graphics, const RECT& bounds, const Gdiplus::Color& colour)
	{
		Gdiplus::SolidBrush brush(colour);
		graphics.FillRectangle(&brush,
			static_cast<Gdiplus::REAL>(bounds.left), static_cast<Gdiplus::REAL>(bounds.top),
			static_cast<Gdiplus::REAL>(bounds.right - bounds.left),
			static_cast<Gdiplus::REAL>(bounds.bottom - bounds.top));
	}

	void fillDot(Gdiplus::Graphics& graphics, const RECT& bounds, const Gdiplus::Color& colour)
	{
		Gdiplus::SolidBrush brush(colour);
		graphics.FillEllipse(&brush,
			static_cast<Gdiplus::REAL>(bounds.left), static_cast<Gdiplus::REAL>(bounds.top),
			static_cast<Gdiplus::REAL>(bounds.right - bounds.left),
			static_cast<Gdiplus::REAL>(bounds.bottom - bounds.top));
	}

	// A hairline between groups.
	void paintRule(Gdiplus::Graphics& graphics, const RECT& rule)
	{
		fillRect(graphics, rule, theme::line.color());
	}

	// The sunken box behind every text field, and behind the activity lines.
	void paintFieldBox(Gdiplus::Graphics& graphics, const RECT& box)
	{
		const Gdiplus::RectF bounds = theme::toRectF(box);
		const float radius = static_cast<float>(scale(8));
		theme::fillRounded(graphics, bounds, radius, theme::field.color());
		theme::strokeRounded(graphics, bounds, radius, theme::line.color());
	}

	// A list row: a selection band rather than a button - tinted when it is
	// the chosen one, faint under the mouse, nothing otherwise.
	void paintRowBand(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds,
		bool chosen, bool hot)
	{
		if (chosen || hot)
		{
			theme::fillRounded(graphics, bounds, static_cast<float>(scale(6)),
				chosen ? theme::accent.color(38) : theme::surface.color());
		}
	}

	const RECT& tabBounds(Tab tab)
	{
		const RECT* const tabs[kTabCount] = {
			&ui.box.tabSetup, &ui.box.tabUnlocks, &ui.box.tabStats, &ui.box.tabMaps,
			&ui.box.tabFactory };
		return *tabs[static_cast<int>(tab)];
	}

	// The action pill at the right of the Unlock All hero.
	RECT heroPill(const RECT& hero)
	{
		return RECT{ hero.right - scale(96), hero.top + scale(18),
			hero.right - scale(24), hero.bottom - scale(18) };
	}

	// How a push button is drawn; both paint passes ask.
	enum class ButtonLook
	{
		PatchLive,   // the inject button once the patch runs: outlined in green
		Filled,      // a primary action that can be taken
		Plain,
	};

	ButtonLook buttonLook(const Widget& widget)
	{
		if (widget.id == IdInject && ui.patch.state == inject::State::PatchLoaded)
		{
			return ButtonLook::PatchLive;
		}
		// Save only lights up when there is something to save.
		if (widget.primary && !ui.injecting && !(widget.id == IdSave && !ui.unsavedCache))
		{
			return ButtonLook::Filled;
		}
		return ButtonLook::Plain;
	}

	void paintShapes(Gdiplus::Graphics& graphics, const RECT& client)
	{
		graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

		Gdiplus::SolidBrush backdrop(theme::background.color());
		graphics.FillRectangle(&backdrop, 0, 0, client.right, client.bottom);

		// The header and the footer sit on a slightly lifted band, so the
		// content between them reads as the page.
		fillRect(graphics, RECT{ 0, 0, client.right, ui.box.headerRule.top },
			theme::surface.color(150));
		fillRect(graphics, RECT{ 0, ui.box.footerRule.bottom, client.right, client.bottom },
			theme::surface.color(150));
		paintRule(graphics, ui.box.headerRule);
		paintRule(graphics, ui.box.footerRule);

		// Active tab underline, as wide as its label.
		const RECT& activeTab = tabBounds(ui.tab);
		const RECT underline{ activeTab.left, activeTab.bottom - scale(2),
			activeTab.right - scale(12), activeTab.bottom };
		fillRect(graphics, underline, theme::accent.color());

		if (ui.tab == Tab::Setup)
		{
			paintRule(graphics, ui.box.setupRule1);
			paintRule(graphics, ui.box.setupRule2);
			fillDot(graphics, ui.box.stateDot, patchColour().color());
			paintFieldBox(graphics, ui.box.nameField);
			paintFieldBox(graphics, ui.box.passwordField);
		}
		else if (ui.tab == Tab::Unlocks)
		{
			paintRule(graphics, ui.box.unlockRule);
			paintRule(graphics, ui.box.actionRule);
		}
		else if (ui.tab == Tab::Stats)
		{
			paintRule(graphics, ui.box.listRule);
			paintRule(graphics, ui.box.valueRule);
			paintRule(graphics, ui.box.rankRule);
			paintFieldBox(graphics, ui.box.searchField);
			paintFieldBox(graphics, ui.box.valueField);
			paintFieldBox(graphics, ui.box.levelField);
			paintFieldBox(graphics, ui.box.prestigeField);
		}
		else if (ui.tab == Tab::Maps)
		{
			paintRule(graphics, ui.box.mapValueRule);
			paintFieldBox(graphics, ui.box.mapValueField);
		}
		else if (ui.tab == Tab::Factory)
		{
			paintRule(graphics, ui.box.factoryRule);
			paintFieldBox(graphics, ui.box.spinsField);
		}

		for (const Widget& widget : ui.widgets)
		{
			const Gdiplus::RectF bounds = theme::toRectF(widget.bounds);
			const bool hot = ui.hovered == widget.id;
			const bool down = ui.pressed == widget.id && hot;

			switch (widget.kind)
			{
			case WidgetKind::Switch:
			{
				const bool* value = switchValue(widget.id);
				const bool on = value && *value;
				const float radius = bounds.Height / 2.0f;
				theme::fillRounded(graphics, bounds, radius,
					on ? (hot ? theme::accentHover : theme::accent).color()
					   : theme::idle.color(hot ? 255 : 190));

				const float inset = bounds.Height * 0.14f;
				const float size = bounds.Height - inset * 2.0f;
				const float x = on ? bounds.GetRight() - size - inset : bounds.X + inset;
				Gdiplus::SolidBrush knob(on ? theme::accentDark.color() : theme::text.color(235));
				graphics.FillEllipse(&knob, x, bounds.Y + inset, size, size);
				break;
			}
			case WidgetKind::Hero:
			{
				const float radius = static_cast<float>(scale(10));
				theme::fillRounded(graphics, bounds, radius,
					theme::field.color(down ? 255 : 235));
				theme::strokeRounded(graphics, bounds, radius,
					(hot ? theme::accent : theme::line).color(), 1.5f);

				const Gdiplus::RectF pill = theme::toRectF(heroPill(widget.bounds));
				theme::fillRounded(graphics, pill, pill.Height / 2.0f,
					(hot ? theme::accentHover : theme::accent).color(down ? 225 : 255));
				break;
			}
			case WidgetKind::Chip:
			{
				const float radius = static_cast<float>(scale(7));
				theme::fillRounded(graphics, bounds, radius, theme::field.color());

				if (widget.id == IdTree)
				{
					// Three segments; the one in use is tinted, so it reads as a
					// choice rather than a label.
					theme::fillRounded(graphics,
						theme::toRectF(statsSegment(widget.bounds,
							static_cast<int>(ui.statsTree)), static_cast<float>(scale(3))),
						radius, theme::accent.color(36));

					Gdiplus::Pen divider(theme::line.color(), 1.0f);
					for (int cut = 1; cut < kStatsTreeCount; ++cut)
					{
						const int x = statsSegment(widget.bounds, cut).left;
						graphics.DrawLine(&divider,
							static_cast<Gdiplus::REAL>(x),
							static_cast<Gdiplus::REAL>(widget.bounds.top + scale(7)),
							static_cast<Gdiplus::REAL>(x),
							static_cast<Gdiplus::REAL>(widget.bounds.bottom - scale(7)));
					}
				}

				theme::strokeRounded(graphics, bounds, radius,
					(hot ? theme::accent : theme::line).color());
				break;
			}
			case WidgetKind::Button:
			{
				if (isRow(widget.id, kMapRowBase, kMapCount))
				{
					paintRowBand(graphics, bounds, widget.id - kMapRowBase == ui.mapSelected, hot);
					break;
				}
				if (isRow(widget.id, kMapStatRowBase, kMapStatCount))
				{
					paintRowBand(graphics, bounds,
						widget.id - kMapStatRowBase == ui.mapStatSelected, hot);
					break;
				}
				if (isRow(widget.id, kStatRowBase, kStatRows))
				{
					const int match = ui.statScroll + (widget.id - kStatRowBase);
					if (match < static_cast<int>(ui.statMatches.size()))
					{
						paintRowBand(graphics, bounds, ui.statMatches[match] == ui.statSelected, hot);
					}
					break;
				}

				const float radius = static_cast<float>(scale(7));
				switch (buttonLook(widget))
				{
				case ButtonLook::PatchLive:
					theme::fillRounded(graphics, bounds, radius, theme::surface.color());
					theme::strokeRounded(graphics, bounds, radius, theme::live.color(150));
					break;
				case ButtonLook::Filled:
					theme::fillRounded(graphics, bounds, radius,
						(hot ? theme::accentHover : theme::accent).color(down ? 220 : 255));
					break;
				case ButtonLook::Plain:
					theme::fillRounded(graphics, bounds, radius,
						theme::surface.color(down ? 255 : 210));
					theme::strokeRounded(graphics, bounds, radius,
						(hot ? theme::textMuted : theme::line).color());
					break;
				}
				break;
			}
			case WidgetKind::TabStop:
			default:
				break;
			}
		}

		// The activity box: a sunken panel, so it reads as output rather
		// than another control, with one dot per visible line coloured by
		// how that action ended.
		paintFieldBox(graphics, ui.box.activityBox);
		const int total = static_cast<int>(ui.activity.size());
		const int first = activityFirstVisible();
		for (int row = 0; row < kActivityLines && first + row < total; ++row)
		{
			const Activity& entry = ui.activity[static_cast<std::size_t>(first + row)];
			const RECT& line = ui.box.activityLines[row];
			const int middle = (line.top + line.bottom) / 2;
			const RECT dot{ line.left + scale(12), middle - scale(3),
				line.left + scale(18), middle + scale(3) };
			fillDot(graphics, dot, activityColour(entry).color());
		}
	}

	void paintText(HDC dc)
	{
		drawText(dc, L"T7 PATCH", ui.fontTitle, theme::text, ui.box.title,
			DT_LEFT | DT_VCENTER | DT_SINGLELINE, 3);
		if (ui.updateAvailable)
		{
			const bool hot = ui.hovered == IdUpdate;
			drawText(dc, L"Update " + ui.updateLatest + L" available →", ui.fontSub,
				hot ? theme::accentHover : theme::accent, ui.box.version,
				DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}
		else
		{
			drawText(dc, kVersionLabel, ui.fontSub, theme::textFaint, ui.box.version,
				DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}

		for (const Widget& widget : ui.widgets)
		{
			if (widget.kind != WidgetKind::TabStop)
			{
				continue;
			}
			const bool active = isRow(widget.id, IdTabSetup, kTabCount) &&
				static_cast<Tab>(widget.id - IdTabSetup) == ui.tab;
			RECT label = widget.bounds;
			label.bottom -= scale(8);
			drawText(dc, widget.label, ui.fontTab,
				(active || ui.hovered == widget.id) ? theme::text : theme::textMuted,
				label, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
		}

		if (ui.tab == Tab::Setup)
		{
			drawText(dc, patchStateText(), ui.fontBody, theme::text, ui.box.stateLine);
			drawText(dc, patchStateDetail(), ui.fontSub,
				ui.patch.state == inject::State::PatchLoaded ? theme::live : theme::textMuted,
				ui.box.gateLine);

			drawText(dc, L"Player name", ui.fontLabel, theme::text, ui.box.nameLabel);
			drawText(dc, L"up to 15 characters", ui.fontSub, theme::textFaint,
				ui.box.nameHint, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
			drawText(dc, L"Lobby password", ui.fontLabel, theme::text, ui.box.passwordLabel);
			drawText(dc, L"leave empty to let anyone in", ui.fontSub, theme::textFaint,
				ui.box.passwordHint, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

			const wchar_t* optionLabels[5] = {
				L"Only friends can join my lobby",
				L"Install Workshop mods automatically",
				L"Turn the patch on by itself",
				L"Install updates automatically",
				L"Swap in a new build while the game runs",
			};
			const wchar_t* optionHints[5] = {
				L"Nobody else can find your game in the list.",
				L"Mods a lobby needs are fetched before you join.",
				L"No need to come back here each time you play.",
				L"Fetches a new version on startup and applies it.",
				L"For building the patch. Leave this off to play.",
			};
			for (int i = 0; i < 5; ++i)
			{
				drawText(dc, optionLabels[i], ui.fontBody, theme::text,
					ui.box.optionLabels[i]);
				drawText(dc, optionHints[i], ui.fontSub, theme::textFaint,
					ui.box.optionHints[i]);
			}
		}
		else if (ui.tab == Tab::Unlocks)
		{
			if (const Widget* hero = findWidget(IdUnlock))
			{
				const RECT& heroBounds = hero->bounds;
				const theme::Rgb ink = theme::text;

				RECT title = heroBounds;
				title.left += scale(20);
				title.right -= scale(104);
				title.top += scale(11);
				title.bottom = title.top + scale(22);
				drawText(dc, L"Unlock All", ui.fontHero, ink, title,
					DT_LEFT | DT_VCENTER | DT_SINGLELINE, 1);

				RECT subtitle = heroBounds;
				subtitle.left += scale(20);
				subtitle.right -= scale(104);
				subtitle.top += scale(34);
				subtitle.bottom = subtitle.top + scale(17);
				drawText(dc,
					L"Maxes every weapon, camo and item, and writes it into your profile",
					ui.fontSub, theme::textMuted, subtitle);

				drawText(dc, L"WRITE", ui.fontMicro, theme::accentDark, heroPill(heroBounds),
					DT_CENTER | DT_VCENTER | DT_SINGLELINE, 1);
			}

			drawText(dc, L"Needs the game running with the patch. DLC, maps and gobblegums "
				L"are owned on the server, so this cannot add them.",
				ui.fontSub, theme::textFaint, ui.box.heroHint);

			drawText(dc, L"Or write just part of it", ui.fontLabel, theme::text,
				ui.box.writeLabel);
			drawText(dc, L"Unlock All does everything below. Pick only what you want "
				L"instead, then save.", ui.fontSub, theme::textMuted, ui.box.writeHint);

			const wchar_t* rowLabels[9] = {
				L"Weapons, gear and camos",
				L"Weapon levels and XP",
				L"Pro versions of weapons and perks",
				L"Camo challenges (gold, diamond, dark matter)",
				L"Everything else marked as unlocked",
				L"Music tracks",
				L"Black market cosmetics (cards, icons, paintshop)",
				L"Campaign missions, accolades and collectibles",
				L"Random career stats (kills, wins, time played)",
			};
			for (int i = 0; i < 9; ++i)
			{
				drawText(dc, rowLabels[i], ui.fontBody, theme::text, ui.box.writeRows[i]);
			}
		}
		else if (ui.tab == Tab::Stats)
		{
			drawText(dc, L"Change any of your stats. Type to search, or a number to reach one by index.",
				ui.fontSub, theme::textFaint, ui.box.statsIntro);
			drawText(dc, L"Find a stat", ui.fontLabel, theme::text, ui.box.searchLabel);

			wchar_t count[96]{};
			if (ui.statMatches.size() == ui.commonStats.size() &&
				GetWindowTextLengthW(ui.searchField) == 0)
			{
				_snwprintf(count, 95, L"common ones — type to search all %d",
					statNameCount());
			}
			else
			{
				_snwprintf(count, 95, L"%d of %d shown",
					static_cast<int>(ui.statMatches.size()), statNameCount());
			}
			drawText(dc, count, ui.fontSub, theme::textFaint, ui.box.searchLabel,
				DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

			for (int i = 0; i < kStatRows; ++i)
			{
				const int match = ui.statScroll + i;
				if (match >= static_cast<int>(ui.statMatches.size()))
				{
					break;
				}
				const int index = ui.statMatches[match];
				const bool chosen = index == ui.statSelected;

				RECT name = ui.box.statRows[i];
				name.left += scale(12);
				name.right -= scale(60);
				drawText(dc, statLabel(index), ui.fontBody,
					chosen ? theme::accent : theme::text, name,
					DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

				wchar_t position[32]{};
				_snwprintf(position, 31, L"#%d", index);
				RECT slot = ui.box.statRows[i];
				slot.right -= scale(12);
				drawText(dc, position, ui.fontSub,
					chosen ? theme::accent : theme::textFaint, slot,
					DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
			}

			if (ui.statMatches.empty())
			{
				RECT empty = ui.box.statRows[0];
				empty.left += scale(12);
				drawText(dc, L"No stats match that search.", ui.fontSub,
					theme::textFaint, empty);
			}

			drawText(dc, L"Value", ui.fontLabel, theme::textMuted, ui.box.valueLabel);
			drawText(dc, L"Level", ui.fontLabel, theme::textMuted, ui.box.levelLabel);
			drawText(dc, L"Prestige", ui.fontLabel, theme::textMuted, ui.box.prestigeLabel);
			std::wstring guide = L"Pick a stat, type a number, then press Apply.";
			if (ui.statSelected >= 0)
			{
				const CommonStat* common = commonFor(ui.statSelected);
				const Bounds bounds = boundsFor(ui.statSelected);
				if (common && (bounds.lowest > 0 || bounds.highest < kStatValueMax))
				{
					// Printed from the bounds Apply enforces, so the hint
					// cannot promise a range the write refuses.
					wchar_t said[200]{};
					_snwprintf(said, 199, L"%ls: %llu to %llu. Apply writes it "
						L"straight away.", common->label, bounds.lowest,
						bounds.highest);
					guide = said;
				}
				else if (common && common->note[0] != 0)
				{
					guide = std::wstring(common->label) + L": " + common->note +
						L". Apply writes it straight away.";
				}
				else
				{
					guide = L"Apply writes this number into your stats straight away.";
				}
			}
			drawText(dc, guide, ui.fontSub, theme::textFaint, ui.box.statHint,
				DT_LEFT | DT_TOP | DT_WORDBREAK);
		}
		else if (ui.tab == Tab::Maps)
		{
			drawText(dc, L"Zombies stats kept per map. Pick a map and a stat, then set it.",
				ui.fontSub, theme::textFaint, ui.box.mapsIntro);
			drawText(dc, L"Map", ui.fontLabel, theme::text, ui.box.mapListLabel);
			drawText(dc, L"Stat", ui.fontLabel, theme::text, ui.box.mapStatListLabel);

			for (int i = 0; i < kMapCount; ++i)
			{
				RECT row = ui.box.mapRows[i];
				row.left += scale(12);
				drawText(dc, kZmMaps[i].name, ui.fontBody,
					i == ui.mapSelected ? theme::accent : theme::text, row);
			}
			for (int i = 0; i < kMapStatCount; ++i)
			{
				RECT row = ui.box.mapStatRows[i];
				row.left += scale(12);
				drawText(dc, kZmMapStats[i], ui.fontBody,
					i == ui.mapStatSelected ? theme::accent : theme::text, row);
			}

			drawText(dc, L"Value", ui.fontLabel, theme::textMuted, ui.box.mapValueLabel);
			drawText(dc, std::wstring(kZmMaps[ui.mapSelected].name) + L" · " +
				kZmMapStats[ui.mapStatSelected] +
				L" — written while you play, like any other stat.",
				ui.fontSub, theme::textFaint, ui.box.mapHint,
				DT_LEFT | DT_TOP | DT_WORDBREAK);
		}
		else if (ui.tab == Tab::Factory)
		{
			drawText(dc, L"Spins the zombies Gobblegum factory for you. Every spin is a real "
				L"purchase: it spends your Liquid Divinium, and the gums stay on your account.",
				ui.fontSub, theme::textMuted, ui.box.factoryIntro,
				DT_LEFT | DT_TOP | DT_WORDBREAK);

			const wchar_t* steps[3] = {
				L"1   In game, open the factory and spin it once by hand.",
				L"2   Type how many more spins you want, then press Spin.",
				L"3   It stops on its own when the divinium runs out. Stop ends it sooner.",
			};
			for (int i = 0; i < 3; ++i)
			{
				drawText(dc, steps[i], ui.fontBody, theme::text, ui.box.factorySteps[i]);
			}

			drawText(dc, L"Spins", ui.fontLabel, theme::textMuted, ui.box.spinsLabel);
			drawText(dc, L"1 to 1000. The patch repeats the last spin it saw in this game "
				L"session, about one and a half seconds apart, and reports each step under Activity.",
				ui.fontSub, theme::textFaint, ui.box.spinsHint,
				DT_LEFT | DT_TOP | DT_WORDBREAK);
		}

		for (const Widget& widget : ui.widgets)
		{
			switch (widget.kind)
			{
			case WidgetKind::Chip:
			{
				if (widget.id == IdTree)
				{
					for (int seg = 0; seg < kStatsTreeCount; ++seg)
					{
						const bool chosen = seg == static_cast<int>(ui.statsTree);
						drawText(dc, statsTreeLabel(static_cast<StatsTree>(seg)),
							ui.fontSub, chosen ? theme::accent : theme::textMuted,
							statsSegment(widget.bounds, seg),
							DT_CENTER | DT_VCENTER | DT_SINGLELINE);
					}
					break;
				}
				break;
			}
			case WidgetKind::Button:
			{
				theme::Rgb colour = theme::text;
				switch (buttonLook(widget))
				{
				case ButtonLook::PatchLive:
					colour = theme::live;
					break;
				case ButtonLook::Filled:
					colour = theme::accentDark;
					break;
				case ButtonLook::Plain:
					if (widget.id == IdSave)
					{
						colour = theme::textMuted;
					}
					break;
				}
				drawText(dc, widget.label, ui.fontBody, colour, widget.bounds,
					DT_CENTER | DT_VCENTER | DT_SINGLELINE);
				break;
			}
			default:
				break;
			}
		}

		if (ui.unsavedCache)
		{
			drawText(dc, L"Unsaved changes", ui.fontSub, theme::accent, ui.box.unsaved,
				DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}

		drawText(dc, L"Activity", ui.fontLabel, theme::textMuted, ui.box.activityLabel);
		{
			const int total = static_cast<int>(ui.activity.size());
			const int first = activityFirstVisible();
			if (total > kActivityLines)
			{
				wchar_t range[64]{};
				_snwprintf(range, 63, L"%d-%d of %d", first + 1,
					first + kActivityLines, total);
				drawText(dc, range, ui.fontSub, theme::textFaint, ui.box.activityLabel,
					DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
			}

			if (total == 0)
			{
				RECT empty = ui.box.activityLines[0];
				empty.left += scale(26);
				drawText(dc, L"Nothing yet - what the window does shows up here.",
					ui.fontSub, theme::textFaint, empty);
			}

			for (int row = 0; row < kActivityLines && first + row < total; ++row)
			{
				const Activity& entry = ui.activity[static_cast<std::size_t>(first + row)];
				const RECT& line = ui.box.activityLines[row];

				wchar_t clock[32]{};
				_snwprintf(clock, 31, L"%02d:%02d:%02d", entry.at.wHour,
					entry.at.wMinute, entry.at.wSecond);
				RECT when = line;
				when.left += scale(26);
				when.right = line.left + scale(78);
				drawText(dc, clock, ui.fontSub, theme::textFaint, when);

				RECT what = line;
				what.left += scale(84);
				what.right -= scale(82);
				drawText(dc, entry.text, ui.fontSub,
					entry.result == Result::Failed ? theme::danger : theme::text, what,
					DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

				if (entry.timed)
				{
					wchar_t took[32]{};
					_snwprintf(took, 31, L"%u ms", entry.ms);
					RECT duration = line;
					duration.right -= scale(12);
					drawText(dc, took, ui.fontSub, theme::textFaint, duration,
						DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
				}
			}
		}
	}

	void paint(HWND window)
	{
		PAINTSTRUCT ps{};
		const HDC dc = BeginPaint(window, &ps);

		RECT client{};
		GetClientRect(window, &client);

		// Only the damaged rectangle is drawn and copied back. Hovering one
		// widget damages that widget alone, so the anti-aliased work stays
		// proportional to what actually changed rather than the whole window.
		RECT dirty = ps.rcPaint;
		if (IsRectEmpty(&dirty))
		{
			dirty = client;
		}
		const int width = dirty.right - dirty.left;
		const int height = dirty.bottom - dirty.top;

		if (!ui.backBuffer || ui.backBufferSize.cx != client.right ||
			ui.backBufferSize.cy != client.bottom)
		{
			if (ui.backBuffer)
			{
				DeleteObject(ui.backBuffer);
			}
			ui.backBuffer = CreateCompatibleBitmap(dc, client.right, client.bottom);
			ui.backBufferSize = SIZE{ client.right, client.bottom };
		}

		const HDC memory = CreateCompatibleDC(dc);
		const HGDIOBJ previous = SelectObject(memory, ui.backBuffer);
		IntersectClipRect(memory, dirty.left, dirty.top, dirty.right, dirty.bottom);
		{
			Gdiplus::Graphics graphics(memory);
			graphics.SetClip(Gdiplus::Rect(dirty.left, dirty.top, width, height));
			paintShapes(graphics, client);
		}
		paintText(memory);
		BitBlt(dc, dirty.left, dirty.top, width, height,
			memory, dirty.left, dirty.top, SRCCOPY);

		SelectObject(memory, previous);
		DeleteDC(memory);
		EndPaint(window, &ps);
	}

	// Window
	void enableDarkTitleBar(HWND window)
	{
		using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
		if (const HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
		{
			if (const auto set = reinterpret_cast<SetAttribute>(
				GetProcAddress(dwm, "DwmSetWindowAttribute")))
			{
				const BOOL dark = TRUE;
				set(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
			}
			FreeLibrary(dwm);
		}
	}

	void enableDpiAwareness()
	{
		using SetContext = BOOL(WINAPI*)(HANDLE);
		using SetAwareness = HRESULT(WINAPI*)(int);

		if (const HMODULE user32 = GetModuleHandleW(L"user32.dll"))
		{
			if (const auto set = reinterpret_cast<SetContext>(
				GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
			{
				if (set(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))))
				{
					return;
				}
			}
		}
		if (const HMODULE shcore = LoadLibraryW(L"shcore.dll"))
		{
			const auto set = reinterpret_cast<SetAwareness>(
				GetProcAddress(shcore, "SetProcessDpiAwareness"));
			if (set)
			{
				set(2);
			}
			FreeLibrary(shcore);
			if (set)
			{
				return;
			}
		}
		if (const HMODULE user32 = GetModuleHandleW(L"user32.dll"))
		{
			using SetAware = BOOL(WINAPI*)();
			if (const auto set = reinterpret_cast<SetAware>(
				GetProcAddress(user32, "SetProcessDPIAware")))
			{
				set();
			}
		}
	}

	int windowDpi(HWND window)
	{
		using GetDpi = UINT(WINAPI*)(HWND);
		if (const HMODULE user32 = GetModuleHandleW(L"user32.dll"))
		{
			if (const auto get = reinterpret_cast<GetDpi>(GetProcAddress(user32, "GetDpiForWindow")))
			{
				if (const UINT dpi = get(window); dpi >= 96)
				{
					return static_cast<int>(dpi);
				}
			}
		}
		const HDC dc = GetDC(window);
		const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
		if (dc)
		{
			ReleaseDC(window, dc);
		}
		return dpi >= 96 ? dpi : 96;
	}

	// Repaints just one widget's patch of the window.
	void invalidateWidget(WidgetId id)
	{
		if (id == IdNone)
		{
			return;
		}
		if (const Widget* widget = findWidget(id))
		{
			RECT bounds = widget->bounds;
			InflateRect(&bounds, scale(6), scale(6));   // room for the hover ring
			InvalidateRect(ui.window, &bounds, FALSE);
		}
	}

	void trackHover(POINT point)
	{
		const Widget* widget = widgetAt(point);
		const WidgetId id = widget ? widget->id : IdNone;
		if (id != ui.hovered)
		{
			// Only the two widgets involved change, so only they are redrawn.
			invalidateWidget(ui.hovered);
			ui.hovered = id;
			invalidateWidget(id);

			TRACKMOUSEEVENT track{};
			track.cbSize = sizeof(track);
			track.dwFlags = TME_LEAVE;
			track.hwndTrack = ui.window;
			TrackMouseEvent(&track);
		}
	}

	LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_CTLCOLOREDIT:
		case WM_CTLCOLORSTATIC:
		{
			const HDC dc = reinterpret_cast<HDC>(wParam);
			SetTextColor(dc, theme::text.ref());
			SetBkColor(dc, theme::field.ref());
			return reinterpret_cast<LRESULT>(ui.fieldBrush);
		}
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
			paint(window);
			return 0;
		case WM_MOUSEWHEEL:
		{
			// lParam is in screen coordinates for the wheel.
			POINT at{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ScreenToClient(window, &at);
			const bool up = GET_WHEEL_DELTA_WPARAM(wParam) > 0;

			if (inside(ui.box.activityBox, at))
			{
				// Two lines a notch; up goes back in time.
				const int total = static_cast<int>(ui.activity.size());
				const int most = std::max(total - kActivityLines, 0);
				ui.activityScroll = std::clamp(ui.activityScroll + (up ? 2 : -2), 0, most);
				InvalidateRect(window, nullptr, FALSE);
				return 0;
			}

			if (ui.tab == Tab::Stats)
			{
				// Three rows a notch, never past the last full page.
				const int last = static_cast<int>(ui.statMatches.size()) - kStatRows;
				ui.statScroll = std::max(std::min(ui.statScroll + (up ? -3 : 3), last), 0);
				InvalidateRect(window, nullptr, FALSE);
			}
			return 0;
		}
		case WM_COMMAND:
			if (HIWORD(wParam) == EN_CHANGE)
			{
				if (LOWORD(wParam) == kEditSearch)
				{
					ui.statScroll = 0;
					refilterStats();
					InvalidateRect(window, nullptr, FALSE);
				}
				// The name and password boxes feed the unsaved marker.
				else if (LOWORD(wParam) == kEditName || LOWORD(wParam) == kEditPassword)
				{
					if (const bool now = hasUnsavedChanges(); now != ui.unsavedCache)
					{
						ui.unsavedCache = now;
						// The marker and the Save button both read it.
						const RECT footer = makeRect(240, 504, kWindowWidth, 554);
						InvalidateRect(window, &footer, FALSE);
					}
				}
			}
			return 0;
		case WM_MOUSEMOVE:
			trackHover(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
			return 0;
		case WM_MOUSELEAVE:
			invalidateWidget(ui.hovered);
			ui.hovered = IdNone;
			return 0;
		case WM_SETCURSOR:
			if (ui.hovered != IdNone)
			{
				SetCursor(LoadCursorW(nullptr, IDC_HAND));
				return TRUE;
			}
			break;
		case WM_LBUTTONDOWN:
		{
			const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ui.lastClick = point;
			if (const Widget* widget = widgetAt(point))
			{
				ui.pressed = widget->id;
				SetCapture(window);
				InvalidateRect(window, nullptr, FALSE);
			}
			SetFocus(window);
			return 0;
		}
		case WM_LBUTTONUP:
		{
			const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ui.lastClick = point;
			const WidgetId pressed = ui.pressed;
			ui.pressed = IdNone;
			ReleaseCapture();
			if (const Widget* widget = widgetAt(point); widget && widget->id == pressed)
			{
				const Widget copy = *widget;   // activate() can rebuild the list
				activate(copy);
			}
			else
			{
				InvalidateRect(window, nullptr, FALSE);
			}
			return 0;
		}
		case WM_INSTALL_DONE:
		{
			const std::unique_ptr<update::InstallResult> done(
				reinterpret_cast<update::InstallResult*>(lParam));
			if (!done)
			{
				return 0;
			}
			if (!done->ok)
			{
				append(L"Update failed — " + done->problem + L". Nothing was changed.",
					Result::Failed, true, done->ms);
			}
			else
			{
				ui.updateAvailable = false;
				layout();
				append(L"Updated — restart this window to use the new version.",
					Result::Ok, true, done->ms);
			}
			InvalidateRect(window, nullptr, FALSE);
			return 0;
		}
		case WM_UPDATE_DONE:
		{
			const std::unique_ptr<update::CheckResult> found(
				reinterpret_cast<update::CheckResult*>(lParam));
			if (!found)
			{
				return 0;
			}
			if (!found->reached)
			{
				append(L"Update check failed — could not reach github.com.",
					Result::Failed, true, found->ms);
			}
			else if (found->status == 404)
			{
				append(L"Update check — no release published yet.",
					Result::Info, true, found->ms);
			}
			else if (found->status != 200)
			{
				wchar_t why[96]{};
				_snwprintf(why, 95, L"Update check failed — github.com answered %u.",
					found->status);
				append(why, Result::Failed, true, found->ms);
			}
			else if (found->available)
			{
				ui.updateAvailable = true;
				ui.updateLatest = found->latest;
				ui.updateUrl = found->url;
				layout();   // the version label becomes a link
				if (ui.autoUpdate)
				{
					append(L"Update available: " + found->latest + L" — installing it now.",
						Result::Ok, true, found->ms);
					update::startInstall(window, WM_INSTALL_DONE);
				}
				else
				{
					append(L"Update available: " + found->latest +
						L" — click the version, top right.", Result::Ok, true, found->ms);
				}
			}
			else
			{
				append(L"Up to date.", Result::Ok, true, found->ms);
			}
			InvalidateRect(window, nullptr, FALSE);
			return 0;
		}
		case WM_INJECT_DONE:
		{
			ui.injecting = false;
			const std::unique_ptr<std::wstring> message(reinterpret_cast<std::wstring*>(lParam));
			if (ui.closeWhenInjected)
			{
				DestroyWindow(window);
				return 0;
			}
			refreshPatchStatus();
			refreshInjectLabel();
			if (wParam)
			{
				noteOk(L"The patch is running in Black Ops III.", ui.injectWatch);
			}
			else if (ui.patch.state == inject::State::PatchNotLoaded &&
				!ui.patch.gate.ready())
			{
				// inject::run() refuses with the gate's own wording, which
				// names the game build ("Ready: September 2026, menu up").
				// That build date means nothing to a player, so say it the
				// way the Setup tab does instead.
				noteFail(patchStateDetail(), ui.injectWatch);
			}
			else
			{
				noteFail(message ? *message : std::wstring(L"Could not start the patch."),
					ui.injectWatch);
			}
			return 0;
		}
		case WM_TIMER:
		{
			bool repaint = refreshPatchStatus();
			if (const bool unsaved = hasUnsavedChanges(); unsaved != ui.unsavedCache)
			{
				ui.unsavedCache = unsaved;
				repaint = true;
			}

			const bool wantAuto = ui.autoInject || ui.injectWhenGameAppears;
			if (wantAuto && !ui.injecting &&
				ui.patch.state == inject::State::PatchNotLoaded &&
				ui.patch.pid != 0 && ui.patch.pid != ui.lastTriedPid &&
				ui.patch.gate.ready())
			{
				ui.lastTriedPid = ui.patch.pid;
				startInjection();
				repaint = true;
			}
			if (ui.patch.state == inject::State::GameNotRunning)
			{
				ui.lastTriedPid = 0;
			}

			if (ui.patch.gate.ready())
			{
				if (ui.gateReadyTicks < 1000)
				{
					++ui.gateReadyTicks;
				}
			}
			else
			{
				ui.gateReadyTicks = 0;
			}

			// Auto hot-reload: a patch is already live, autoreload is set, and
			// a fresh build has just been written to the DLL we inject from.
			// Swap it in without a restart. The stamp is rebased before the
			// attempt so a build that crashes or fails to load does not spin
			// here retrying the same bytes - if the swap leaves the game
			// unpatched, the first-injection block above puts it back instead.
			if (ui.autoReload && !ui.injecting &&
				ui.patch.state == inject::State::PatchLoaded)
			{
				const std::uint64_t stamp = util::fileStamp(ui.patchDll);
				if (stamp == 0 || stamp == ui.patchDllStamp)
				{
					ui.patchDllPending = 0;
					ui.patchDllStableTicks = 0;
				}
				else if (stamp != ui.patchDllPending)
				{
					// First tick that has seen this build. A compiler or
					// linker may still be writing it, and mapping a partly
					// written image would be fatal, so note it and wait for
					// the stamp to stop moving.
					ui.patchDllPending = stamp;
					ui.patchDllStableTicks = 1;
				}
				else if (++ui.patchDllStableTicks >= 3)
				{
					// Settled for about a second and a half. Swap only once the
					// gate has also been open for a few seconds: open means a
					// supported build, the window up, a lobby present and the
					// frontend running, which measurement shows is true at the
					// menu and false in a match - so this keeps swaps out of
					// live matches, where a failure would take everyone else
					// in the lobby down too. Requiring it to hold for several
					// ticks also keeps the swap off the moment the player
					// lands back on the menu, when the lobby is being remade.
					// Until then the change just waits here.
					if (ui.gateReadyTicks >= 6)
					{
						ui.patchDllStamp = stamp;
						ui.patchDllPending = 0;
						ui.patchDllStableTicks = 0;
						startInjection(true);
						repaint = true;
					}
				}
			}

			// A stat beats reading the file twice a second. Every line added
			// since the last tick is shown, not just the newest: the patch can
			// log several in one tick (a write's result and a spin step, say).
			const std::uint64_t logStamp = util::fileStamp(ui.unlockLogPath);
			const bool logChanged = logStamp != ui.unlockLogStamp;
			ui.unlockLogStamp = logStamp;
			if (logChanged)
			{
				const std::vector<std::wstring> lines =
					cfg::newLinesOf(ui.unlockLogPath, ui.unlockLogOffset);
				for (const std::wstring& line : lines)
				{
					if (notePatchLine(line))
					{
						++ui.unlockLogLines;
					}
				}
				if (!lines.empty())
				{
					ui.unlockLog = lines.back();
					repaint = true;
				}
			}

			if (ui.writeWatchArmed)
			{
				if (ui.unlockLogLines != ui.writeWatchLines)
				{
					ui.writeWatchArmed = false;   // the patch answered
				}
				else if (ui.writeWatch.ms() > 10000)
				{
					ui.writeWatchArmed = false;
					// The patch logs a line for every request, so silence means
					// it never saw this one, not that it skipped it.
					noteFail(L"The patch did not answer within 10 seconds. It reports every "
						L"write, so it never saw this one — check it is turned on in the game.");
					repaint = true;
				}
			}
			if (const std::uint64_t modified = ui.config.modified();
				modified != 0 && modified != ui.lastModified)
			{
				reloadFromDisk();
				repaint = true;
			}
			if (repaint)
			{
				InvalidateRect(window, nullptr, FALSE);
			}
			return 0;
		}
		case WM_DPICHANGED:
			ui.dpi = HIWORD(wParam);
			destroyFonts();
			createFonts();
			layout();
			if (const RECT* suggested = reinterpret_cast<RECT*>(lParam))
			{
				SetWindowPos(window, nullptr, suggested->left, suggested->top,
					suggested->right - suggested->left, suggested->bottom - suggested->top,
					SWP_NOZORDER | SWP_NOACTIVATE);
			}
			InvalidateRect(window, nullptr, TRUE);
			return 0;
		case WM_KEYDOWN:
			if (wParam == VK_ESCAPE)
			{
				closeWindow();
				return 0;
			}
			if (wParam == VK_TAB)
			{
				showTab(static_cast<Tab>((static_cast<int>(ui.tab) + 1) % kTabCount));
				InvalidateRect(window, nullptr, FALSE);
				return 0;
			}
			break;
		case WM_CLOSE:
			closeWindow();
			return 0;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			break;
		}
		return DefWindowProcW(window, message, wParam, lParam);
	}

	void showError(const std::wstring& text)
	{
		MessageBoxW(nullptr, text.c_str(), L"T7 Patch settings", MB_ICONERROR | MB_OK);
	}

	bool createWindow(HINSTANCE instance)
	{
		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.lpfnWndProc = windowProc;
		windowClass.hInstance = instance;
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		windowClass.hbrBackground = nullptr;
		windowClass.lpszClassName = L"T7PatchSettings";

		// Resource 1 is the app icon (assets/app.rc, compiled by build.ps1
		// through windres). Explorer and the taskbar find it on their own;
		// the title bar and alt-tab only show it if the class carries it.
		// Built without windres these come back null.
		windowClass.hIcon = static_cast<HICON>(LoadImageW(instance,
			MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
			GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
		windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance,
			MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
			GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
		if (!RegisterClassExW(&windowClass))
		{
			showError(L"RegisterClassExW failed.");
			return false;
		}

		const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
		ui.window = CreateWindowExW(0, windowClass.lpszClassName, L"T7 Patch",
			style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, instance, nullptr);
		if (!ui.window)
		{
			showError(L"CreateWindowExW failed.");
			return false;
		}

		ui.dpi = windowDpi(ui.window);
		createFonts();
		ui.fieldBrush = CreateSolidBrush(theme::field.ref());
		enableDarkTitleBar(ui.window);

		RECT frame{ 0, 0, scale(kWindowWidth), scale(kWindowHeight) };
		AdjustWindowRect(&frame, style, FALSE);
		const int width = frame.right - frame.left;
		const int height = frame.bottom - frame.top;
		SetWindowPos(ui.window, nullptr,
			(GetSystemMetrics(SM_CXSCREEN) - width) / 2,
			(GetSystemMetrics(SM_CYSCREEN) - height) / 2,
			width, height, SWP_NOZORDER);

		// The only real child controls. layout() places and shows them.
		const auto createField = [&](int id, DWORD extraStyle, int maxLength)
		{
			const HWND field = CreateWindowExW(0, L"EDIT", L"",
				WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | extraStyle, 0, 0, 10, 10,
				ui.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
			SendMessageW(field, EM_SETLIMITTEXT, maxLength, 0);
			return field;
		};
		ui.nameField = createField(kEditName, 0, 15);   // the patch's name buffer
		ui.passwordField = createField(kEditPassword, 0, 1023);
		ui.searchField = createField(kEditSearch, 0, 64);
		ui.valueField = createField(kEditValue, ES_NUMBER, 10);
		ui.levelField = createField(kEditLevel, ES_NUMBER, 4);
		ui.prestigeField = createField(kEditPrestige, ES_NUMBER, 3);
		ui.spinsField = createField(kEditSpins, ES_NUMBER, 4);
		SetWindowTextW(ui.spinsField, L"10");

		layout();
		SetTimer(ui.window, 1, 500, nullptr);
		return true;
	}

	int runPrintMode(const cfg::Config& config)
	{
		FILE* out = stdout;
		if (AttachConsole(ATTACH_PARENT_PROCESS))
		{
			if (FILE* attached = freopen("CONOUT$", "w", stdout))
			{
				out = attached;
			}
		}

		const auto line = [&](const wchar_t* label, const std::wstring& value)
		{
			std::fwprintf(out, L"%-16ls%ls\n", label, value.c_str());
		};
		const auto flag = [&](const wchar_t* label, const char* key, bool fallback)
		{
			line(label, config.flag(key, fallback) ? L"true" : L"false");
		};

		line(L"config", config.path());
		line(L"exists", config.exists() ? L"true" : L"false");
		line(L"playername", widen(config.get("playername", kDefaultPlayerName)));
		flag(L"isfriendsonly", "isfriendsonly", true);
		flag(L"autoinstallmods", "autoinstallmods", false);
		flag(L"autoupdate", "autoupdate", false);
		flag(L"autoinject", "autoinject", false);
		line(L"statsmode", widen(config.get("statsmode", "auto")));
		flag(L"write items", "unlock_items", true);
		flag(L"write levels", "unlock_levels", true);
		flag(L"write pro", "unlock_pro", true);
		flag(L"write bits", "unlock_bits", true);
		flag(L"write music", "unlock_music", true);
		flag(L"write camos", "unlock_camos", false);
		flag(L"write market", "unlock_blackmarket", true);
		flag(L"write missions", "unlock_missions", false);
		line(L"patch dll", ui.patchDll);
		line(L"game pid", std::to_wstring(ui.patch.pid));
		line(L"patch state", patchStateText());
		line(L"game build", ui.patch.gate.build);
		line(L"gate", ui.patch.gate.describe());
		std::fflush(out);
		return 0;
	}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
	std::wstring explicitPath;
	bool printOnly = false;
	bool injectOnly = false;
	int argumentCount = 0;
	if (LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount))
	{
		for (int i = 1; i < argumentCount; ++i)
		{
			const std::wstring argument = arguments[i];
			// -name, --name and /name all work.
			const auto isSwitch = [&](const wchar_t* name)
			{
				return argument == std::wstring(L"-") + name ||
					argument == std::wstring(L"--") + name ||
					argument == std::wstring(L"/") + name;
			};
			if (isSwitch(L"print"))
			{
				printOnly = true;
			}
			else if (isSwitch(L"inject"))
			{
				injectOnly = true;
			}
			else
			{
				explicitPath = argument;
			}
		}
		LocalFree(arguments);
	}

	ui.patchDll = inject::findPatchDll();
	ui.patchDllStamp = util::fileStamp(ui.patchDll);

	if (!ui.config.load(cfg::findConfig(explicitPath)))
	{
		showError(L"Could not read " + ui.config.path());
		return 1;
	}

	if (printOnly)
	{
		ui.patch = inject::status(ui.patchDll);
		return runPrintMode(ui.config);
	}

	if (injectOnly)
	{
		std::wstring message;
		const bool ok = inject::run(ui.patchDll, message);
		MessageBoxW(nullptr, message.c_str(), L"T7 Patch",
			ok ? MB_ICONINFORMATION | MB_OK : MB_ICONWARNING | MB_OK);
		return ok ? 0 : 1;
	}

	enableDpiAwareness();

	Gdiplus::GdiplusStartupInput startupInput;
	ULONG_PTR gdiplusToken = 0;
	if (Gdiplus::GdiplusStartup(&gdiplusToken, &startupInput, nullptr) != Gdiplus::Ok)
	{
		showError(L"GDI+ failed to start.");
		return 1;
	}

	if (!createWindow(instance))
	{
		Gdiplus::GdiplusShutdown(gdiplusToken);
		return 1;
	}

	adoptConfig();
	refilterStats();
	{
		const std::wstring configPath = ui.config.path();
		const auto cut = configPath.find_last_of(L"\\/");
		ui.unlockLogPath = (cut == std::wstring::npos)
			? std::wstring(L"t7patch.unlocks.log")
			: configPath.substr(0, cut + 1) + L"t7patch.unlocks.log";
		// What is in the log already is history: only lines from now on are
		// shown.
		ui.unlockLog = cfg::lastLineOf(ui.unlockLogPath);
		ui.unlockLogOffset = cfg::sizeOf(ui.unlockLogPath);
		ui.unlockLogStamp = util::fileStamp(ui.unlockLogPath);
	}
	refreshPatchStatus();
	refreshInjectLabel();
	showConfigText();
	update::sweepOldFiles();
	noteInfo(L"Settings file: " + ui.config.path());
	noteInfo(describeTarget());
	update::startCheck(ui.window, WM_UPDATE_DONE, kVersionLabel);

	ShowWindow(ui.window, SW_SHOW);
	UpdateWindow(ui.window);

	MSG message{};
	while (GetMessageW(&message, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}

	destroyFonts();
	for (const HGDIOBJ object : { static_cast<HGDIOBJ>(ui.fieldBrush),
		static_cast<HGDIOBJ>(ui.backBuffer) })
	{
		if (object)
		{
			DeleteObject(object);
		}
	}
	Gdiplus::GdiplusShutdown(gdiplusToken);
	return 0;
}
