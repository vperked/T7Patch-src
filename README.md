# T7 Patch

Community anti-crash / anti-exploit patch for Call of Duty: Black Ops III (x64).

It stops the crashes and lobby exploits that plague BO3 multiplayer and zombies,
and comes with a settings window for your name, lobby password and unlocks.

---

## Install

1. Download the latest zip from the [releases page](https://github.com/vperked/T7Patch-src/releases/latest).
2. Extract it anywhere you like.
3. Keep `T7Patch.dll` and `T7PatchSettings.exe` **in the same folder** — the
   window looks for the patch next to itself.

Nothing is installed, nothing is written to the registry, and no files in your
game folder are modified.

## First run

1. Run `T7PatchSettings.exe`.
2. Start Black Ops III. The window can do it for you — press **Start game** and
   it asks Steam to launch it.
3. Wait for the main menu to appear.
4. Press **Turn on patch**.

The patch can only start once the game reaches the main menu. Before then the
window tells you what it is still waiting for ("Waiting for the game to go
online…", "Waiting for the main menu…"). This is not a bug — starting earlier
would crash the game.

If you would rather not do this every time, turn on **Turn the patch on by
itself** on the Setup tab and the window handles it from then on.

---

## The settings window

Three tabs, and an **Activity** box along the bottom that records everything the
window does — what happened, whether it worked, how long it took, and the reason
when it did not.

### Setup

| Control | What it does |
|---|---|
| **Player name** | The name other players see. Up to 15 characters. |
| **Lobby password** | Players need this to join your lobby. Leave it empty to let anyone in. |
| **Only friends can join my lobby** | Nobody else can find your game in the list. |
| **Install Workshop mods automatically** | Mods a lobby needs are fetched before you join. |
| **Turn the patch on by itself** | Starts the patch as soon as the game is ready, so you do not have to. Off by default. |

Press **Save** to apply. The patch picks changes up within a second — no restart.

### Unlocks

**Unlock All** is the big button. It turns on every switch below it and
writes all of it into your profile: weapons, camos, weapon levels, pro versions,
unlock flags, music, calling cards and a set of career stats. Everything it
writes is profile stats, so it stays after you stop using the patch.

It does not give you DLC map packs, DLC weapons, gobblegums, loot items, extra
class slots or Liquid Divinium. Those are owned on Activision's servers (or
bought), and nothing the patch writes reaches them.

> **This cannot be undone.** Writing to your profile is permanent and the game
> syncs it. There is no button that takes it back out. If you care about
> your current profile, think before you press it.

If you want less than everything, use the switches below it instead and press
**Save to my profile**:

| Switch | What gets written |
|---|---|
| Weapons, gear and camos | Every item marked as bought |
| Weapon levels and XP | Every weapon at max level |
| Pro versions of weapons and perks | The pro upgrade on each item |
| Everything else marked as unlocked | The general unlock flags |
| Music tracks | The music player entries |
| Calling cards and backgrounds | All 1024 card icons and 800 backgrounds |
| Random career stats | A plausible career: kills, deaths, wins, accuracy, time played |

**Random career stats** fills your career counters with numbers that hang
together — deaths follow kills through a realistic K/D, hits and misses follow a
believable accuracy, wins and losses add up to the games played. It is generated
once and then kept, so saving again does not reroll it. Challenge and medal
progress is left alone.

**Liquid divinium** is the one box on this tab that probably will not work, and
it is here so you can find out rather than wonder. There is no divinium balance
in the stats tree at all — the number the game shows you comes from the
Demonware loot service, where it sits next to loot XP and crypto keys, and
nothing the patch writes reaches it. What the stats tree does have is
`vialsowed`, an 8-bit zombies counter (0 to 255) that reads as vials the server
still owes your account rather than vials you hold. Typing a number and pressing
**Apply** writes that, switches the stats target to the zombies tree and asks
for a profile write. The server may honour it, ignore it, or clear it at the
next sync — check the factory in game. If you want gobblegums for certain, use
the **Factory** tab instead.

Writing to your profile needs the patch running, because the patch is the part
that does the writing. The Activity box shows what the patch reported back.

### Factory

Spins the zombies Gobblegum factory for you. Spin it once by hand in game, then
type how many more spins you want and press **Spin**; the patch repeats that
exact spin, a quarter second apart, and stops by itself when the game refuses
one (out of Liquid Divinium). **Stop** ends a run early. Every spin is a real
purchase: it spends divinium you really have and leaves you really holding the
gum.

Under the hood this sets `gumspin` (the count) and `gumspin_request` (a fresh
value per press, so the same count can run twice) in `t7patch.conf`.
`gumspin_interval` sets the gap in milliseconds; 100 is the minimum.

### Stats

For advanced users. Every counter the game keeps, by name — search for one, type
a number, press **Apply**, and it is written while you play. Use the
**Zombies / Multiplayer** switch to pick which set of names you are looking at.

Most people never need this tab. The Unlocks tab covers what it is normally for.

---

## Where your settings live

Everything is stored in `t7patch.conf`, a plain text file next to
`BlackOps3.exe`. The patch re-reads it whenever it changes, so you can edit it by
hand and the running game picks it up within a second. The settings window shows
the exact path on the Setup tab.

The window also notices edits you make to the file by hand while it is open.

## When something goes wrong

**The game crashed.** Details go to `crashes.log` next to `BlackOps3.exe`.
Include that file when reporting a problem; it names the exact address.

**"Turn on patch" will not do anything yet.** The game has not reached the main
menu. The line under the status says what it is waiting for.

**"This version of the game is not one the patch knows."** Your BO3 build is
newer or older than the ones the patch has addresses for. It will not start
rather than risk crashing you.

**Nothing happened when I wrote to my profile.** Check the Activity box. If a
line reports 0 writes, the patch refused the write safely rather than crashing —
that usually means the game's stat layout differs from what the patch expected.

**Checking what the window resolved.** Run it from a terminal with `-print` and
it dumps the config path, every setting and the patch state, then exits.

```powershell
.\T7PatchSettings.exe -print
```

## Updates

The settings window checks for a newer release on startup and tells you in the
Activity box. When there is one, the version in the top-right turns amber —
click it to open the download page. It only ever checks; it never downloads or
replaces anything on its own.

---

# For developers

## Layout

```
src/                    patch sources (C++)
  dllmain.cpp           exports, exception-dispatcher hook, crash logging
  Protection.*          lobby/packet inspection, Steam hooks, t7patch.conf
  Hooks.cpp             MinHook detours and memory patches
  Arxan.*               Arxan integrity-check bypass
  CampaignFixes.*       campaign script fixes
  LuaSymbols.*          Lua stack-trace symbolication
  StatsUnlock.*         writes unlocks into the live stats tree
  StatsSchema.h         the stats DDL mirrored as structs and members
  GameBuild.h offsets.h supported game builds and addresses
  StatsKeys.h           player stat keys recovered from mp_stats.ddl
  minhook_build.c       compiles third_party/minhook as C
docs/mp_stats_ddl.md    stats DDL schema (stat keys, unlock paths)
gui/                    T7PatchSettings.exe, the settings window (C++/Win32)
  main.cpp              the whole window: layout, painting, hit testing
  config.cpp            t7patch.conf parsing, mirroring the DLL's parser
  inject.cpp            loads the patch and the readiness gate
  update.cpp            GitHub update check and self-update install
  util.cpp              small shared helpers (string conversion, paths, timing)
  StatNames.h           stat names in index order, generated from StatsKeys.h
assets/                 app icon (make_icon.py generates it), resource files, dist readme
third_party/minhook/    MinHook v1.3.4 (BSD-2-Clause)
tests/                  checks that run without the game (.\build.ps1 -Test)
build.ps1               build script; writes the result to dist/
dist/                   build output, ready to hand out (not tracked)
T7Patch.slnx/.vcxproj   Visual Studio (MSVC) build
```

## The settings window

A single C++/Win32 window that draws its own controls with GDI+ (dark, per-monitor
DPI aware, no dialog resources). The only real child controls are the text
fields; switches, buttons, chips and list rows are drawn and hit-tested by hand
against the same rectangles the paint pass uses, all filled in by `layout()`.

It never touches the game's memory for settings. It writes `t7patch.conf` and
the patch re-reads that file whenever its timestamp changes. It does load the
patch into the game, through `LoadLibraryW` on a remote thread followed by the
DLL's `zbr_run_gamemode_lui` export, once the readiness gate in `gui/inject.cpp`
passes — the gate exists because starting the patch before the frontend is up
dereferences a null lobby pointer and takes the game down.

## Unlock All, precisely

There is one mechanism. `stats_unlock` (`src/StatsUnlock.cpp`) writes into the
live stats DDL tree: `itemstats[*]`, `unlocks[*]`, `musicunlocks[*]`, plus
anything in the free-form `unlock_custom` list. The game owns when it saves and
syncs, and carries these values with it when it does.

Earlier builds also hooked the game's ownership queries
(`LiveInventory_*`, `LiveEntitlements_IsEntitlementActiveForController`,
`UserHasLicenseForApp`) and answered "owned" while the patch ran. That was
removed: it never persisted, and it made DLC and loot look available when the
servers did not agree. The `unlockall`, `unlockallkey`, `gumcount` and
`itemcount` keys in old `t7patch.conf` files are ignored, and the settings
window drops them the next time it saves.

The settings window's Unlock All turns every group on and requests that write.
Calling cards and the faked career stats go through `unlock_custom`, which accepts
`path=value` entries where a component may be `name`, `name[index]` or `name[*]`:

```
unlock_custom=emblemstats/icons[*]/unlocked=1; playerstatslist[250]/statvalue=23605
```

Every entry is checked against the baked schema (`src/StatsSchema.h`) before
anything is written, by `src/StatsPathCheck.h`: the member has to exist in the
tree being written, an index has to be inside its array, and the value has to
be a number that fits the member'''s width. An entry that fails is skipped and
named in `t7patch.unlocks.log` with the reason, rather than writing a
truncated value or a silent 0 — `vialsowed=300` is refused because the member
holds 8 bits, and `playerstatslist[641]/statvalue=all` is refused rather than
read as 0. The same caps are enforced in the settings window, so a box there
cannot offer a number the write would reject.

## Stats mode

The profile writer (`unlockprofile`, `unlock_custom`) and the stats dump
(`statsdump`) work on one session mode's stats tree. `statsmode` in
`t7patch.conf` says which:

```
statsmode=auto     # default: whatever the game is in right now
statsmode=mp       # multiplayer
statsmode=zm       # zombies
statsmode=cp       # campaign
```

A named mode is written only to a tree that identifies as that mode (by member
names only it has), never by mode number, so a stale or mistyped value cannot
put a stat into the wrong tree. If that mode's tree is not loaded yet the
status line says so and the patch keeps trying; open the mode once in the game.
Anything else in the file counts as `auto`. The tree layouts and stat names
(`src/StatsSchema.h`, `src/StatsKeys*.h`) are generated by `tools/stats`.

## Building

**MinGW-w64 GCC** — needs a 64-bit MinGW-w64 `gcc`/`g++` on PATH (and `windres` for the icon):

```powershell
.\build.ps1          # -> dist\T7Patch.dll, dist\T7PatchSettings.exe, README.txt, MinHook licence
```

```powershell
.\build.ps1 -Zip     # ... plus dist\T7Patch-<version>.zip
```

```powershell
.\build.ps1 -NoGui   # DLL only
```

```powershell
.\build.ps1 -Test    # run the checks in tests\ first, then build
```

`-Test` compiles and runs every `tests\*_test.cpp`: `stats_path_check_test.cpp`
exercises `src\StatsPathCheck.h` against the baked schema, and
`reliable_ack_test.cpp` pins the window test in `src\ReliableAckFix.h`. Neither
header needs the game, so the checks run on the spot. `-Load` runs them too. They go first and a failure throws, so a
broken check cannot be built past. Most of the cases are there to keep the paths
the patch itself writes — calling cards, stat edits, rank setting, per-map
stats, liquid divinium — accepted, because a check that wrongly refuses one of
those breaks a working feature with nothing but a line in the log to show for
it.

`dist\` is what you hand out: the two binaries, a short readme and the MinHook
licence. Both binaries carry the app icon and file version info, which
`build.ps1` takes from `ZBR_VERSION_FULL` in `src\framework.h` and embeds with
`windres` (without it the build still works, minus the icon). To change the
icon, edit `assets\make_icon.py` and run `python assets\make_icon.py`.

**Visual Studio** — open `T7Patch.slnx`, build `Release|x64` (→ `build\Release\T7Patch.dll`; this build has no icon or version resource).

The DLL is built straight with g++ (it used to go through `go build
-buildmode=c-shared`, which linked the Go runtime in for no reason and started
six idle threads inside the game). It no longer hosts a runtime, which is what
used to make it unsafe to `FreeLibrary`; unloading it after `Unload()` has not
been tested since.

## Cutting a release

The settings window asks GitHub for `releases/latest` and compares the tag with
its own version, so a release has to be published (not a draft or prerelease —
`releases/latest` skips both) and its tag has to contain a `major.minor`.

1. Bump `ZBR_VERSION_FULL` in `src\framework.h`.
2. `.\build.ps1 -Zip`
3. `gh release create v3.11 dist\T7Patch-3.11.zip --title "T7 Patch 3.11" --notes "..."`
