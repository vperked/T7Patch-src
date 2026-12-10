# T7 Patch

Community anti-crash / anti-exploit patch for Call of Duty: Black Ops III (x64),
with a settings window for your name, lobby password, unlocks and stats.

- **Stops crashes and lobby exploits** that plague BO3 multiplayer and zombies.
- **Keeps your home-network addresses private** — see [IP privacy](#ip-privacy).
- **Lobby password** so only the people you choose can join.
- **Unlocks, stats and per-map records** written into your real profile.
- **Gobblegum factory** spins repeated for you.

**Contents:** [Install](#install) · [First run](#first-run) ·
[The settings window](#the-settings-window) · [IP privacy](#ip-privacy) ·
[Files it writes](#files-it-writes) · [When something goes wrong](#when-something-goes-wrong) ·
[Updates](#updates) · [For developers](#for-developers)

---

## Install

1. Download the latest zip from the [releases page](https://github.com/vperked/T7Patch-src/releases/latest).
2. Extract it anywhere you like.
3. Keep `T7Patch.dll` and `T7PatchSettings.exe` **in the same folder** — the
   window looks for the patch next to itself.

Nothing is installed and nothing goes in the registry. The patch changes no game
files; it only adds its own settings and log files next to `BlackOps3.exe`
(listed under [Files it writes](#files-it-writes)).

Run **one** patch at a time. Another T7 patch (for example the original 3.09
`t7dwidm_protect.exe`) running alongside this one will fight it for the same
game and can crash it.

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

Five tabs — **Setup**, **Unlocks**, **Stats**, **Maps** and **Factory** — and an
**Activity** box along the bottom that records everything the window does: what
happened, whether it worked, how long it took, and the reason when it did not.

### Setup

| Control | What it does |
|---|---|
| **Player name** | The name other players see. Up to 15 characters. |
| **Lobby password** | Players need this to join your lobby. Leave it empty to let anyone in. |
| **Only friends can join my lobby** | Nobody else can find your game in the list. |
| **Install Workshop mods automatically** | Mods a lobby needs are fetched before you join. |
| **Turn the patch on by itself** | Starts the patch as soon as the game is ready, so you do not have to. Off by default. |
| **Install updates automatically** | Downloads a newer release on startup and swaps it in. Off by default. |
| **Swap in a new build while the game runs** | For people building the patch. Leave it off to play. |

Press **Save** to apply. The patch picks changes up within a second — no restart.

Once the patch is running, the main button reads **Reload build**: it swaps the
`T7Patch.dll` next to the window into the game without restarting it. That only
works at the menu; in a match the window refuses rather than risk the game.

### Unlocks

**Unlock All** is the big button. It turns on every switch below it and writes
all of it into your profile: weapons, camos, weapon levels, pro versions, unlock
flags, music, calling cards and a set of career stats. Everything it writes is
profile stats, so it stays after you stop using the patch.

It does not give you DLC map packs, DLC weapons, gobblegums, loot items, extra
class slots or Liquid Divinium. Those are owned on Activision's servers (or
bought), and nothing the patch writes reaches them.

> **This cannot be undone.** Writing to your profile is permanent and the game
> syncs it. There is no button that takes it back out. If you care about your
> current profile, think before you press it.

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

There is no Liquid Divinium option: your divinium balance is not in the stats at
all — it lives on Demonware's loot service, which the patch cannot reach. For
gobblegums, use the **Factory** tab, which spends divinium you really have.

The career stats are multiplayer counters, so they are only ever written into
the multiplayer stats tree, whichever mode you are in when you press the button.

Writing to your profile needs the patch running, because the patch is the part
that does the writing. Each press writes once: nothing is written again the next
time you start the game. The Activity box shows what the patch reported back,
including anything it refused or could not do.

### Stats

For advanced users. Every counter the game keeps, by name — search for one, type
a number, press **Apply**, and it is written while you play. The switch at the
top picks the **Zombies**, **Multiplayer** or **Campaign** set of names, and
Apply writes into that tree only. A written value shows up at the next menu
refresh. Apply writes just that one stat, once — it does not run the Unlocks tab's
groups with it, and it is not written again later.

Most people never need this tab. The Unlocks tab covers what it is normally for.

### Maps

Zombies records kept per map: pick a map, pick one of **score**, **games
played**, **rounds survived**, **highest round**, **time played** or **downs**,
type a value and press **Apply**. Like the Stats tab, it lands at the next menu
refresh.

### Factory

Spins the zombies Gobblegum factory for you. Spin it once by hand in game, then
type how many more spins you want and press **Spin**; the patch repeats that
exact spin, about one and a half seconds apart, and stops by itself after the
game refuses several in a row (out of Liquid Divinium). **Stop** ends a run
early.

> **Every spin is a real purchase.** It spends divinium you really have and
> leaves you really holding the gum.

Under the hood this sets `gumspin` (the count) and `gumspin_request` (a fresh
value per press, so the same count can run twice) in `t7patch.conf`.
`gumspin_interval` sets the gap in milliseconds; 1500 is the default and the
minimum.

---

## IP privacy

Black Ops III tells Demonware and every player in your lobby *every* network
address your PC has — not just your internet address but home-network ones like
`192.168.x.x`, VPN and virtual adapters. The patch strips those private
addresses (home network, loopback, link-local and carrier-grade NAT) from
everything it sends. It is always on; there is nothing to set.

What it does **not** hide is your public internet address. BO3 is peer to peer:
a player who joins you connects straight to that address, and sees it on every
packet you send them anyway. Hiding it from the lobby data does not keep it from
anyone — it just stops people being able to join you, which is what happened in
3.22 and 3.23. If you need your public address hidden, that takes a VPN.

`t7patch.unlocks.log` records `ip privacy: on` when the patch starts. If a game
update moves the code it relies on, the feature switches itself off rather than
edit packets it no longer understands, and the log says why.

---

## Files it writes

All of these sit next to `BlackOps3.exe`. None of them are game files.

| File | What it is |
|---|---|
| `t7patch.conf` | Your settings. Plain text; see below. |
| `t7patch.unlocks.log` | What every profile write, spin and status change did, timestamped. |
| `crashes.log` | Details of any crash the patch caught. |

The settings window shows the exact path of `t7patch.conf` on the Setup tab. The
patch re-reads the file whenever it changes, so you can edit it by hand and the
running game picks it up within a second. The window notices hand edits too.

## When something goes wrong

**The game crashed.** Details go to `crashes.log` next to `BlackOps3.exe`.
Include that file when reporting a problem; it names the exact address.

**"Turn on patch" will not do anything yet.** The game has not reached the main
menu. The line under the status says what it is waiting for.

**"This version of the game is not one the patch knows."** Your BO3 build is
newer or older than the ones the patch has addresses for. It will not start
rather than risk crashing you.

**Nobody can join my lobby.** If you set a lobby password, everyone joining
needs the same one. Then check that you are on 3.24 or later: 3.22 and 3.23
made every lobby unjoinable (see [IP privacy](#ip-privacy)).

**Nothing happened when I wrote to my profile.** Check the Activity box. If a
line reports 0 writes, the patch refused the write safely rather than crashing —
that usually means the game's stat layout differs from what the patch expected.
`t7patch.unlocks.log` names every entry it refused and why.

**Checking what the window resolved.** Run it from a terminal with `-print` and
it dumps the config path, every setting and the patch state, then exits.

```powershell
.\T7PatchSettings.exe -print
```

## Updates

The settings window checks for a newer release on startup and says so in the
Activity box. When there is one, the version in the top-right turns amber —
click it to open the download page. With **Install updates automatically** on,
it downloads the release and swaps in the new `T7PatchSettings.exe` and
`T7Patch.dll` itself; restart the window to use them. With it off, it only ever
checks.

---

# For developers

## Layout

```
src/                    patch sources (C++)
  dllmain.cpp           exports, exception-dispatcher hook, crash logging, Unload()
  Protection.*          lobby/packet inspection, Steam hooks, t7patch.conf
  Hooks.cpp             MinHook detours, memory patches, IP privacy
  Arxan.*               Arxan integrity-check bypass
  CampaignFixes.*       campaign script fixes
  LuaSymbols.*          Lua stack-trace symbolication
  ReliableAckFix.h      host-side reliableAck bounds check (September build)
  StatsUnlock.*         writes unlocks into the live stats tree
  StatsEditor.*         reads the whole stats tree back out (statsdump)
  StatsPathCheck.h      validates every stats path before it is written
  StatsSchema.h         the stats DDL mirrored as structs and members
  StatsDdl.h            schema lookup shared by the checks and the dump
  StatsKeys*.h          stat keys per mode, recovered from the DDL
  LootSpin.*            factory spins
  ReportLog.h           t7patch.unlocks.log and the status line
  GameBuild.h offsets.h supported game builds and addresses
  compat.h framework.h  shared helpers, settings and version
  minhook_build.c       compiles third_party/minhook as C
docs/mp_stats_ddl.md    stats DDL schema (stat keys, unlock paths)
gui/                    T7PatchSettings.exe, the settings window (C++/Win32)
  main.cpp              the whole window: layout, painting, hit testing
  config.cpp            t7patch.conf parsing, mirroring the DLL's parser
  inject.cpp            loads and reloads the patch, and the readiness gate
  update.cpp            GitHub update check and self-update install
  util.cpp              small shared helpers (string conversion, paths, timing)
  StatNames*.h          stat names in index order, generated from StatsKeys*.h
assets/                 app icon (make_icon.py generates it), resource files, dist readme
tools/stats/            generator for the stats schema and key headers
third_party/minhook/    MinHook v1.3.4 (BSD-2-Clause)
tests/                  checks that run without the game (.\build.ps1 -Test)
build.ps1               build, test and release script; writes the result to dist/
dist/                   build output, ready to hand out (not tracked)
T7Patch.slnx/.vcxproj   Visual Studio (MSVC) build
```

## Game builds and addresses

Two retail builds of `BlackOps3.exe` are supported, told apart by PE timestamp
and image size in `src/GameBuild.h`: **September2026**, the one Steam ships, and
the older **February2026**. Every address in the source is a *February* RVA.
`REBASE()` / `bo3::address()` shift it for September: inside
`[0x1D29C20, 0x2EFF000)` the September code sits `0x6C0` lower, and everything
else is unchanged. On any other build the patch refuses to start.

The game's code is Arxan-packed on disk, so byte signatures have to be checked
against a running game or a full memory dump — never against the `.exe`.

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

## Hot reload

**Reload build** (and `autoreload=1`, the "Swap in a new build while the game
runs" switch) replaces a running patch without restarting the game. The window
copies the new DLL to a fresh `T7Patch.reloadN.dll` in `%TEMP%`, maps it, then
calls the old module's `Unload()` export and starts the new one.

- The old module is **never** `FreeLibrary`'d. Its hooks are removed, but a game
  thread can still be returning through its code, so the image stays mapped.
  Expect one extra image per reload until the game exits.
- The gate only allows it at the frontend. Installing hooks mid-match kills the
  game instantly, so a reload is refused there rather than attempted.
- With `autoreload` on, the window waits for the DLL's timestamp to stop moving
  before swapping, so a half-written build is never mapped.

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
The faked career stats go through `unlock_custom`, which accepts `path=value`
entries where a component may be `name`, `name[index]` or `name[*]`. An entry
may start with `mp:`, `zm:` or `cp:`, and is then written only into that tree
(and skipped, with a note in the log, everywhere else):

```
unlock_custom=emblemstats/icons[*]/unlocked=1; mp:playerstatslist[250]/statvalue=23605
```

### When a write happens

A write happens when it is asked for while the patch is running, never because
the file still holds a request from an earlier session. The patch's first read
of `t7patch.conf` after it starts only records where things stand. After that:

| Key | Does |
|---|---|
| `unlock_request` | A new value writes the profile selection (the `unlock_*` switches plus `unlock_custom`) once, into `statsmode`'s tree |
| `unlockprofile` | Switching it from `0` to `1` does the same, for hand edits |
| `stat_request` | A new value writes `stat_writes` once, into `stat_mode`'s tree, with every group switched off — this is what the Stats, Level and Maps tabs use |
| `statsdump` | Switching it from `0` to `1` dumps the tree once |

Earlier builds acted on `unlockprofile=1` every time the game started, and kept
stat edits in `unlock_custom`, so an old edit was written — and uploaded — again
at every injection, sometimes into another mode's tree. The settings window now
removes stat edits it left in `unlock_custom`, tags old career stats `mp:`, and
leaves `unlockprofile` at `0`.

Every entry is checked against the baked schema (`src/StatsSchema.h`) before
anything is written, by `src/StatsPathCheck.h`: the member has to exist in the
tree being written, an index has to be inside its array, and the value has to
be a number that fits the member's width. An entry that fails is skipped and
named in `t7patch.unlocks.log` with the reason, rather than writing a
truncated value or a silent 0 — `vialsowed=300` is refused because the member
holds 8 bits, and `playerstatslist[641]/statvalue=all` is refused rather than
read as 0. The same caps are enforced in the settings window, so a box there
cannot offer a number the write would reject.

## Stats mode

The profile write (`unlock_request`, `unlockprofile`) and the stats dump
(`statsdump`) work on one session mode's stats tree. `statsmode` in
`t7patch.conf` says which (stat edits carry their own, in `stat_mode`):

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

```powershell
.\build.ps1 -Output C:\scratch\T7Patch.dll -NoGui   # build somewhere else; skips dist packaging
```

`-Test` compiles and runs every `tests\*_test.cpp`: `stats_path_check_test.cpp`
exercises `src\StatsPathCheck.h` against the baked schema, and
`reliable_ack_test.cpp` pins the window test in `src\ReliableAckFix.h`. Neither
header needs the game, so the checks run on the spot. They go first and a
failure throws, so a broken check cannot be built past. Most of the cases are
there to keep the paths the patch itself writes — calling cards, stat edits,
rank setting, per-map stats, tree tags — accepted, because a check that
wrongly refuses one of those breaks a working feature with nothing but a line in
the log to show for it.

`dist\` is what you hand out: the two binaries, a short readme
(`assets\dist-readme.txt`) and the MinHook licence. Both binaries carry the app
icon and file version info, which `build.ps1` takes from `ZBR_VERSION_FULL` in
`src\framework.h` and embeds with `windres` (without it the build still works,
minus the icon). To change the icon, edit `assets\make_icon.py` and run
`python assets\make_icon.py`.

**Visual Studio** — open `T7Patch.slnx`, build `Release|x64` (→ `build\Release\T7Patch.dll`; this build has no icon or version resource).

The DLL is built straight with g++. It used to go through `go build
-buildmode=c-shared`, which linked the Go runtime in for no reason and started
six idle threads inside the game; with no runtime left, `Unload()` can take the
patch down cleanly, which is what [hot reload](#hot-reload) relies on.

## Cutting a release

The settings window asks GitHub for `releases/latest` and compares the tag with
its own version, so a release has to be published (not a draft or prerelease —
`releases/latest` skips both) and its tag has to contain a `major.minor`.

`-Load` does the whole thing from a clean working tree:

```powershell
.\build.ps1 -Load
```

It bumps the minor version in `ZBR_VERSION_FULL`, runs the tests, builds the
zip, commits `Release <version>`, pushes, and publishes `v<version>` with the
commit subjects since the previous tag as release notes. It needs `git` and an
authenticated `gh` on PATH, and refuses to run with uncommitted changes.
