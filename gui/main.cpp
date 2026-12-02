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
#include "StatNames.h"
#include "StatNamesCp.h"
#include "version.h"   // written by build.ps1

#include <shellapi.h>
#include <windowsx.h>
#include <winhttp.h>

// Declared only for newer SDK targets; handled when the OS sends it and
// ignored otherwise.
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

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
	// The version comes from build\version.h, which build.ps1 writes from
	// ZBR_VERSION_FULL in src/framework.h, so it cannot fall behind the release
	// and make the update check report an update that is not there.
#define T7_WIDE_STR2(x) L"" #x
#define T7_WIDE_STR(x) T7_WIDE_STR2(x)
	constexpr const wchar_t* kVersionLabel =
		L"Version " T7_WIDE_STR(T7_VER_MAJOR) L"." T7_WIDE_STR(T7_VER_MINOR) L" · updated by perked";

	// Layout is in logical pixels at 96 DPI; scale() converts to the monitor.
	constexpr int kWindowWidth = 600;
	constexpr int kWindowHeight = 620;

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
	constexpr int kEditVials = 1007;

	// Liquid divinium.
	//
	// There is no divinium balance in the stats DDL. The count the game shows
	// comes from the Demonware loot service, where it sits with loot_xp and
	// crypto_keys as zb_vials, and nothing written into the stats tree reaches
	// it. `vialsowed` is the only vial member the tree does have (zombies, 8
	// bits, so 0..255) and it reads as vials the server still owes the account
	// rather than a balance - the server may reconcile it away at the next
	// sync. It is offered because it is the only reachable thing, not because
	// it is known to work.
	constexpr const char* kVialsPath = "vialsowed";
	constexpr unsigned long long kVialsMax = 255;

	// Every stat the editor writes lands in a `statvalue` member, which the
	// baked schema records as a 32-bit uint (src/StatsSchema.h). That is the
	// ceiling when the game itself has no tighter one, and it is also why the
	// boxes cannot go through `long`: on Windows that is 32 bits signed, so
	// wcstol saturated anything above 2147483647 and wrote the saturated
	// number without saying so.
	constexpr unsigned long long kStatValueMax = 4294967295ull;
	// The game's own progression caps, shown in the hint and enforced on Apply.
	constexpr unsigned long long kMaxRank = 55;
	constexpr unsigned long long kMaxPrestige = 10;
	constexpr UINT WM_INJECT_DONE = WM_APP + 1;
	constexpr UINT WM_UPDATE_DONE = WM_APP + 2;
	constexpr UINT WM_INSTALL_DONE = WM_APP + 3;

	// Which stats tree the editor is pointed at. The patch has a statsmode
	// key with the same three choices, written on Apply so the value lands
	// in the tree whose names you were reading.
	enum class StatsTree
	{
		Zombies,
		Multiplayer,
		Campaign,
	};

	constexpr int kStatsTreeCount = 3;

	enum class Tab
	{
		Setup,
		Unlocks,
		Stats,
		Maps,
	};

	enum WidgetId
	{
		IdNone = 0,
		IdTabSetup,
		IdTabUnlocks,
		IdTabStats,
		IdTabMaps,
		IdMapApply,
		IdInject,
		IdFriends,
		IdMods,
		IdAuto,
		IdAutoUpdate,
		IdUnlock,
		IdWriteItems,
		IdWriteLevels,
		IdWritePro,
		IdWriteBits,
		IdWriteMusic,
		IdWriteCards,
		IdWriteHistory,
		IdWriteProfile,
		IdUpdate,
		IdHotkey,
		IdSave,
		IdClose,
		IdTree,        // which stats tree the names belong to
		IdApplyStat,
		IdSetRank,
		IdVialsApply,
		IdStatRow,     // + row offset, see kStatRowBase
	};

	// Row widgets get consecutive ids from here.
	constexpr int kStatRowBase = 1000;
	// Map picker rows and the six per-map stats, on the Maps tab.
	constexpr int kMapRowBase = 2000;
	constexpr int kMapStatRowBase = 3000;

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

	struct Hotkey
	{
		const wchar_t* name;
		int virtualKey;
	};

	constexpr Hotkey kHotkeys[] = {
		{ L"None", 0 },
		{ L"F1", 0x70 }, { L"F2", 0x71 }, { L"F3", 0x72 }, { L"F4", 0x73 },
		{ L"F5", 0x74 }, { L"F6", 0x75 }, { L"F7", 0x76 }, { L"F8", 0x77 },
		{ L"F9", 0x78 }, { L"F10", 0x79 }, { L"F11", 0x7A }, { L"F12", 0x7B },
		{ L"Insert", 0x2D }, { L"Delete", 0x2E }, { L"Home", 0x24 },
		{ L"End", 0x23 }, { L"Page Up", 0x21 }, { L"Page Down", 0x22 },
	};

	std::wstring hotkeyName(int virtualKey)
	{
		for (const Hotkey& hotkey : kHotkeys)
		{
			if (hotkey.virtualKey == virtualKey)
			{
				return hotkey.name;
			}
		}
		wchar_t buffer[32]{};
		wsprintfW(buffer, L"0x%02x", virtualKey & 0xFF);
		return buffer;
	}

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

	// Wall-clock for one action. QueryPerformanceCounter rather than
	// GetTickCount: a config write is often under a millisecond.
	struct Stopwatch
	{
		LARGE_INTEGER start{};

		Stopwatch() { QueryPerformanceCounter(&start); }

		unsigned ms() const
		{
			LARGE_INTEGER now{}, frequency{};
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&frequency);
			if (frequency.QuadPart <= 0)
			{
				return 0;
			}
			const long long ticks = now.QuadPart - start.QuadPart;
			return ticks <= 0 ? 0u : static_cast<unsigned>(
				(ticks * 1000) / frequency.QuadPart);
		}
	};

	// Lines drawn in the box, and how many entries are kept behind it.
	constexpr int kActivityLines = 5;
	constexpr std::size_t kActivityMax = 400;

	// Every rectangle the window draws into, so both paint passes and the hit
	// testing agree. Filled in by layout().
	struct Layout
	{
		RECT title{}, version{}, tabSetup{}, tabUnlocks{}, tabStats{}, tabMaps{}, headerRule{};
		// Maps
		RECT mapsIntro{}, mapListLabel{}, mapStatListLabel{};
		RECT mapRows[14]{}, mapStatRows[6]{};
		RECT mapValueRule{}, mapValueLabel{}, mapValueField{}, mapHint{};

		// Setup
		RECT stateDot{}, stateLine{}, gateLine{}, setupRule1{};
		RECT nameLabel{}, nameHint{}, nameField{};
		RECT passwordLabel{}, passwordHint{}, passwordField{}, setupRule2{};
		RECT optionLabels[4]{}, optionHints[4]{};

		// Unlocks
		RECT heroHint{}, unlockRule{}, writeLabel{}, writeHint{};
		RECT writeRows[7]{};
		RECT vialsRule{}, vialsLabel{}, vialsField{}, vialsHint{};

		// Stats editor
		RECT statsIntro{}, searchLabel{}, searchField{}, treeChip{}, listRule{};
		RECT statRows[kStatRows]{};
		RECT valueRule{}, valueLabel{}, valueField{}, statHint{};
		RECT rankRule{}, levelLabel{}, levelField{}, prestigeLabel{}, prestigeField{};

		// Shared footer
		RECT footerRule{}, hotkeyLabel{}, unsaved{};
		RECT activityLabel{}, activityBox{}, activityLines[kActivityLines]{};
	};

	struct Ui
	{
		HWND window = nullptr;
		HWND nameField = nullptr;
		HWND passwordField = nullptr;
		HBRUSH fieldBrush = nullptr;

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

		bool unlockAll = false;
		bool friendsOnly = true;
		bool autoInstallMods = false;
		bool autoInject = false;
		bool autoUpdate = false;
		int hotkey = 0x79;

		// What a stats write should touch.
		bool writeItems = true;
		bool writeLevels = true;
		bool writePro = true;
		bool writeBits = true;
		bool writeMusic = true;
		// Calling cards, driven through unlock_custom (see kCardEntries).
		bool writeCards = false;
		// Faked career counters, also through unlock_custom.
		bool fakeHistory = false;

		std::wstring patchDll;
		inject::Status patch;
		bool injecting = false;
		Stopwatch injectWatch;   // spans startInjection -> WM_INJECT_DONE
		bool injectWhenGameAppears = false;
		unsigned long lastTriedPid = 0;

		// Stats editor
		HWND searchField = nullptr;
		HWND valueField = nullptr;
		HWND levelField = nullptr;
		HWND prestigeField = nullptr;
		HWND vialsField = nullptr;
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
		std::wstring writeWatchLog;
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

	std::wstring widen(const std::string& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
			static_cast<int>(text.size()), nullptr, 0);
		std::wstring out(static_cast<std::size_t>(needed), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
			out.data(), needed);
		return out;
	}

	std::string narrow(const std::wstring& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
			static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<std::size_t>(needed), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
			out.data(), needed, nullptr, nullptr);
		return out;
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

	// ---------------------------------------------------------------------
	// Fonts and layout
	// ---------------------------------------------------------------------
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

	std::wstring injectButtonLabel()
	{
		if (ui.injecting)
		{
			return L"Starting…";
		}
		switch (ui.patch.state)
		{
		case inject::State::PatchLoaded:
			return L"Patch active";
		case inject::State::PatchNotLoaded:
			return L"Turn on patch";
		case inject::State::GameNotRunning:
		default:
			return ui.injectWhenGameAppears ? L"Waiting for game…" : L"Start game";
		}
	}

	const char* const* statNames()
	{
		switch (ui.statsTree)
		{
		case StatsTree::Multiplayer:	return kMpStatNames;
		case StatsTree::Campaign:	return kCpStatNames;
		case StatsTree::Zombies:
		default:			return kZmStatNames;
		}
	}

	int statNameCount()
	{
		switch (ui.statsTree)
		{
		case StatsTree::Multiplayer:	return static_cast<int>(std::size(kMpStatNames));
		case StatsTree::Campaign:	return static_cast<int>(std::size(kCpStatNames));
		case StatsTree::Zombies:
		default:			return static_cast<int>(std::size(kZmStatNames));
		}
	}

	// The statsmode value the patch understands for the current tree.
	const char* statsTreeKey()
	{
		switch (ui.statsTree)
		{
		case StatsTree::Multiplayer:	return "mp";
		case StatsTree::Campaign:	return "cp";
		case StatsTree::Zombies:
		default:			return "zm";
		}
	}

	std::wstring statsTreeLabel(StatsTree tree)
	{
		switch (tree)
		{
		case StatsTree::Multiplayer:	return L"Multiplayer";
		case StatsTree::Campaign:	return L"Campaign";
		case StatsTree::Zombies:
		default:			return L"Zombies";
		}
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

	// Recomputes which stats match the search box.
	// ---------------------------------------------------------------------
	// Per-map zombies stats
	//
	// playerstatsbymap[map]/stats[stat]/statvalue, where both indices come
	// from the zombies DDL's own enums (maps_e and mapsstats_e, read out of
	// the live asset). The list below is those enums in order - the index IS
	// the position, so do not reorder either array.
	//
	// The friendly names are what players call the maps; both they and the
	// raw zm_ names are searchable, since community posts use either.
	// ---------------------------------------------------------------------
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

	// ---------------------------------------------------------------------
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
	// ---------------------------------------------------------------------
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
		{ "rank",              L"Level",                 L"",           1, kMaxRank },
		{ "plevel",            L"Prestige",              L"",           0, kMaxPrestige },
		{ "rankxp",            L"XP toward next level",  L"",           0, kStatValueMax },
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

	// The curated entry for a stat, or nullptr when it is not one of them.
	const CommonStat* commonFor(int index)
	{
		if (index < 0 || index >= statNameCount())
		{
			return nullptr;
		}
		const char* raw = statNames()[index];
		for (const CommonStat& entry : kCommonStats)
		{
			if (std::strcmp(entry.raw, raw) == 0)
			{
				return &entry;
			}
		}
		return nullptr;
	}

	// The curated entry for a stat by its engine name, for the two the rank
	// boxes write without the list being on them.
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

	// Highest playerstatslist index the editor will offer by hand. The game
	// bounds-checks the real arrays and the patch refuses anything it cannot
	// walk, so an index past the end costs a refused write, not a crash.
	// One past the end of the tree in view. The patch refuses an index the
	// live array does not have, so this only stops the editor offering rows
	// that could never be written.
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
			// Resolve the plain-English shortlist for this tree at the same time.
			ui.commonStats.clear();
			for (const CommonStat& entry : kCommonStats)
			{
				for (int i = 0; i < count; ++i)
				{
					if (std::strcmp(names[i], entry.raw) == 0)
					{
						ui.commonStats.push_back(i);
						break;
					}
				}
			}
			ui.statSearchKeysTree = ui.statsTree;
			ui.statSearchKeysValid = true;
		}
		return ui.statSearchKeys;
	}

	void refilterStats()
	{
		const std::string needle = lowered(narrow(fieldText(ui.searchField)));
		ui.statMatches.clear();

		// A plain number reaches that index directly. Campaign stats have no
		// name table in the patch, so this is the only way to touch them.
		if (!needle.empty() &&
			needle.find_first_not_of("0123456789") == std::string::npos)
		{
			const long typed = strtol(needle.c_str(), nullptr, 10);
			if (typed >= 0 && typed <= maxStatIndex())
			{
				ui.statMatches.push_back(static_cast<int>(typed));
			}
		}
		const std::vector<std::string>& keys = statSearchKeys();
		if (needle.empty())
		{
			// Nothing typed: the ones people actually want, in plain words.
			ui.statMatches = ui.commonStats;
			ui.statScroll = 0;
			return;
		}
		const int count = static_cast<int>(keys.size());
		for (int i = 0; i < count; ++i)
		{
			if (!ui.statMatches.empty() && ui.statMatches.front() == i)
			{
				continue;   // already added as a typed index
			}
			if (needle.empty() || keys[i].find(needle) != std::string::npos)
			{
				ui.statMatches.push_back(i);
			}
		}
		if (ui.statScroll > static_cast<int>(ui.statMatches.size()) - 1)
		{
			ui.statScroll = 0;
		}
		if (ui.statScroll < 0)
		{
			ui.statScroll = 0;
		}
	}

	void layout()
	{
		Layout& box = ui.box;

		// Header: wordmark, version, three tabs, one hairline.
		box.title = makeRect(kMargin, 16, 320, 42);
		box.version = makeRect(300, 20, kRight, 40);
		box.tabSetup = makeRect(kMargin, 50, kMargin + 50, 78);
		box.tabUnlocks = makeRect(kMargin + 74, 50, kMargin + 140, 78);
		box.tabStats = makeRect(kMargin + 164, 50, kMargin + 212, 78);
		box.tabMaps = makeRect(kMargin + 236, 50, kMargin + 284, 78);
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

		// Each option is a label with its own one-line explanation.
		const int optionTops[4] = { 300, 338, 376, 414 };
		for (int i = 0; i < 4; ++i)
		{
			box.optionLabels[i] = makeRect(kMargin, optionTops[i], 496, optionTops[i] + 18);
			box.optionHints[i] = makeRect(kMargin, optionTops[i] + 18, 496, optionTops[i] + 34);
		}

		// Unlocks: the hero, then the list of what a profile write includes.
		box.heroHint = makeRect(kMargin, 155, kRight, 173);
		box.unlockRule = makeRect(kMargin, 181, kRight, 182);
		box.writeLabel = makeRect(kMargin, 187, 400, 205);
		box.writeHint = makeRect(kMargin, 205, kRight, 223);
		const int writeTops[7] = { 229, 255, 281, 307, 333, 359, 385 };
		for (int i = 0; i < 7; ++i)
		{
			box.writeRows[i] = makeRect(kMargin, writeTops[i], 496, writeTops[i] + 20);
		}

		// One number on its own row, left of the profile write button.
		box.vialsRule = makeRect(kMargin, 408, kRight, 409);
		box.vialsLabel = makeRect(kMargin, 412, 152, 430);
		box.vialsHint = makeRect(kMargin, 430, 152, 446);
		box.vialsField = makeRect(156, 414, 236, 446);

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
		for (int i = 0; i < 14; ++i)
		{
			const int top = 136 + i * 20;
			box.mapRows[i] = makeRect(kMargin, top, 300, top + 19);
		}
		box.mapStatListLabel = makeRect(312, 114, kRight, 132);
		for (int i = 0; i < 6; ++i)
		{
			const int top = 136 + i * 26;
			box.mapStatRows[i] = makeRect(312, top, kRight, top + 24);
		}
		box.mapValueRule = makeRect(312, 306, kRight, 307);
		box.mapValueLabel = makeRect(312, 314, 370, 346);
		box.mapValueField = makeRect(374, 314, kRight, 346);
		box.mapHint = makeRect(312, 396, kRight, 440);

		// Footer: the in-game key, the save pair, one line of status.
		box.footerRule = makeRect(0, 452, kWindowWidth, 453);
		box.hotkeyLabel = makeRect(kMargin, 462, 150, 486);
		box.unsaved = makeRect(250, 462, 392, 486);

		// The activity box: same on every tab.
		box.activityLabel = makeRect(kMargin, 494, kRight, 510);
		box.activityBox = makeRect(kMargin, 514, kRight, 606);
		for (int i = 0; i < kActivityLines; ++i)
		{
			const int top = 522 + i * 15;
			box.activityLines[i] = makeRect(kMargin, top, kRight, top + 15);
		}

		ui.widgets.clear();
		ui.widgets.push_back({ IdTabSetup, WidgetKind::TabStop, box.tabSetup, L"Setup" });
		ui.widgets.push_back({ IdTabUnlocks, WidgetKind::TabStop, box.tabUnlocks, L"Unlocks" });
		ui.widgets.push_back({ IdTabStats, WidgetKind::TabStop, box.tabStats, L"Stats" });
		ui.widgets.push_back({ IdTabMaps, WidgetKind::TabStop, box.tabMaps, L"Maps" });

		if (ui.tab == Tab::Setup)
		{
			ui.widgets.push_back({ IdInject, WidgetKind::Button,
				makeRect(396, 96, kRight, 130), injectButtonLabel(), true });
			const WidgetId options[4] = { IdFriends, IdMods, IdAuto, IdAutoUpdate };
			for (int i = 0; i < 4; ++i)
			{
				ui.widgets.push_back({ options[i], WidgetKind::Switch,
					makeRect(528, optionTops[i], kRight, optionTops[i] + 22) });
			}
		}
		else if (ui.tab == Tab::Unlocks)
		{
			ui.widgets.push_back({ IdUnlock, WidgetKind::Hero,
				makeRect(kMargin, 92, kRight, 150) });
			const WidgetId rows[7] = { IdWriteItems, IdWriteLevels, IdWritePro,
				IdWriteBits, IdWriteMusic, IdWriteCards, IdWriteHistory };
			for (int i = 0; i < 7; ++i)
			{
				ui.widgets.push_back({ rows[i], WidgetKind::Switch,
					makeRect(528, writeTops[i] - 1, kRight, writeTops[i] + 21) });
			}
			ui.widgets.push_back({ IdVialsApply, WidgetKind::Button,
				makeRect(244, 414, 340, 446), L"Apply" });
			ui.widgets.push_back({ IdWriteProfile, WidgetKind::Button,
				makeRect(392, 414, kRight, 446), L"Save to my profile" });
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
			for (int i = 0; i < 14; ++i)
			{
				ui.widgets.push_back({ static_cast<WidgetId>(kMapRowBase + i),
					WidgetKind::Button, box.mapRows[i] });
			}
			for (int i = 0; i < 6; ++i)
			{
				ui.widgets.push_back({ static_cast<WidgetId>(kMapStatRowBase + i),
					WidgetKind::Button, box.mapStatRows[i] });
			}
			ui.widgets.push_back({ IdMapApply, WidgetKind::Button,
				makeRect(312, 356, 440, 388), L"Apply", true });
		}

		if (ui.updateAvailable)
		{
			ui.widgets.push_back({ IdUpdate, WidgetKind::TabStop, box.version });
		}

		ui.widgets.push_back({ IdHotkey, WidgetKind::Chip, makeRect(158, 460, 240, 488) });
		ui.widgets.push_back({ IdSave, WidgetKind::Button, makeRect(398, 458, 482, 490),
			L"Save", true });
		ui.widgets.push_back({ IdClose, WidgetKind::Button, makeRect(490, 458, kRight, 490),
			L"Close" });

		if (ui.searchField)
		{
			const bool stats = ui.tab == Tab::Stats;
			const bool maps = ui.tab == Tab::Maps;
			const bool unlocks = ui.tab == Tab::Unlocks;
			ShowWindow(ui.searchField, stats ? SW_SHOW : SW_HIDE);
			ShowWindow(ui.levelField, stats ? SW_SHOW : SW_HIDE);
			ShowWindow(ui.prestigeField, stats ? SW_SHOW : SW_HIDE);
			// One value box, shared: the Stats tab and the Maps tab both use it.
			ShowWindow(ui.valueField, (stats || maps) ? SW_SHOW : SW_HIDE);
			const RECT valueBox = maps ? box.mapValueField : box.valueField;
			const int pad = scale(12);
			MoveWindow(ui.searchField, box.searchField.left + pad,
				box.searchField.top + scale(7),
				(box.searchField.right - box.searchField.left) - pad * 2,
				(box.searchField.bottom - box.searchField.top) - scale(14), TRUE);
			MoveWindow(ui.valueField, valueBox.left + pad,
				valueBox.top + scale(7),
				(valueBox.right - valueBox.left) - pad * 2,
				(valueBox.bottom - valueBox.top) - scale(14), TRUE);
			SendMessageW(ui.searchField, WM_SETFONT,
				reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
			MoveWindow(ui.levelField, box.levelField.left + pad,
				box.levelField.top + scale(7),
				(box.levelField.right - box.levelField.left) - pad * 2,
				(box.levelField.bottom - box.levelField.top) - scale(14), TRUE);
			MoveWindow(ui.prestigeField, box.prestigeField.left + pad,
				box.prestigeField.top + scale(7),
				(box.prestigeField.right - box.prestigeField.left) - pad * 2,
				(box.prestigeField.bottom - box.prestigeField.top) - scale(14), TRUE);
			ShowWindow(ui.vialsField, unlocks ? SW_SHOW : SW_HIDE);
			MoveWindow(ui.vialsField, box.vialsField.left + pad,
				box.vialsField.top + scale(7),
				(box.vialsField.right - box.vialsField.left) - pad * 2,
				(box.vialsField.bottom - box.vialsField.top) - scale(14), TRUE);
			SendMessageW(ui.vialsField, WM_SETFONT,
				reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
			SendMessageW(ui.valueField, WM_SETFONT,
				reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
			SendMessageW(ui.levelField, WM_SETFONT,
				reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
			SendMessageW(ui.prestigeField, WM_SETFONT,
				reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
		}

		if (ui.nameField)
		{
			const bool setup = ui.tab == Tab::Setup;
			ShowWindow(ui.nameField, setup ? SW_SHOW : SW_HIDE);
			ShowWindow(ui.passwordField, setup ? SW_SHOW : SW_HIDE);

			const int pad = scale(12);
			MoveWindow(ui.nameField, box.nameField.left + pad, box.nameField.top + scale(7),
				(box.nameField.right - box.nameField.left) - pad * 2,
				(box.nameField.bottom - box.nameField.top) - scale(14), TRUE);
			MoveWindow(ui.passwordField, box.passwordField.left + pad,
				box.passwordField.top + scale(7),
				(box.passwordField.right - box.passwordField.left) - pad * 2,
				(box.passwordField.bottom - box.passwordField.top) - scale(14), TRUE);
			SendMessageW(ui.nameField, WM_SETFONT, reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
			SendMessageW(ui.passwordField, WM_SETFONT, reinterpret_cast<WPARAM>(ui.fontBody), TRUE);
		}
	}

	void refreshInjectLabel()
	{
		for (Widget& widget : ui.widgets)
		{
			if (widget.id == IdInject)
			{
				widget.label = injectButtonLabel();
			}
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
		case IdWriteItems:	return &ui.writeItems;
		case IdWriteLevels:	return &ui.writeLevels;
		case IdWritePro:	return &ui.writePro;
		case IdWriteBits:	return &ui.writeBits;
		case IdWriteMusic:	return &ui.writeMusic;
		case IdWriteCards:	return &ui.writeCards;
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

	// ---------------------------------------------------------------------
	// Config
	// ---------------------------------------------------------------------
	// ---------------------------------------------------------------------
	// The activity box
	//
	// Every action the window performs lands here: what it was, whether it
	// worked, how long it took, and the reason when it did not. One line per
	// entry, newest at the bottom, scrollable with the wheel. The box is on
	// every tab, so a result is never hidden behind the tab you are not on.
	// ---------------------------------------------------------------------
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
	void setStatus(const std::wstring& text)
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

	// ---------------------------------------------------------------------
	// Update check
	//
	// Asks GitHub for the newest published release of the patch and compares
	// its tag with the version this build reports. Read-only: nothing is
	// downloaded and no file is touched. It runs on a worker thread at
	// startup so a slow or missing network never holds the window up, and
	// the result goes into the activity box either way.
	// ---------------------------------------------------------------------
	constexpr const wchar_t* kUpdateHost = L"api.github.com";
	constexpr const wchar_t* kUpdatePath =
		L"/repos/vperked/T7Patch-src/releases/latest";
	constexpr const wchar_t* kReleasesPage =
		L"https://github.com/vperked/T7Patch-src/releases/latest";

	struct Version
	{
		int major = 0;
		int minor = 0;

		bool valid() const { return major > 0 || minor > 0; }
		bool newerThan(const Version& other) const
		{
			return major != other.major ? major > other.major : minor > other.minor;
		}
	};

	// First "<digits>.<digits>" in the text, so it reads both "Version 3.10"
	// and a "v3.11" release tag.
	Version parseVersion(const std::wstring& text)
	{
		for (std::size_t i = 0; i < text.size(); ++i)
		{
			if (!iswdigit(text[i]))
			{
				continue;
			}
			std::size_t cut = i;
			int major = 0;
			while (cut < text.size() && iswdigit(text[cut]))
			{
				major = major * 10 + (text[cut] - L'0');
				++cut;
			}
			if (cut >= text.size() || text[cut] != L'.')
			{
				i = cut;
				continue;
			}
			++cut;
			if (cut >= text.size() || !iswdigit(text[cut]))
			{
				i = cut;
				continue;
			}
			int minor = 0;
			while (cut < text.size() && iswdigit(text[cut]))
			{
				minor = minor * 10 + (text[cut] - L'0');
				++cut;
			}
			return Version{ major, minor };
		}
		return {};
	}

	// One HTTPS GET. Returns the body, or empty with `status` left at what
	// the server said (0 when the request never got that far).
	std::string httpGet(const wchar_t* host, const wchar_t* path, unsigned& status)
	{
		std::string body;
		status = 0;

		// A generic agent: GitHub rejects requests without one, and nothing
		// about the person using this belongs in it.
		const HINTERNET session = WinHttpOpen(L"T7Patch-Updater",
			WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
			WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session)
		{
			return body;
		}
		WinHttpSetTimeouts(session, 4000, 4000, 6000, 6000);

		const HINTERNET connection = WinHttpConnect(session, host,
			INTERNET_DEFAULT_HTTPS_PORT, 0);
		if (!connection)
		{
			WinHttpCloseHandle(session);
			return body;
		}

		const HINTERNET request = WinHttpOpenRequest(connection, L"GET", path,
			nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
			WINHTTP_FLAG_SECURE);
		if (!request)
		{
			WinHttpCloseHandle(connection);
			WinHttpCloseHandle(session);
			return body;
		}

		const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
		bool ok = WinHttpSendRequest(request, headers, static_cast<DWORD>(-1),
			WINHTTP_NO_REQUEST_DATA, 0, 0, 0) != FALSE;
		if (ok)
		{
			ok = WinHttpReceiveResponse(request, nullptr) != FALSE;
		}
		if (ok)
		{
			DWORD code = 0;
			DWORD size = sizeof(code);
			if (WinHttpQueryHeaders(request,
				WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX))
			{
				status = code;
			}

			for (;;)
			{
				DWORD available = 0;
				if (!WinHttpQueryDataAvailable(request, &available) || available == 0)
				{
					break;
				}
				if (body.size() + available > 512 * 1024)
				{
					break;   // a release blob should never be this big
				}
				std::string chunk(available, '\0');
				DWORD read = 0;
				if (!WinHttpReadData(request, chunk.data(), available, &read) || read == 0)
				{
					break;
				}
				chunk.resize(read);
				body += chunk;
			}
		}

		WinHttpCloseHandle(request);
		WinHttpCloseHandle(connection);
		WinHttpCloseHandle(session);
		return body;
	}

	// Pulls one "key":"value" out of a JSON object. Enough for two string
	// fields; a parser would be a library this build does not have.
	std::string jsonField(const std::string& json, const char* key)
	{
		const std::string needle = std::string("\"") + key + "\"";
		std::size_t at = json.find(needle);
		if (at == std::string::npos)
		{
			return {};
		}
		at = json.find(':', at + needle.size());
		if (at == std::string::npos)
		{
			return {};
		}
		++at;
		while (at < json.size() && (json[at] == ' ' || json[at] == '\t'))
		{
			++at;
		}
		if (at >= json.size() || json[at] != '"')
		{
			return {};
		}
		++at;
		std::string value;
		while (at < json.size() && json[at] != '"')
		{
			if (json[at] == '\\' && at + 1 < json.size())
			{
				++at;   // keep it simple: take the escaped char as-is
			}
			value += json[at];
			++at;
		}
		return value;
	}

	struct UpdateResult
	{
		bool reached = false;      // the server answered at all
		unsigned status = 0;
		bool available = false;
		std::wstring latest;       // the release tag
		std::wstring url;
		unsigned ms = 0;
	};

	DWORD WINAPI updateThread(LPVOID)
	{
		const Stopwatch watch;
		auto* result = new UpdateResult();

		unsigned status = 0;
		const std::string body = httpGet(kUpdateHost, kUpdatePath, status);
		result->status = status;
		result->reached = status != 0;
		result->ms = watch.ms();

		if (status == 200)
		{
			const std::wstring tag = widen(jsonField(body, "tag_name"));
			const std::string page = jsonField(body, "html_url");
			result->latest = tag;
			result->url = page.empty() ? kReleasesPage : widen(page);

			const Version latest = parseVersion(tag);
			const Version mine = parseVersion(kVersionLabel);
			result->available = latest.valid() && mine.valid() && latest.newerThan(mine);
		}

		PostMessageW(ui.window, WM_UPDATE_DONE, 0,
			reinterpret_cast<LPARAM>(result));
		return 0;
	}

	void startUpdateCheck()
	{
		if (const HANDLE thread = CreateThread(nullptr, 0, updateThread, nullptr, 0, nullptr))
		{
			CloseHandle(thread);
		}
	}

	void openReleasePage()
	{
		const std::wstring url = ui.updateUrl.empty() ? kReleasesPage : ui.updateUrl;
		ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		setStatus(L"Opened the download page in your browser.");
	}

	// ---------------------------------------------------------------------
	// Installing an update
	//
	// Only reached when "Install updates automatically" is on and the check
	// found a newer release. It downloads the two loose binaries the release
	// publishes (no zip: this build has no unzip of its own) and swaps them
	// in beside the running exe.
	//
	// Windows will not let a running image or a loaded DLL be overwritten,
	// but it will let it be RENAMED. So each file is moved aside to .old and
	// the new one takes its place; the running copy keeps executing from the
	// renamed file and the next start picks up the new one. Leftover .old
	// files are swept at startup.
	//
	// The patch DLL is skipped while the game holds it - renaming it under a
	// running game would leave the game on the old code with no way back.
	// ---------------------------------------------------------------------
	std::wstring folderOf(const std::wstring& path)
	{
		const std::size_t cut = path.find_last_of(L"\\/");
		return cut == std::wstring::npos ? L"." : path.substr(0, cut);
	}

	std::wstring ownExePath()
	{
		wchar_t self[MAX_PATH]{};
		const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
		return (length && length < MAX_PATH) ? std::wstring(self) : std::wstring();
	}

	// Deletes the .old files a previous update left behind.
	void sweepOldFiles()
	{
		const std::wstring here = folderOf(ownExePath());
		for (const wchar_t* name : { L"\\T7PatchSettings.exe.old", L"\\T7Patch.dll.old" })
		{
			DeleteFileW((here + name).c_str());
		}
	}

	// The download URL of one asset in a GitHub release payload. Each asset
	// object carries "name" before "browser_download_url", so the first URL
	// after the matching name is that asset's.
	std::string assetUrl(const std::string& json, const char* assetName)
	{
		const std::string needle = std::string("\"name\":\"") + assetName + "\"";
		const std::size_t at = json.find(needle);
		if (at == std::string::npos)
		{
			return {};
		}
		const std::size_t key = json.find("\"browser_download_url\"", at);
		if (key == std::string::npos)
		{
			return {};
		}
		const std::size_t open = json.find('"', json.find(':', key) + 1);
		if (open == std::string::npos)
		{
			return {};
		}
		const std::size_t close = json.find('"', open + 1);
		return close == std::string::npos ? std::string() : json.substr(open + 1, close - open - 1);
	}

	// Release assets are served from github.com and, after GitHub's redirect,
	// from *.githubusercontent.com. Anything else is not a release of ours.
	bool isReleaseHost(const std::wstring& host)
	{
		const auto endsWith = [&](const wchar_t* suffix)
		{
			const std::size_t length = wcslen(suffix);
			return host.size() >= length &&
				_wcsicmp(host.c_str() + host.size() - length, suffix) == 0;
		};
		return _wcsicmp(host.c_str(), L"github.com") == 0 ||
			endsWith(L".githubusercontent.com");
	}

	// A staged binary has to be what it claims before it replaces a working
	// one: a 64-bit PE of the right kind, and for the patch DLL one that
	// exports the entry point the injector calls. A truncated or HTML-error
	// download fails here instead of becoming the new exe or DLL.
	bool isValidStagedBinary(const std::wstring& path, bool expectDll)
	{
		constexpr DWORD kMaxBinaryBytes = 64u * 1024u * 1024u;
		const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		const DWORD length = GetFileSize(file, nullptr);
		if (length == INVALID_FILE_SIZE || length < 0x400 || length > kMaxBinaryBytes)
		{
			CloseHandle(file);
			return false;
		}
		std::string bytes(length, '\0');
		DWORD read = 0;
		const bool readAll = ReadFile(file, bytes.data(), length, &read, nullptr) && read == length;
		CloseHandle(file);
		if (!readAll)
		{
			return false;
		}

		IMAGE_DOS_HEADER dos{};
		std::memcpy(&dos, bytes.data(), sizeof(dos));
		if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
			static_cast<std::size_t>(dos.e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > bytes.size())
		{
			return false;
		}
		IMAGE_NT_HEADERS64 nt{};
		std::memcpy(&nt, bytes.data() + dos.e_lfanew, sizeof(nt));
		if (nt.Signature != IMAGE_NT_SIGNATURE ||
			nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
			nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
			((nt.FileHeader.Characteristics & IMAGE_FILE_DLL) != 0) != expectDll)
		{
			return false;
		}
		return !expectDll || bytes.find("zbr_run_gamemode_lui") != std::string::npos;
	}

	// GETs a URL to a file. Follows the redirect GitHub uses for assets, so
	// the host is taken from the URL rather than assumed. Succeeds only when
	// every byte the server announced arrived and was written.
	bool downloadTo(const std::wstring& url, const std::wstring& target, unsigned& status)
	{
		status = 0;

		URL_COMPONENTS parts{};
		parts.dwStructSize = sizeof(parts);
		wchar_t host[256]{};
		wchar_t path[2048]{};
		parts.lpszHostName = host;
		parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
		parts.lpszUrlPath = path;
		parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
		if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
		{
			return false;
		}
		if (parts.nScheme != INTERNET_SCHEME_HTTPS)
		{
			return false;   // never fetch an update over plain http
		}
		if (!isReleaseHost(host))
		{
			return false;
		}

		const HINTERNET session = WinHttpOpen(L"T7Patch-Updater",
			WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
			WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session)
		{
			return false;
		}
		WinHttpSetTimeouts(session, 5000, 5000, 20000, 20000);

		bool ok = false;
		if (const HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0))
		{
			const HINTERNET request = WinHttpOpenRequest(connection, L"GET", path,
				nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				WINHTTP_FLAG_SECURE);
			if (request)
			{
				if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
						WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
					WinHttpReceiveResponse(request, nullptr))
				{
					DWORD code = 0;
					DWORD size = sizeof(code);
					WinHttpQueryHeaders(request,
						WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
						WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
					status = code;

					// After the redirect: the file must still come from GitHub.
					wchar_t finalUrl[2048]{};
					DWORD finalUrlBytes = sizeof(finalUrl);
					bool hostOk = false;
					if (WinHttpQueryOption(request, WINHTTP_OPTION_URL, finalUrl, &finalUrlBytes))
					{
						URL_COMPONENTS landed{};
						landed.dwStructSize = sizeof(landed);
						wchar_t finalHost[256]{};
						landed.lpszHostName = finalHost;
						landed.dwHostNameLength = static_cast<DWORD>(std::size(finalHost));
						hostOk = WinHttpCrackUrl(finalUrl, 0, 0, &landed) &&
							landed.nScheme == INTERNET_SCHEME_HTTPS && isReleaseHost(finalHost);
					}

					// What the server says the body is; absent means unknown.
					DWORD announced = 0;
					DWORD announcedSize = sizeof(announced);
					const bool knowsLength = WinHttpQueryHeaders(request,
						WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
						WINHTTP_HEADER_NAME_BY_INDEX, &announced, &announcedSize,
						WINHTTP_NO_HEADER_INDEX) != FALSE;

					if (code == 200 && hostOk)
					{
						const HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0,
							nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
						if (file != INVALID_HANDLE_VALUE)
						{
							// Success is earned: only a clean end of stream with
							// every announced byte written counts. A dropped
							// connection or a failed read leaves `ok` false.
							std::vector<char> chunk(64 * 1024);
							unsigned long long total = 0;
							bool finished = false;
							bool failed = false;
							while (!finished && !failed)
							{
								DWORD available = 0;
								if (!WinHttpQueryDataAvailable(request, &available))
								{
									failed = true;
								}
								else if (available == 0)
								{
									finished = true;
								}
								else
								{
									const DWORD want = available > chunk.size()
										? static_cast<DWORD>(chunk.size()) : available;
									DWORD read = 0;
									DWORD written = 0;
									if (!WinHttpReadData(request, chunk.data(), want, &read) ||
										read == 0 ||
										!WriteFile(file, chunk.data(), read, &written, nullptr) ||
										written != read)
									{
										failed = true;
									}
									total += read;
								}
							}
							CloseHandle(file);
							ok = finished && !failed && total > 0 &&
								(!knowsLength || total == announced);
							if (!ok)
							{
								DeleteFileW(target.c_str());
							}
						}
					}
				}
				WinHttpCloseHandle(request);
			}
			WinHttpCloseHandle(connection);
		}
		WinHttpCloseHandle(session);
		return ok;
	}

	// Moves `staged` over `live`, parking whatever is there as .old.
	bool swapInPlace(const std::wstring& live, const std::wstring& staged)
	{
		const std::wstring parked = live + L".old";
		DeleteFileW(parked.c_str());
		if (GetFileAttributesW(live.c_str()) != INVALID_FILE_ATTRIBUTES &&
			!MoveFileExW(live.c_str(), parked.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			return false;   // in use and not even renameable
		}
		if (!MoveFileExW(staged.c_str(), live.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			MoveFileExW(parked.c_str(), live.c_str(), MOVEFILE_REPLACE_EXISTING);  // put it back
			return false;
		}
		return true;
	}

	struct InstallResult
	{
		bool ok = false;
		bool exeUpdated = false;
		bool dllUpdated = false;
		bool dllHeldByGame = false;
		std::wstring problem;
		unsigned ms = 0;
	};

	DWORD WINAPI installThread(LPVOID)
	{
		const Stopwatch watch;
		auto* result = new InstallResult();

		unsigned status = 0;
		const std::string body = httpGet(kUpdateHost, kUpdatePath, status);
		if (status != 200)
		{
			result->problem = L"could not read the release";
			result->ms = watch.ms();
			PostMessageW(ui.window, WM_INSTALL_DONE, 0, reinterpret_cast<LPARAM>(result));
			return 0;
		}

		const std::string exeUrl = assetUrl(body, "T7PatchSettings.exe");
		const std::string dllUrl = assetUrl(body, "T7Patch.dll");
		if (exeUrl.empty() || dllUrl.empty())
		{
			result->problem = L"that release has no loose binaries to install";
			result->ms = watch.ms();
			PostMessageW(ui.window, WM_INSTALL_DONE, 0, reinterpret_cast<LPARAM>(result));
			return 0;
		}

		const std::wstring here = folderOf(ownExePath());
		const std::wstring stagedExe = here + L"\\T7PatchSettings.exe.new";
		const std::wstring stagedDll = here + L"\\T7Patch.dll.new";

		unsigned exeStatus = 0;
		unsigned dllStatus = 0;
		const bool gotExe = downloadTo(widen(exeUrl), stagedExe, exeStatus);
		const bool gotDll = downloadTo(widen(dllUrl), stagedDll, dllStatus);
		const auto discardStaged = [&]
		{
			DeleteFileW(stagedExe.c_str());
			DeleteFileW(stagedDll.c_str());
		};
		const auto finish = [&]
		{
			result->ms = watch.ms();
			PostMessageW(ui.window, WM_INSTALL_DONE, 0, reinterpret_cast<LPARAM>(result));
			return 0;
		};
		if (!gotExe || !gotDll)
		{
			discardStaged();
			result->problem = L"the download did not finish";
			return finish();
		}
		if (!isValidStagedBinary(stagedExe, false) || !isValidStagedBinary(stagedDll, true))
		{
			discardStaged();
			result->problem = L"the download is not a valid T7 Patch binary";
			return finish();
		}

		// All or nothing: the exe and the DLL ship as a pair, so neither is
		// swapped unless both can be. The DLL goes first because a failed exe
		// swap can still be undone by moving the parked DLL back.
		const std::wstring liveDll = here + L"\\T7Patch.dll";
		if (cfg::gameIsRunning())
		{
			// The game holds the DLL: leave it on the old code, and the exe with
			// it, rather than split the pair.
			result->dllHeldByGame = true;
			discardStaged();
			result->problem = L"close Black Ops III first - the patch is in use";
			return finish();
		}

		result->dllUpdated = swapInPlace(liveDll, stagedDll);
		if (!result->dllUpdated)
		{
			discardStaged();
			result->problem = L"could not replace the patch DLL";
			return finish();
		}
		result->exeUpdated = swapInPlace(ownExePath(), stagedExe);
		if (!result->exeUpdated)
		{
			// Put the old DLL back so the pair still matches.
			MoveFileExW((liveDll + L".old").c_str(), liveDll.c_str(), MOVEFILE_REPLACE_EXISTING);
			result->dllUpdated = false;
			discardStaged();
			result->problem = L"could not replace the settings window";
			return finish();
		}
		result->ok = true;
		result->ms = watch.ms();

		PostMessageW(ui.window, WM_INSTALL_DONE, 0, reinterpret_cast<LPARAM>(result));
		return 0;
	}

	void startUpdateInstall()
	{
		if (const HANDLE thread = CreateThread(nullptr, 0, installThread, nullptr, 0, nullptr))
		{
			CloseHandle(thread);
		}
	}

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

	// ---------------------------------------------------------------------
	// Calling cards
	//
	// The patch has no unlock_cards key: items, levels, pro, bits and music
	// are the only categories StatsUnlock knows. Calling cards live in
	// emblemstats/icons[1024] and emblemstats/backgrounds[800], each an
	// emblemicon_s with purchased/markedold/unlocked bits - so the switch
	// drives them through unlock_custom, which is the "anything the
	// categories do not cover" list and already reaches them: applyPath()
	// takes a wildcard on any component, capped well above 1024.
	//
	// These four entries belong to the switch. Everything else in
	// unlock_custom is the user's own (the stats editor appends there too),
	// so a write removes exactly these and puts them back only when on.
	// ---------------------------------------------------------------------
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
		for (const char c : spec)
		{
			if (c == ';' || c == ',')
			{
				if (!trimmed(entry).empty())
				{
					out.push_back(trimmed(entry));
				}
				entry.clear();
				continue;
			}
			entry += c;
		}
		if (!trimmed(entry).empty())
		{
			out.push_back(trimmed(entry));
		}
		return out;
	}

	bool isCardEntry(const std::string& entry)
	{
		for (const char* owned : kCardEntries)
		{
			if (entry == owned)
			{
				return true;
			}
		}
		return false;
	}

	// On only when every entry the switch owns is present.
	bool customHasCards(const std::string& spec)
	{
		const std::vector<std::string> entries = splitCustom(spec);
		for (const char* owned : kCardEntries)
		{
			bool found = false;
			for (const std::string& entry : entries)
			{
				if (entry == owned)
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				return false;
			}
		}
		return true;
	}

	std::string withCards(const std::string& spec, bool on)
	{
		std::string out;
		for (const std::string& entry : splitCustom(spec))
		{
			if (isCardEntry(entry))
			{
				continue;   // ours: re-added below when the switch is on
			}
			if (!out.empty())
			{
				out += "; ";
			}
			out += entry;
		}
		if (on)
		{
			for (const char* owned : kCardEntries)
			{
				if (!out.empty())
				{
					out += "; ";
				}
				out += owned;
			}
		}
		return out;
	}

	// ---------------------------------------------------------------------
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
	// ---------------------------------------------------------------------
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

	constexpr int kMaxStatValue = 2000000000;

	std::string historyPrefix(int index)
	{
		char prefix[64]{};
		snprintf(prefix, sizeof(prefix), "playerstatslist[%d]/statvalue=", index);
		return prefix;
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
			return value > kMaxStatValue
				? kMaxStatValue : static_cast<long>(value);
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
			{ StatRank, static_cast<long>(kMaxRank) },   // a long career at level 3 reads false
		};

		std::string out;
		for (const Written& written : values)
		{
			if (!out.empty())
			{
				out += "; ";
			}
			char entry[80]{};
			snprintf(entry, sizeof(entry), "playerstatslist[%d]/statvalue=%ld",
				written.index, written.value);
			out += entry;
		}
		return out;
	}

	bool isHistoryEntry(const std::string& entry)
	{
		for (const int index : kHistoryStats)
		{
			const std::string prefix = historyPrefix(index);
			if (entry.compare(0, prefix.size(), prefix) == 0)
			{
				return true;
			}
		}
		return false;
	}

	bool customHasHistory(const std::string& spec)
	{
		for (const std::string& entry : splitCustom(spec))
		{
			if (isHistoryEntry(entry))
			{
				return true;
			}
		}
		return false;
	}

	std::string withHistory(const std::string& spec, bool on)
	{
		// Already faked: keep the numbers, so repeated saves do not reroll a
		// career the user has already uploaded.
		if (on && customHasHistory(spec))
		{
			return spec;
		}

		std::string out;
		for (const std::string& entry : splitCustom(spec))
		{
			if (isHistoryEntry(entry))
			{
				continue;
			}
			if (!out.empty())
			{
				out += "; ";
			}
			out += entry;
		}
		if (on)
		{
			const std::string generated = generateHistory();
			if (!generated.empty())
			{
				if (!out.empty())
				{
					out += "; ";
				}
				out += generated;
			}
		}
		return out;
	}

	// What unlock_custom currently parks in kVialsPath, or -1 when there is no
	// entry, so the box opens showing what is already set rather than empty.
	long customVials(const std::string& spec)
	{
		const std::string head = std::string(kVialsPath) + "=";
		for (const std::string& entry : splitCustom(spec))
		{
			if (entry.size() > head.size() &&
				entry.compare(0, head.size(), head) == 0)
			{
				return strtol(entry.c_str() + head.size(), nullptr, 10);
			}
		}
		return -1;
	}

	void showVials()
	{
		if (!ui.vialsField)
		{
			return;
		}
		const long current = customVials(ui.config.get("unlock_custom"));
		wchar_t text[16]{};
		if (current >= 0)
		{
			_snwprintf(text, 15, L"%ld", current);
		}
		SetWindowTextW(ui.vialsField, text);
	}

	// Both owned blocks in one call, in a fixed order so the file is stable.
	std::string withExtras(const std::string& spec, bool cards, bool history)
	{
		return withHistory(withCards(spec, cards), history);
	}

	void adoptConfig()
	{
		ui.unlockAll = ui.config.flag("unlockall", false);
		ui.friendsOnly = ui.config.flag("isfriendsonly", true);
		ui.autoInstallMods = ui.config.flag("autoinstallmods", false);
		ui.autoInject = ui.config.flag("autoinject", false);
		ui.autoUpdate = ui.config.flag("autoupdate", false);
		ui.hotkey = ui.config.vkey("unlockallkey", 0x79);
		ui.writeItems = ui.config.flag("unlock_items", true);
		ui.writeLevels = ui.config.flag("unlock_levels", true);
		ui.writePro = ui.config.flag("unlock_pro", true);
		ui.writeBits = ui.config.flag("unlock_bits", true);
		ui.writeMusic = ui.config.flag("unlock_music", true);
		ui.writeCards = customHasCards(ui.config.get("unlock_custom"));
		ui.fakeHistory = customHasHistory(ui.config.get("unlock_custom"));
		ui.lastModified = ui.config.modified();
	}

	// The hero. Writes only its own keys, so it never commits a half-typed
	// field - that part of the old behaviour is unchanged.
	//
	// Switching it on now also asks the patch to write every category into
	// the profile (maxed weapons, camos, pro versions, unlock bits, music,
	// calling cards), so the unlocks survive without the patch. The other
	// half of Unlock All cannot: LiveInventory/LiveEntitlements and the map
	// licence check are answered live by hooks in src/Hooks.cpp, so DLC,
	// maps, extra class slots and gobblegum counts only hold while the patch
	// is running. Nothing is written when switching off - the profile write
	// has already happened by then and is not reversible.
	bool writeUnlockToggle()
	{
		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			return false;
		}
		fresh.setFlag("unlockall", ui.unlockAll);
		if (ui.unlockAll)
		{
			ui.writeItems = true;
			ui.writeLevels = true;
			ui.writePro = true;
			ui.writeBits = true;
			ui.writeMusic = true;
			ui.writeCards = true;
			fresh.setFlag("unlock_items", true);
			fresh.setFlag("unlock_levels", true);
			fresh.setFlag("unlock_pro", true);
			fresh.setFlag("unlock_bits", true);
			fresh.setFlag("unlock_music", true);
			ui.fakeHistory = true;
			fresh.set("unlock_custom",
				withExtras(fresh.get("unlock_custom"), true, true));
			fresh.setFlag("unlockprofile", true);
		}
		if (!fresh.save())
		{
			return false;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		return true;
	}

	bool writeEverything()
	{
		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			return false;
		}

		const std::string name = narrow(fieldText(ui.nameField));
		if (!name.empty())
		{
			fresh.set("playername", name);
		}
		fresh.set("networkpassword", narrow(fieldText(ui.passwordField)));
		fresh.setFlag("isfriendsonly", ui.friendsOnly);
		fresh.setFlag("autoinstallmods", ui.autoInstallMods);
		fresh.setFlag("autoinject", ui.autoInject);
		fresh.setFlag("autoupdate", ui.autoUpdate);
		fresh.setFlag("unlockall", ui.unlockAll);
		fresh.setVkey("unlockallkey", ui.hotkey);
		fresh.setFlag("unlock_items", ui.writeItems);
		fresh.setFlag("unlock_levels", ui.writeLevels);
		fresh.setFlag("unlock_pro", ui.writePro);
		fresh.setFlag("unlock_bits", ui.writeBits);
		fresh.setFlag("unlock_music", ui.writeMusic);
		fresh.set("unlock_custom",
			withExtras(fresh.get("unlock_custom"), ui.writeCards, ui.fakeHistory));
		if (!fresh.save())
		{
			return false;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		return true;
	}

	bool hasUnsavedChanges()
	{
		if (narrow(fieldText(ui.nameField)) != ui.config.get("playername", "Unknown Soldier"))
		{
			return true;
		}
		if (narrow(fieldText(ui.passwordField)) != ui.config.get("networkpassword"))
		{
			return true;
		}
		if (ui.friendsOnly != ui.config.flag("isfriendsonly", true) ||
			ui.autoInstallMods != ui.config.flag("autoinstallmods", false) ||
			ui.autoInject != ui.config.flag("autoinject", false) ||
			ui.autoUpdate != ui.config.flag("autoupdate", false) ||
			ui.writeItems != ui.config.flag("unlock_items", true) ||
			ui.writeLevels != ui.config.flag("unlock_levels", true) ||
			ui.writePro != ui.config.flag("unlock_pro", true) ||
			ui.writeBits != ui.config.flag("unlock_bits", true) ||
			ui.writeMusic != ui.config.flag("unlock_music", true) ||
			ui.writeCards != customHasCards(ui.config.get("unlock_custom")) ||
			ui.fakeHistory != customHasHistory(ui.config.get("unlock_custom")))
		{
			return true;
		}
		return ui.hotkey != ui.config.vkey("unlockallkey", 0x79);
	}

	void reloadFromDisk()
	{
		const Stopwatch watch;
		const bool textDirty =
			narrow(fieldText(ui.nameField)) != ui.config.get("playername", "Unknown Soldier") ||
			narrow(fieldText(ui.passwordField)) != ui.config.get("networkpassword");

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			return;
		}
		ui.config = fresh;
		adoptConfig();
		if (!textDirty)
		{
			SetWindowTextW(ui.nameField,
				widen(ui.config.get("playername", "Unknown Soldier")).c_str());
			SetWindowTextW(ui.passwordField, widen(ui.config.get("networkpassword")).c_str());
		}
		noteOk(L"Reloaded — the settings file changed on disk.", watch);
	}

	// ---------------------------------------------------------------------
	// Injection
	// ---------------------------------------------------------------------
	DWORD WINAPI injectThread(LPVOID)
	{
		std::wstring message;
		const bool ok = inject::run(ui.patchDll, message);
		PostMessageW(ui.window, WM_INJECT_DONE, ok ? 1 : 0,
			reinterpret_cast<LPARAM>(new std::wstring(std::move(message))));
		return 0;
	}

	void startInjection()
	{
		if (ui.injecting)
		{
			return;
		}
		ui.injecting = true;
		ui.injectWatch = Stopwatch{};
		ui.injectWhenGameAppears = false;
		refreshInjectLabel();
		setStatus(L"Starting the patch inside the game…");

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
			setStatus(L"The patch is already running in the game.");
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

	// The patch reports one long line into its log, and the part that says
	// whether the write landed sits at the very end - exactly the part the
	// box was cutting off. Reduce it to a verdict and the counts, and let
	// the dot carry pass or fail.
	void notePatchLine(const std::wstring& raw)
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

		// Which tree it resolved to, from "(zm tree)".
		std::wstring where;
		if (const std::size_t at = text.find(L" tree)"); at != std::wstring::npos)
		{
			const std::size_t open = text.rfind(L'(', at);
			if (open != std::wstring::npos)
			{
				where = text.substr(open + 1, at - open - 1) + L": ";
			}
		}

		if (text.find(L"waiting for") != std::wstring::npos)
		{
			append(L"Patch: " + text, Result::Info, false, 0);
			return;
		}
		if (text.find(L"nothing new to write") != std::wstring::npos)
		{
			append(L"Patch: nothing new — these settings were already written",
				Result::Info, false, 0);
			return;
		}

		wchar_t line[220]{};
		const int refused = numberBefore(text, L" custom entries wrote nothing");
		if (refused > 0)
		{
			_snwprintf(line, 219, L"Patch: %ls%d custom entries REFUSED — the tree "
				L"rejected the path", where.c_str(), refused);
			append(line, Result::Failed, false, 0);
			if (const std::size_t at = text.find(L"first: "); at != std::wstring::npos)
			{
				append(L"    " + text.substr(at), Result::Info, false, 0);
			}
			return;
		}

		_snwprintf(line, 219, L"Patch: %ls%d custom, %d items, %d lvl, %d pro, %d bits",
			where.c_str(),
			numberBefore(text, L" custom writes"),
			numberBefore(text, L" purchased"),
			numberBefore(text, L" at level"),
			numberBefore(text, L" pro flags"),
			numberBefore(text, L" unlock bytes"));
		append(line, Result::Ok, false, 0);
	}

	// ---------------------------------------------------------------------
	// Level and prestige
	//
	// Both are ordinary playerstatslist entries, but nobody would find them:
	// prestige is stored as `plevel`, not under any name containing the word.
	// Indices differ per tree, so they follow the Zombies/Multiplayer/Campaign
	// switch. hasprestiged does not exist in the zombies tree (-1 = skip).
	// ---------------------------------------------------------------------
	struct RankStats
	{
		int rank;
		int prestige;
		int rankXp;
		int hasPrestiged;
	};

	RankStats rankStatsFor(StatsTree tree)
	{
		switch (tree)
		{
		case StatsTree::Multiplayer:	return RankStats{ 641, 637, 642, 129 };
		case StatsTree::Campaign:	return RankStats{ 303, 300, 304,  89 };
		case StatsTree::Zombies:
		default:			return RankStats{  23,  18,   2,  -1 };
		}
	}

	// Every Apply on every tab reads its number through here.
	//
	// ES_NUMBER keeps the boxes to digits, which left empty, over-long and
	// out-of-range to catch, and nothing was catching them: the rank boxes
	// took any 4 digits, the value boxes rejected only negatives, and wcstol
	// turned a 10-digit entry into LONG_MAX and wrote that. A rejected entry
	// says the range rather than clamping silently, so what lands in the
	// profile is always the number that was typed.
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

	// Sets one path in unlock_custom, replacing any entry already there for
	// the same path instead of stacking another copy.
	std::string withPath(const std::string& spec, const std::string& path,
		unsigned long long value)
	{
		const std::string head = path + "=";

		std::string out;
		for (const std::string& entry : splitCustom(spec))
		{
			if (entry.compare(0, head.size(), head) == 0)
			{
				continue;   // replaced below
			}
			if (!out.empty())
			{
				out += "; ";
			}
			out += entry;
		}
		char entry[128]{};
		snprintf(entry, sizeof(entry), "%s=%llu", path.c_str(), value);
		if (!out.empty())
		{
			out += "; ";
		}
		return out + entry;
	}

	std::string withStat(const std::string& spec, int index, unsigned long long value)
	{
		char path[64]{};
		snprintf(path, sizeof(path), "playerstatslist[%d]/statvalue", index);
		return withPath(spec, path, value);
	}

	// Last-write time of a file, 0 when it is not there. Used to skip
	// re-reading the patch's log on every tick when nothing has changed.
	std::uint64_t fileStamp(const std::wstring& path)
	{
		WIN32_FILE_ATTRIBUTE_DATA info{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
		{
			return 0;
		}
		return (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
			info.ftLastWriteTime.dwLowDateTime;
	}

	// Arms the watchdog: if the patch logs nothing before this expires, the
	// box says so rather than leaving a success line standing.
	void expectPatchWrite()
	{
		ui.writeWatchArmed = true;
		ui.writeWatch = Stopwatch{};
		ui.writeWatchLog = ui.unlockLog;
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
			{ ui.writeBits,   L"Everything else marked as unlocked" },
			{ ui.writeMusic,  L"Music tracks" },
			{ ui.writeCards,  L"Calling cards — 1024 icons and 800 backgrounds" },
			{ ui.fakeHistory, L"Random career stats — 23 counters" },
		};

		int chosen = 0;
		for (const Group& group : groups)
		{
			if (group.on)
			{
				append(std::wstring(L"    ") + group.text, Result::Info, false, 0);
				++chosen;
			}
		}
		return chosen;
	}

	void onUnlockClicked()
	{
		const Stopwatch watch;
		ui.unlockAll = !ui.unlockAll;
		if (!writeUnlockToggle())
		{
			ui.unlockAll = !ui.unlockAll;
			noteFail(L"Unlock All failed — could not write " + ui.config.path(), watch);
			return;
		}
		if (!ui.unlockAll)
		{
			noteOk(L"Unlock All off. What was already written to your profile stays.",
				watch);
			return;
		}

		expectPatchWrite();
		const int chosen = noteSelection();
		append(L"    DLC, maps, class slots and gobblegums — while the patch runs",
			Result::Info, false, 0);
		wchar_t summary[200]{};
		_snwprintf(summary, 199, L"Unlock All on — %d group%ls into your profile, "
			L"plus live ownership.", chosen, chosen == 1 ? L"" : L"s");
		noteOk(summary, watch);
	}

	void onSaveClicked()
	{
		const Stopwatch watch;
		if (!writeEverything())
		{
			noteFail(L"Save failed — could not write " + ui.config.path(), watch);
			return;
		}
		noteOk(L"Saved. " + describeTarget(), watch);
	}

	// Asks the patch to write the selected unlocks into the running game.
	void onWriteProfileClicked()
	{
		const Stopwatch watch;
		if (ui.patch.state != inject::State::PatchLoaded)
		{
			noteFail(L"Save to my profile — the patch is not running in the game.");
			return;
		}
		if (!ui.writeItems && !ui.writeLevels && !ui.writePro && !ui.writeBits &&
			!ui.writeMusic && !ui.writeCards && !ui.fakeHistory)
		{
			noteFail(L"Save to my profile — nothing is selected. Turn on a group first.");
			return;
		}

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			noteFail(L"Could not read " + ui.config.path(), watch);
			return;
		}
		fresh.setFlag("unlock_items", ui.writeItems);
		fresh.setFlag("unlock_levels", ui.writeLevels);
		fresh.setFlag("unlock_pro", ui.writePro);
		fresh.setFlag("unlock_bits", ui.writeBits);
		fresh.setFlag("unlock_music", ui.writeMusic);
		fresh.set("unlock_custom",
			withExtras(fresh.get("unlock_custom"), ui.writeCards, ui.fakeHistory));
		fresh.setFlag("unlockprofile", true);
		if (!fresh.save())
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		expectPatchWrite();
		const int chosen = noteSelection();
		wchar_t summary[200]{};
		_snwprintf(summary, 199, L"Writing %d group%ls into your profile — lands at "
			L"the next menu refresh.", chosen, chosen == 1 ? L"" : L"s");
		noteOk(summary, watch);
	}

	// Appends `playerstatslist[<index>]/statvalue=<value>` to unlock_custom
	// and asks the patch to apply it. Same engine the unlock write uses, so
	// the value goes into the live tree and is uploaded with it.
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
		if (ui.patch.state != inject::State::PatchLoaded)
		{
			noteFail(L"Apply — the patch is not running in the game.");
			return;
		}

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			noteFail(L"Could not read " + ui.config.path(), watch);
			return;
		}

		// Replace any earlier value for this stat rather than stacking.
		fresh.set("unlock_custom",
			withStat(fresh.get("unlock_custom"), ui.statSelected, value));
		// Target the tree whose names are on screen, so the index means
		// what the list said it meant. The patch only writes a named mode
		// into a tree that identifies as that mode.
		fresh.set("statsmode", statsTreeKey());

		// Only the custom list should run: the category switches stay as they
		// are, but a stat edit must not drag 256 item writes along with it.
		fresh.setFlag("unlockprofile", true);
		if (!fresh.save())
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();

		wchar_t message[200]{};
		_snwprintf(message, 199, L"Set %ls to %llu — it lands the next time the "
			L"menu refreshes.", statLabel(ui.statSelected).c_str(), value);
		expectPatchWrite();
		noteOk(message, watch);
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
		if (ui.patch.state != inject::State::PatchLoaded)
		{
			noteFail(L"Set level — the patch is not running in the game.");
			return;
		}

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			noteFail(L"Could not read " + ui.config.path(), watch);
			return;
		}

		// Read and bound both boxes before writing either, so a bad prestige
		// cannot leave a level half-applied.
		unsigned long long level = 0;
		unsigned long long prestige = 0;
		if (!levelText.empty() &&
			!readValue(ui.levelField, L"Level", boundsNamed("rank", kMaxRank), level))
		{
			return;
		}
		if (!prestigeText.empty() &&
			!readValue(ui.prestigeField, L"Prestige",
				boundsNamed("plevel", kMaxPrestige), prestige))
		{
			return;
		}

		const RankStats where = rankStatsFor(ui.statsTree);
		std::string custom = fresh.get("unlock_custom");
		std::wstring said;

		if (!levelText.empty())
		{
			custom = withStat(custom, where.rank, level);
			custom = withStat(custom, where.rankXp, 0);   // start of that level
			said = L"level " + std::to_wstring(level);
		}
		if (!prestigeText.empty())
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

		fresh.set("unlock_custom", custom);
		fresh.set("statsmode", statsTreeKey());
		fresh.setFlag("unlockprofile", true);
		if (!fresh.save())
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		expectPatchWrite();
		noteOk(L"Setting " + said + L" in the " + statsTreeLabel(ui.statsTree) +
			L" tree — lands at the next menu refresh.", watch);
	}

	// Maps tab: one per-map zombies stat.
	void onMapApplyClicked()
	{
		const Stopwatch watch;
		if (ui.patch.state != inject::State::PatchLoaded)
		{
			noteFail(L"Apply — the patch is not running in the game.");
			return;
		}
		unsigned long long value = 0;
		if (!readValue(ui.valueField, kZmMapStats[ui.mapStatSelected], Bounds{}, value))
		{
			return;
		}

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			noteFail(L"Could not read " + ui.config.path(), watch);
			return;
		}
		char path[96]{};
		snprintf(path, sizeof(path), "playerstatsbymap[%d]/stats[%d]/statvalue",
			ui.mapSelected, ui.mapStatSelected);
		fresh.set("unlock_custom", withPath(fresh.get("unlock_custom"), path, value));
		fresh.set("statsmode", "zm");   // per-map stats are zombies only
		fresh.setFlag("unlockprofile", true);
		if (!fresh.save())
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		expectPatchWrite();

		wchar_t message[220]{};
		_snwprintf(message, 219, L"Set %ls %ls to %llu — lands at the next menu refresh.",
			kZmMaps[ui.mapSelected].name, kZmMapStats[ui.mapStatSelected], value);
		noteOk(message, watch);
	}

	// Unlocks tab: liquid divinium. Writes kVialsPath into unlock_custom, the
	// same way the per-map stats go in, and switches the stats target to the
	// zombies tree because that is the only tree the member exists in. See
	// kVialsPath for why this is the only reachable thing and why the server
	// may undo it.
	void onVialsApplyClicked()
	{
		const Stopwatch watch;
		if (ui.patch.state != inject::State::PatchLoaded)
		{
			noteFail(L"Liquid divinium — the patch is not running in the game.");
			return;
		}
		unsigned long long value = 0;
		if (!readValue(ui.vialsField, L"Liquid divinium",
			Bounds{ 0, kVialsMax }, value))
		{
			return;
		}

		cfg::Config fresh;
		if (!fresh.load(ui.config.path()))
		{
			noteFail(L"Could not read " + ui.config.path(), watch);
			return;
		}
		fresh.set("unlock_custom",
			withPath(fresh.get("unlock_custom"), kVialsPath, value));
		fresh.set("statsmode", "zm");   // vialsowed only exists in the zm tree
		fresh.setFlag("unlockprofile", true);
		if (!fresh.save())
		{
			noteFail(L"Could not write " + ui.config.path(), watch);
			return;
		}
		ui.config = fresh;
		ui.lastModified = ui.config.modified();
		expectPatchWrite();

		wchar_t message[240]{};
		_snwprintf(message, 239,
			L"vialsowed set to %llu — lands at the next menu refresh. The stats target "
			L"is now the zombies tree. The server owns the real balance and may "
			L"clear it, so check the factory in game.", value);
		noteOk(message, watch);
	}

	void onHotkeyClicked(const RECT& bounds)
	{
		HMENU menu = CreatePopupMenu();
		if (!menu)
		{
			return;
		}
		for (std::size_t i = 0; i < std::size(kHotkeys); ++i)
		{
			const UINT flags = MF_STRING |
				(kHotkeys[i].virtualKey == ui.hotkey ? MF_CHECKED : MF_UNCHECKED);
			AppendMenuW(menu, flags, i + 1, kHotkeys[i].name);
		}

		POINT at{ bounds.left, bounds.bottom + scale(2) };
		ClientToScreen(ui.window, &at);
		const int choice = static_cast<int>(TrackPopupMenu(menu,
			TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
			at.x, at.y, 0, ui.window, nullptr));
		DestroyMenu(menu);

		if (choice > 0 && choice <= static_cast<int>(std::size(kHotkeys)))
		{
			ui.hotkey = kHotkeys[choice - 1].virtualKey;
			setStatus(ui.hotkey == 0
				? L"Unlock All key cleared — press Save to apply."
				: L"Unlock All key set to " + hotkeyName(ui.hotkey) +
					L" — press Save to apply.");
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
			ui.tab = widget.id == IdTabSetup ? Tab::Setup
				: (widget.id == IdTabUnlocks ? Tab::Unlocks
				: (widget.id == IdTabStats ? Tab::Stats : Tab::Maps));
			ui.hovered = IdNone;
			layout();
			if (ui.tab == Tab::Stats)
			{
				refilterStats();
			}
			break;
		case IdTree:
		{
			// Two halves: clicking one picks that list of names.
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
				setStatus(L"Showing " + statsTreeLabel(ui.statsTree) +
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
		case IdVialsApply:
			onVialsApplyClicked();
			break;
		case IdInject:
			onInjectClicked();
			break;
		case IdFriends:
		case IdMods:
		case IdAuto:
		case IdAutoUpdate:
		case IdWriteItems:
		case IdWriteLevels:
		case IdWritePro:
		case IdWriteBits:
		case IdWriteMusic:
		case IdWriteCards:
		case IdWriteHistory:
			if (bool* value = switchValue(widget.id))
			{
				*value = !*value;
			}
			setStatus(L"Changed — press Save to apply it.");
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
		case IdHotkey:
			onHotkeyClicked(widget.bounds);
			break;
		case IdSave:
			onSaveClicked();
			break;
		case IdClose:
			DestroyWindow(ui.window);
			break;
		default:
			if (widget.id >= kMapRowBase && widget.id < kMapRowBase + 14)
			{
				ui.mapSelected = widget.id - kMapRowBase;
				setStatus(std::wstring(L"Map: ") + kZmMaps[ui.mapSelected].name);
				break;
			}
			if (widget.id >= kMapStatRowBase && widget.id < kMapStatRowBase + 6)
			{
				ui.mapStatSelected = widget.id - kMapStatRowBase;
				setStatus(std::wstring(L"Stat: ") + kZmMapStats[ui.mapStatSelected]);
				break;
			}
			// Stat rows carry consecutive ids from kStatRowBase.
			if (widget.id >= kStatRowBase && widget.id < kStatRowBase + kStatRows)
			{
				const int row = widget.id - kStatRowBase;
				const int match = ui.statScroll + row;
				if (match >= 0 && match < static_cast<int>(ui.statMatches.size()))
				{
					ui.statSelected = ui.statMatches[match];
					setStatus(L"Stat picked — type a number and press Apply.");
				}
			}
			break;
		}
		ui.unsavedCache = hasUnsavedChanges();
		InvalidateRect(ui.window, nullptr, FALSE);
	}

	// ---------------------------------------------------------------------
	// Painting
	// ---------------------------------------------------------------------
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
		fillRect(graphics, ui.box.headerRule, theme::line.color());
		fillRect(graphics, ui.box.footerRule, theme::line.color());

		// Active tab underline, as wide as its label.
		const RECT& activeTab = ui.tab == Tab::Setup ? ui.box.tabSetup
			: (ui.tab == Tab::Unlocks ? ui.box.tabUnlocks
			: (ui.tab == Tab::Stats ? ui.box.tabStats : ui.box.tabMaps));
		const RECT underline{ activeTab.left, activeTab.bottom - scale(2),
			activeTab.right - scale(12), activeTab.bottom };
		fillRect(graphics, underline, theme::accent.color());

		const bool unsaved = ui.unsavedCache;

		if (ui.tab == Tab::Setup)
		{
			fillRect(graphics, ui.box.setupRule1, theme::line.color());
			fillRect(graphics, ui.box.setupRule2, theme::line.color());
			fillDot(graphics, ui.box.stateDot, patchColour().color());

			for (const RECT& box : { ui.box.nameField, ui.box.passwordField })
			{
				const Gdiplus::RectF bounds = theme::toRectF(box);
				theme::fillRounded(graphics, bounds, static_cast<float>(scale(8)),
					theme::field.color());
				theme::strokeRounded(graphics, bounds, static_cast<float>(scale(8)),
					theme::line.color());
			}
		}
		else if (ui.tab == Tab::Unlocks)
		{
			fillRect(graphics, ui.box.unlockRule, theme::line.color());
			fillRect(graphics, ui.box.vialsRule, theme::line.color());
			const Gdiplus::RectF vials = theme::toRectF(ui.box.vialsField);
			theme::fillRounded(graphics, vials, static_cast<float>(scale(8)),
				theme::field.color());
			theme::strokeRounded(graphics, vials, static_cast<float>(scale(8)),
				theme::line.color());
		}
		else if (ui.tab == Tab::Stats)
		{
			fillRect(graphics, ui.box.listRule, theme::line.color());
			fillRect(graphics, ui.box.valueRule, theme::line.color());
			fillRect(graphics, ui.box.rankRule, theme::line.color());
			for (const RECT& box : { ui.box.searchField, ui.box.valueField,
				ui.box.levelField, ui.box.prestigeField })
			{
				const Gdiplus::RectF bounds = theme::toRectF(box);
				theme::fillRounded(graphics, bounds, static_cast<float>(scale(8)),
					theme::field.color());
				theme::strokeRounded(graphics, bounds, static_cast<float>(scale(8)),
					theme::line.color());
			}
		}
		else if (ui.tab == Tab::Maps)
		{
			fillRect(graphics, ui.box.mapValueRule, theme::line.color());
			const Gdiplus::RectF bounds = theme::toRectF(ui.box.mapValueField);
			theme::fillRounded(graphics, bounds, static_cast<float>(scale(8)),
				theme::field.color());
			theme::strokeRounded(graphics, bounds, static_cast<float>(scale(8)),
				theme::line.color());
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
				if (ui.unlockAll)
				{
					theme::fillRounded(graphics, bounds, radius,
						(hot ? theme::accentHover : theme::accent).color(down ? 225 : 255));
				}
				else
				{
					theme::fillRounded(graphics, bounds, radius,
						theme::field.color(down ? 255 : 235));
					theme::strokeRounded(graphics, bounds, radius,
						(hot ? theme::accent : theme::line).color(), 1.5f);
				}

				const RECT pill{
					widget.bounds.right - scale(96), widget.bounds.top + scale(18),
					widget.bounds.right - scale(24), widget.bounds.bottom - scale(18) };
				const Gdiplus::RectF pillBounds = theme::toRectF(pill);
				theme::fillRounded(graphics, pillBounds, pillBounds.Height / 2.0f,
					ui.unlockAll ? theme::accentDark.color(58) : theme::idle.color(110));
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

				if (widget.id == IdHotkey)
				{
					// A small caret, so the chip reads as a menu.
					const float x = static_cast<float>(widget.bounds.right - scale(15));
					const float y = static_cast<float>(
						(widget.bounds.top + widget.bounds.bottom) / 2 - scale(1));
					const float arm = static_cast<float>(scale(4));
					Gdiplus::PointF caret[3] = {
						Gdiplus::PointF(x - arm, y),
						Gdiplus::PointF(x + arm, y),
						Gdiplus::PointF(x, y + arm),
					};
					Gdiplus::SolidBrush brush((hot ? theme::text : theme::textMuted).color());
					graphics.FillPolygon(&brush, caret, 3);
				}
				break;
			}
			case WidgetKind::Button:
			{
				// Maps tab rows: a selection band rather than a button.
				if (widget.id >= kMapRowBase && widget.id < kMapRowBase + 14)
				{
					const bool chosen = widget.id - kMapRowBase == ui.mapSelected;
					if (chosen || hot)
					{
						theme::fillRounded(graphics, bounds, static_cast<float>(scale(6)),
							chosen ? theme::accent.color(38) : theme::surface.color());
					}
					break;
				}
				if (widget.id >= kMapStatRowBase && widget.id < kMapStatRowBase + 6)
				{
					const bool chosen = widget.id - kMapStatRowBase == ui.mapStatSelected;
					if (chosen || hot)
					{
						theme::fillRounded(graphics, bounds, static_cast<float>(scale(6)),
							chosen ? theme::accent.color(38) : theme::surface.color());
					}
					break;
				}

				// Stat rows: a selection band rather than a button.
				if (widget.id >= kStatRowBase && widget.id < kStatRowBase + kStatRows)
				{
					const int match = ui.statScroll + (widget.id - kStatRowBase);
					if (match >= static_cast<int>(ui.statMatches.size()))
					{
						break;
					}
					const bool chosen = ui.statMatches[match] == ui.statSelected;
					if (chosen || hot)
					{
						theme::fillRounded(graphics, bounds, static_cast<float>(scale(6)),
							chosen ? theme::accent.color(38) : theme::surface.color());
					}
					break;
				}

				const float radius = static_cast<float>(scale(7));
				const bool patchLive = widget.id == IdInject &&
					ui.patch.state == inject::State::PatchLoaded;
				// Save only lights up when there is something to save.
				const bool filled = widget.primary && !ui.injecting &&
					!(widget.id == IdSave && !unsaved);
				if (patchLive)
				{
					theme::fillRounded(graphics, bounds, radius, theme::surface.color());
					theme::strokeRounded(graphics, bounds, radius, theme::live.color(150));
				}
				else if (filled)
				{
					theme::fillRounded(graphics, bounds, radius,
						(hot ? theme::accentHover : theme::accent).color(down ? 220 : 255));
				}
				else
				{
					theme::fillRounded(graphics, bounds, radius,
						theme::surface.color(down ? 255 : 210));
					theme::strokeRounded(graphics, bounds, radius,
						(hot ? theme::textMuted : theme::line).color());
				}
				break;
			}
			case WidgetKind::TabStop:
			default:
				break;
			}
		}

		// The activity box: a sunken panel, so it reads as output rather
		// than another control.
		{
			const Gdiplus::RectF bounds = theme::toRectF(ui.box.activityBox);
			theme::fillRounded(graphics, bounds, static_cast<float>(scale(8)),
				theme::field.color());
			theme::strokeRounded(graphics, bounds, static_cast<float>(scale(8)),
				theme::line.color());

			// One dot per visible line, coloured by how that action ended.
			const int total = static_cast<int>(ui.activity.size());
			const int first = activityFirstVisible();
			for (int row = 0; row < kActivityLines; ++row)
			{
				const int index = first + row;
				if (index < 0 || index >= total)
				{
					continue;
				}
				const Activity& entry = ui.activity[static_cast<std::size_t>(index)];
				const RECT& line = ui.box.activityLines[row];
				const int middle = (line.top + line.bottom) / 2;
				const RECT dot{ line.left + scale(12), middle - scale(3),
					line.left + scale(18), middle + scale(3) };
				fillDot(graphics, dot, activityColour(entry).color());
			}
		}

	}

	void paintText(HDC dc)
	{
		const bool unsaved = ui.unsavedCache;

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
			const bool active =
				(widget.id == IdTabSetup && ui.tab == Tab::Setup) ||
				(widget.id == IdTabUnlocks && ui.tab == Tab::Unlocks) ||
				(widget.id == IdTabStats && ui.tab == Tab::Stats) ||
				(widget.id == IdTabMaps && ui.tab == Tab::Maps);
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

			const wchar_t* optionLabels[4] = {
				L"Only friends can join my lobby",
				L"Install Workshop mods automatically",
				L"Turn the patch on by itself",
				L"Install updates automatically",
			};
			const wchar_t* optionHints[4] = {
				L"Nobody else can find your game in the list.",
				L"Mods a lobby needs are fetched before you join.",
				L"No need to come back here each time you play.",
				L"Fetches a new version on startup and applies it.",
			};
			for (int i = 0; i < 4; ++i)
			{
				drawText(dc, optionLabels[i], ui.fontBody, theme::text,
					ui.box.optionLabels[i]);
				drawText(dc, optionHints[i], ui.fontSub, theme::textFaint,
					ui.box.optionHints[i]);
			}
		}
		else if (ui.tab == Tab::Unlocks)
		{
			for (const Widget& widget : ui.widgets)
			{
				if (widget.kind != WidgetKind::Hero)
				{
					continue;
				}
				const theme::Rgb ink = ui.unlockAll ? theme::accentDark : theme::text;

				RECT title = widget.bounds;
				title.left += scale(20);
				title.right -= scale(104);
				title.top += scale(11);
				title.bottom = title.top + scale(22);
				drawText(dc, L"Unlock All", ui.fontHero, ink, title,
					DT_LEFT | DT_VCENTER | DT_SINGLELINE, 1);

				RECT subtitle = widget.bounds;
				subtitle.left += scale(20);
				subtitle.right -= scale(104);
				subtitle.top += scale(34);
				subtitle.bottom = subtitle.top + scale(17);
				drawText(dc,
					L"Maxes every weapon, camo and item, and writes it into your profile",
					ui.fontSub, ui.unlockAll ? theme::accentDark : theme::textMuted, subtitle);

				const RECT pill{
					widget.bounds.right - scale(96), widget.bounds.top + scale(18),
					widget.bounds.right - scale(24), widget.bounds.bottom - scale(18) };
				drawText(dc, ui.unlockAll ? L"ON" : L"OFF", ui.fontMicro,
					ui.unlockAll ? theme::accentDark : theme::textMuted, pill,
					DT_CENTER | DT_VCENTER | DT_SINGLELINE, 1);
			}

			// The setting itself sticks: it lives in t7patch.conf and the patch
			// re-applies it every launch. What it does not do is change the
			// profile - it only tells the running game you own everything.
			std::wstring heroHint =
				L"DLC and map access only works while the patch is running.";
			if (ui.hotkey != 0)
			{
				heroHint += L" " + hotkeyName(ui.hotkey) + L" toggles it in game.";
			}
			drawText(dc, heroHint, ui.fontSub, theme::textFaint, ui.box.heroHint);

			drawText(dc, L"Or write just part of it", ui.fontLabel, theme::text,
				ui.box.writeLabel);
			drawText(dc, L"Unlock All does everything below. Pick only what you want "
				L"instead, then save.", ui.fontSub, theme::textMuted, ui.box.writeHint);

			const wchar_t* rowLabels[7] = {
				L"Weapons, gear and camos",
				L"Weapon levels and XP",
				L"Pro versions of weapons and perks",
				L"Everything else marked as unlocked",
				L"Music tracks",
				L"Calling cards and backgrounds",
				L"Random career stats (kills, wins, time played)",
			};
			for (int i = 0; i < 7; ++i)
			{
				drawText(dc, rowLabels[i], ui.fontBody, theme::text, ui.box.writeRows[i]);
			}

			drawText(dc, L"Liquid divinium", ui.fontLabel, theme::text,
				ui.box.vialsLabel);
			drawText(dc, L"vialsowed, 0-255", ui.fontSub, theme::textFaint,
				ui.box.vialsHint);
		}
		else if (ui.tab == Tab::Stats)
		{
			drawText(dc, L"Change any of your stats. Type to search, or a number to reach one by index.",
				ui.fontSub, theme::textFaint, ui.box.statsIntro);
			drawText(dc, L"Find a stat", ui.fontLabel, theme::text, ui.box.searchLabel);

			wchar_t count[96]{};
			if (ui.statMatches.size() == ui.commonStats.size() &&
				fieldText(ui.searchField).empty())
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

			for (int i = 0; i < 14; ++i)
			{
				RECT row = ui.box.mapRows[i];
				row.left += scale(12);
				drawText(dc, kZmMaps[i].name, ui.fontBody,
					i == ui.mapSelected ? theme::accent : theme::text, row);
			}
			for (int i = 0; i < 6; ++i)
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
				RECT label = widget.bounds;
				label.left += scale(12);
				label.right -= scale(22);
				drawText(dc, hotkeyName(ui.hotkey), ui.fontBody, theme::text, label);
				break;
			}
			case WidgetKind::Button:
			{
				const bool patchLive = widget.id == IdInject &&
					ui.patch.state == inject::State::PatchLoaded;
				const bool filled = widget.primary && !ui.injecting &&
					!(widget.id == IdSave && !unsaved);
				theme::Rgb colour = theme::text;
				if (patchLive)
				{
					colour = theme::live;
				}
				else if (filled)
				{
					colour = theme::accentDark;
				}
				else if (widget.id == IdSave)
				{
					colour = theme::textMuted;
				}
				drawText(dc, widget.label, ui.fontBody, colour, widget.bounds,
					DT_CENTER | DT_VCENTER | DT_SINGLELINE);
				break;
			}
			default:
				break;
			}
		}

		drawText(dc, L"Unlock All key", ui.fontSub, theme::textMuted, ui.box.hotkeyLabel);
		if (unsaved)
		{
			drawText(dc, L"Unsaved changes", ui.fontSub, theme::accent, ui.box.unsaved,
				DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}

		// ---- activity box ----
		drawText(dc, L"Activity", ui.fontLabel, theme::textMuted, ui.box.activityLabel);
		{
			const int total = static_cast<int>(ui.activity.size());
			if (total > kActivityLines)
			{
				wchar_t range[64]{};
				const int first = activityFirstVisible();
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

			const int first = activityFirstVisible();
			for (int row = 0; row < kActivityLines; ++row)
			{
				const int index = first + row;
				if (index < 0 || index >= total)
				{
					continue;
				}
				const Activity& entry = ui.activity[static_cast<std::size_t>(index)];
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

		const HDC memory = CreateCompatibleDC(dc);
		const HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
		const HGDIOBJ previous = SelectObject(memory, bitmap);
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
		DeleteObject(bitmap);
		DeleteDC(memory);
		EndPaint(window, &ps);
	}

	// ---------------------------------------------------------------------
	// Window
	// ---------------------------------------------------------------------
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
		for (const Widget& widget : ui.widgets)
		{
			if (widget.id != id)
			{
				continue;
			}
			RECT bounds = widget.bounds;
			InflateRect(&bounds, scale(6), scale(6));   // room for the hover ring
			InvalidateRect(ui.window, &bounds, FALSE);
			return;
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
			const bool overBox = inside(ui.box.activityBox, at);
			const int step = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? 1 : -1;

			if (overBox)
			{
				const int total = static_cast<int>(ui.activity.size());
				const int most = total > kActivityLines ? total - kActivityLines : 0;
				ui.activityScroll += step * 2;
				if (ui.activityScroll > most)
				{
					ui.activityScroll = most;
				}
				if (ui.activityScroll < 0)
				{
					ui.activityScroll = 0;
				}
				InvalidateRect(window, nullptr, FALSE);
				return 0;
			}

			if (ui.tab == Tab::Stats)
			{
				const int delta = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -3 : 3;
				const int last = static_cast<int>(ui.statMatches.size()) - kStatRows;
				ui.statScroll += delta;
				if (ui.statScroll > last)
				{
					ui.statScroll = last;
				}
				if (ui.statScroll < 0)
				{
					ui.statScroll = 0;
				}
				InvalidateRect(window, nullptr, FALSE);
			}
			return 0;
		}
		case WM_COMMAND:
			if (HIWORD(wParam) == EN_CHANGE)
			{
				// Retype the search and the list follows along.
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
						const RECT footer = makeRect(240, 452, kWindowWidth, 502);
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
			const std::unique_ptr<InstallResult> done(
				reinterpret_cast<InstallResult*>(lParam));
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
			const std::unique_ptr<UpdateResult> found(
				reinterpret_cast<UpdateResult*>(lParam));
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
					startUpdateInstall();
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

			// A stat beats reading the whole file twice a second.
			const std::uint64_t logStamp = fileStamp(ui.unlockLogPath);
			const bool logChanged = logStamp != ui.unlockLogStamp;
			ui.unlockLogStamp = logStamp;
			if (const std::wstring line = logChanged
				? cfg::lastLineOf(ui.unlockLogPath) : ui.unlockLog;
				line != ui.unlockLog)
			{
				const bool first = ui.unlockLog.empty();
				ui.unlockLog = line;
				// What the patch itself reported back about the last write.
				if (!line.empty() && !first)
				{
					notePatchLine(line);
				}
				repaint = true;
			}

			if (ui.writeWatchArmed)
			{
				if (ui.unlockLog != ui.writeWatchLog)
				{
					ui.writeWatchArmed = false;   // the patch answered
				}
				else if (ui.writeWatch.ms() > 10000)
				{
					ui.writeWatchArmed = false;
					noteFail(L"The patch never reported that write. It only writes once per "
						L"game session — restart the game to write again.");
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
				DestroyWindow(window);
				return 0;
			}
			if (wParam == VK_TAB)
			{
				ui.tab = ui.tab == Tab::Setup ? Tab::Unlocks
					: (ui.tab == Tab::Unlocks ? Tab::Stats
					: (ui.tab == Tab::Stats ? Tab::Maps : Tab::Setup));
				layout();
				if (ui.tab == Tab::Stats)
				{
					refilterStats();
				}
				InvalidateRect(window, nullptr, FALSE);
				return 0;
			}
			break;
		case WM_CLOSE:
			DestroyWindow(window);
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
		// Built without windres these come back null, which is the old look.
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

		const DWORD fieldStyle = WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL;
		ui.nameField = CreateWindowExW(0, L"EDIT", L"", fieldStyle, 0, 0, 10, 10,
			ui.window, reinterpret_cast<HMENU>(kEditName), instance, nullptr);
		ui.passwordField = CreateWindowExW(0, L"EDIT", L"", fieldStyle, 0, 0, 10, 10,
			ui.window, reinterpret_cast<HMENU>(kEditPassword), instance, nullptr);
		ui.searchField = CreateWindowExW(0, L"EDIT", L"", fieldStyle, 0, 0, 10, 10,
			ui.window, reinterpret_cast<HMENU>(kEditSearch), instance, nullptr);
		ui.valueField = CreateWindowExW(0, L"EDIT", L"", fieldStyle | ES_NUMBER,
			0, 0, 10, 10, ui.window, reinterpret_cast<HMENU>(kEditValue), instance, nullptr);
		ui.levelField = CreateWindowExW(0, L"EDIT", L"", fieldStyle | ES_NUMBER,
			0, 0, 10, 10, ui.window, reinterpret_cast<HMENU>(kEditLevel), instance, nullptr);
		ui.prestigeField = CreateWindowExW(0, L"EDIT", L"", fieldStyle | ES_NUMBER,
			0, 0, 10, 10, ui.window, reinterpret_cast<HMENU>(kEditPrestige), instance, nullptr);
		ui.vialsField = CreateWindowExW(0, L"EDIT", L"", fieldStyle | ES_NUMBER,
			0, 0, 10, 10, ui.window, reinterpret_cast<HMENU>(kEditVials), instance, nullptr);
		SendMessageW(ui.vialsField, EM_SETLIMITTEXT, 3, 0);
		SendMessageW(ui.levelField, EM_SETLIMITTEXT, 4, 0);
		SendMessageW(ui.prestigeField, EM_SETLIMITTEXT, 3, 0);
		SendMessageW(ui.searchField, EM_SETLIMITTEXT, 64, 0);
		SendMessageW(ui.valueField, EM_SETLIMITTEXT, 10, 0);

		SendMessageW(ui.nameField, EM_SETLIMITTEXT, 15, 0); // the patch's name buffer
		SendMessageW(ui.passwordField, EM_SETLIMITTEXT, 1023, 0);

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

		std::fwprintf(out, L"config          %ls\n", config.path().c_str());
		std::fwprintf(out, L"exists          %ls\n", config.exists() ? L"true" : L"false");
		std::fwprintf(out, L"playername      %ls\n",
			widen(config.get("playername", "Unknown Soldier")).c_str());
		std::fwprintf(out, L"isfriendsonly   %ls\n",
			config.flag("isfriendsonly", true) ? L"true" : L"false");
		std::fwprintf(out, L"autoinstallmods %ls\n",
			config.flag("autoinstallmods", false) ? L"true" : L"false");
		std::fwprintf(out, L"autoupdate      %ls\n",
			config.flag("autoupdate", false) ? L"true" : L"false");
		std::fwprintf(out, L"autoinject      %ls\n",
			config.flag("autoinject", false) ? L"true" : L"false");
		std::fwprintf(out, L"unlockall       %ls\n",
			config.flag("unlockall", false) ? L"true" : L"false");
		std::fwprintf(out, L"unlockprofile   %ls\n",
			config.flag("unlockprofile", false) ? L"true" : L"false");
		const int key = config.vkey("unlockallkey", 0x79);
		std::fwprintf(out, L"unlockallkey    0x%02x (%ls)\n", key, hotkeyName(key).c_str());
		std::fwprintf(out, L"write items     %ls\n",
			config.flag("unlock_items", true) ? L"true" : L"false");
		std::fwprintf(out, L"write levels    %ls\n",
			config.flag("unlock_levels", true) ? L"true" : L"false");
		std::fwprintf(out, L"write pro       %ls\n",
			config.flag("unlock_pro", true) ? L"true" : L"false");
		std::fwprintf(out, L"write bits      %ls\n",
			config.flag("unlock_bits", true) ? L"true" : L"false");
		std::fwprintf(out, L"write music     %ls\n",
			config.flag("unlock_music", true) ? L"true" : L"false");
		std::fwprintf(out, L"patch dll       %ls\n", ui.patchDll.c_str());
		std::fwprintf(out, L"game pid        %lu\n", ui.patch.pid);
		std::fwprintf(out, L"patch state     %ls\n", patchStateText().c_str());
		std::fwprintf(out, L"game build      %ls\n", ui.patch.gate.build.c_str());
		std::fwprintf(out, L"gate            %ls\n", ui.patch.gate.describe().c_str());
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
			if (argument == L"-print" || argument == L"--print" || argument == L"/print")
			{
				printOnly = true;
			}
			else if (argument == L"-inject" || argument == L"--inject" || argument == L"/inject")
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
		ui.unlockLog = cfg::lastLineOf(ui.unlockLogPath);
	}
	refreshPatchStatus();
	refreshInjectLabel();
	SetWindowTextW(ui.nameField, widen(ui.config.get("playername", "Unknown Soldier")).c_str());
	SetWindowTextW(ui.passwordField, widen(ui.config.get("networkpassword")).c_str());
	showVials();
	sweepOldFiles();
	setStatus(L"Settings file: " + ui.config.path());
	setStatus(describeTarget());
	startUpdateCheck();

	ShowWindow(ui.window, SW_SHOW);
	UpdateWindow(ui.window);

	MSG message{};
	while (GetMessageW(&message, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}

	destroyFonts();
	if (ui.fieldBrush)
	{
		DeleteObject(ui.fieldBrush);
	}
	Gdiplus::GdiplusShutdown(gdiplusToken);
	return 0;
}
