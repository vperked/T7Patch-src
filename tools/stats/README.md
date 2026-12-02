# stats tooling

Recovers the Black Ops III stats schema (DDL member names, stat key indices)
from the running game. `tools/` is gitignored, so this stays local; the
generated artifacts — `src/StatsKeys.h` and `docs/mp_stats_ddl.md` — are what
gets committed.

## Why it has to be done at runtime

`BlackOps3.exe` ships Arxan-packed. On disk, `.text` and `.rdata` sit at ~7.9
entropy and contain no game strings whatsoever — not even dvar names like
`g_allowvote`. The DDL assets themselves live in fastfiles under a compression
that is not zlib. Both the decrypted code and the loaded DDL schema only exist
in memory, so everything here reads the live process.

Nothing writes to the game. `t7dump` and `t7scan` only open it with
`PROCESS_VM_READ | PROCESS_QUERY_INFORMATION`.

## Build

```powershell
cd tools\stats
go build -o t7dump.exe .\t7dump
go build -o t7scan.exe .\t7scan
```

## Use

Start the game and get to the main menu so the stats DDL is loaded, then:

```powershell
# 1. the decrypted module image, one file per PE section (for disassembly)
.\t7dump.exe dump

# 2. find the loaded asset; it sits in the big private zone allocation
.\t7scan.exe find "gamedata/ddl/mp/mp_stats.ddl"

# 3. dump the zone around it, plus the block the name strings live in.
#    File names must be the start address in hex - that is the only record
#    of where the bytes came from.
mkdir dumps
.\t7scan.exe dump 0x8aa50000 0x800000 dumps\8aa50000.bin
.\t7scan.exe dump 0x8a700000 0x350000 dumps\8a700000.bin

# 4. inspect, then regenerate the committed artifacts
python ddlread.py dumps "gamedata/ddl/mp/mp_stats.ddl"
python gen_statskeys.py dumps
```

Addresses move every launch, so step 2 has to be repeated per session. If
`ddlread.py` reports member or enum names as `None`, a name string fell outside
the dumped ranges — dump the block it points at and re-run; `gen_statskeys.py`
refuses to write a header with unresolved names.

## Campaign tree

`gen_cp.py` adds the campaign stats tree from the same kind of dump. With the
game at the main menu (open the Campaign menu once if `find` does not see the
asset), find and dump it exactly as above, then:

```powershell
.	7scan.exe find "gamedata/ddl/cp"          # the name below is a guess; this shows what is loaded
python gen_cp.py dumps [<repo-root>] [--asset gamedata/ddl/cp/cp_stats.ddl]
```

It merges the campaign layout into `src/StatsSchema.h` (between marker
comments, so re-running replaces it), picks the two root members that identify
the campaign tree at runtime, and writes `src/StatsKeysCp.h` and
`gui/StatNamesCp.h`. Rebuild afterwards; the stats dump then supports the
campaign tree and `statsmode=cp` can find it.

Other assets work the same way, e.g.
`gamedata/ddl/zm/zm_stats.ddl`, `gamedata/ddl/mp/class_sets.ddl`,
`gamedata/ddl/loadouts/mp_loadouts.ddl`, `gamedata/ddl/common/player.ddl`.

## Disassembling the dumped code

The section files from `t7dump` are flat images, so a file offset is the RVA
minus the section's RVA — the same RVAs `src/offsets.h` uses:

```powershell
objdump -b binary -m i386:x86-64 -D --adjust-vma=0x1000 `
  --start-address=0x1e99b80 --stop-address=0x1e99cc0 dump\00001000.text.bin
```

## Files

| file | what it does |
|---|---|
| `t7dump/main.go` | dumps the decrypted module image, section by section |
| `t7scan/main.go` | searches all committed memory for needles; dumps any region |
| `ddlread.py` | finds a DDL asset in the dumps and walks its structs/members/enums |
| `gen_statskeys.py` | writes `src/StatsKeys.h` and `docs/mp_stats_ddl.md` |
| `gen_schema.py` | writes `src/StatsSchema.h` (multiplayer and Zombies layouts) |
| `gen_cp.py` | adds the campaign layout and keys (see above) |
