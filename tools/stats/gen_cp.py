"""Adds the campaign stats tree to the patch from a memory dump.

    python gen_cp.py <cp-dump-dir> [<repo-root>] [--asset <name>]

Produces, from the loaded `gamedata/ddl/cp/cp_stats.ddl` asset:

  src/StatsSchema.h     the campaign layout (kCpMembers/kCpStructs) merged in
                        between marker comments, plus kCpSignature: two root
                        members only the campaign tree has, which is how the
                        patch recognises it at runtime (stats_ddl::IdentifyTree)
                        and defines T7_HAVE_CP_SCHEMA, which switches the stats
                        dump's campaign support on
  src/StatsKeysCp.h     enum class CpStatKey, the `playerstatslist` indices
  gui/StatNamesCp.h     the same names as a plain array for the settings window

Re-running replaces what an earlier run wrote; the multiplayer and Zombies
tables are left alone. See ddlread.py for how to produce the dumps. If the
asset name differs, `t7scan.exe find "gamedata/ddl/cp"` shows what is loaded.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ddlread import Asset, Memory  # noqa: E402
from gen_schema import collect, emit  # noqa: E402

DEFAULT_ASSET = "gamedata/ddl/cp/cp_stats.ddl"
NAMES_ENUM = "globalstats_e"

BEGIN_TABLES = "// ---- Cp ----"
END_TABLES = "// ---- end Cp ----"
BEGIN_TRAILER = "// ---- Cp trailer ----"
END_TRAILER = "// ---- end Cp trailer ----"


def read_crlf(path):
    return open(path, "r", newline="", encoding="utf-8").read().replace("\r\n", "\n")


def write_crlf(path, text):
    open(path, "w", newline="", encoding="utf-8").write(text.replace("\n", "\r\n"))


def root_member_names(schema_text, tree):
    """Root member names of the baked Mp/Zm tables in StatsSchema.h."""
    block = re.search(r"k%sMembers\[\] = \{(.*?)\n\};" % tree, schema_text, re.S)
    structs = re.search(r"k%sStructs\[\] = \{(.*?)\n\};" % tree, schema_text, re.S)
    if not block or not structs:
        raise SystemExit("StatsSchema.h has no %s tables; regenerate it with gen_schema.py" % tree)
    rows = re.findall(r'\{ "([^"]*)", -?\d+, \d+, \d+, \d+, \d+u \}', block.group(1))
    first, count = re.search(r'\{ "root", (\d+), (\d+),', structs.group(1)).groups()
    return rows[int(first):int(first) + int(count)]


def pick_signature(structs, members, taken):
    """Two root members of the campaign tree that neither other tree has."""
    root = structs[0]
    names = []
    for m in members[root["first"]:root["first"] + root["count"]]:
        if m["type"] != 10 and m["name"] != "unknown" and m["name"] not in taken:
            names.append(m["name"])
    if len(names) < 2:
        raise SystemExit(
            "fewer than two root members are unique to the campaign tree; "
            "pick signature names by hand (candidates: %r)" % names)
    return names[:2]


def strip_block(text, begin, end):
    pattern = re.compile(r"%s.*?%s\n\n?" % (re.escape(begin), re.escape(end)), re.S)
    return pattern.sub("", text)


def update_schema(path, asset, structs, members, signature):
    text = read_crlf(path)
    text = strip_block(text, BEGIN_TABLES, END_TABLES)
    text = strip_block(text, BEGIN_TRAILER, END_TRAILER)

    tables = []
    emit("Cp", structs, members, tables)
    # emit() writes the opening "// ---- Cp ----" marker itself.
    tables_text = "\n".join(tables) + "\n" + END_TABLES + "\n\n"

    trailer = "\n".join([
        BEGIN_TRAILER,
        "#define T7_HAVE_CP_SCHEMA 1",
        "inline constexpr int kCpRootMembers = %d;" % structs[0]["count"],
        "// Root members only the campaign tree has; stats_ddl::IdentifyTree looks for both.",
        'inline constexpr const char* kCpSignature[2] = { "%s", "%s" };' % tuple(signature),
        END_TRAILER,
        "",
    ])

    anchor = "// Which table to walk is decided at runtime"
    if anchor not in text:
        raise SystemExit("StatsSchema.h has an unexpected tail; expected %r" % anchor)
    text = text.replace(anchor, tables_text + anchor, 1)
    text = text.rstrip("\n") + "\n\n" + trailer

    # The header comment lists the baked assets.
    text = re.sub(r"//   campaign .*\n", "", text)
    zm_line = re.search(r"//   zombies .*\n", text)
    if zm_line:
        text = text.replace(zm_line.group(0), zm_line.group(0) +
            "//   campaign     %s  version %d, checksum %#010x\n" % (asset.name, asset.version, asset.checksum), 1)
    write_crlf(path, text)


def stat_names(asset):
    enum_index = None
    for i in range(asset.enum_count):
        if asset.enum(i)["name"] == NAMES_ENUM:
            enum_index = i
            break
    if enum_index is None:
        listing = ", ".join("%s" % asset.enum(i)["name"] for i in range(asset.enum_count))
        raise SystemExit("no %s enum in the campaign asset; enums are: %s" % (NAMES_ENUM, listing))

    names = [v or "unknown_%d" % i for i, v in enumerate(asset.enum(enum_index)["values"])]
    if len(set(names)) != len(names):
        raise SystemExit("duplicate stat names; a name failed to resolve - dump the block it points at")
    return names


def write_keys(path, asset, names):
    lines = [
        "#pragma once",
        "",
        "// Campaign stat keys, from the `%s` enum of the loaded `%s` asset" % (NAMES_ENUM, asset.name),
        "// (DDL version %d, checksum %#010x)." % (asset.version, asset.checksum),
        "//",
        "// Same shape as the multiplayer keys in StatsKeys.h: the key indexes",
        "// `playerstatslist` at the root of the campaign stats tree, so",
        "// `playerstatslist[<CpStatKey>]/statvalue` is the value. The indices come from",
        "// the game's fastfiles and are tied to the installed build.",
        "//",
        "// Generated by tools/stats/gen_cp.py - do not edit by hand.",
        "",
        "enum class CpStatKey : int",
        "{",
    ]
    lines += ["\t%s = %d," % (n, i) for i, n in enumerate(names)]
    lines += ["", "\tcount = %d," % len(names), "};", "",
              'inline constexpr const char* kCpStatsDdlAsset = "%s";' % asset.name,
              "inline constexpr int kCpStatsDdlVersion = %d;" % asset.version,
              "inline constexpr unsigned int kCpStatsDdlChecksum = %#010xu;" % asset.checksum, ""]
    write_crlf(path, "\n".join(lines))


def write_gui_names(path, names):
    lines = [
        "#pragma once",
        "",
        "// Campaign stat names for the editor's list, in index order: the index is what",
        "// `playerstatslist[<index>]/statvalue` takes. Taken from src/StatsKeysCp.h so",
        "// the two cannot drift apart.",
        "//",
        "// Generated by tools/stats/gen_cp.py - do not edit by hand.",
        "",
        "inline constexpr const char* kCpStatNames[] = {",
    ]
    lines += ['\t"%s",' % n for n in names]
    lines += ["};", ""]
    write_crlf(path, "\n".join(lines))


def main():
    args = sys.argv[1:]
    asset_name = DEFAULT_ASSET
    if "--asset" in args:
        i = args.index("--asset")
        asset_name = args[i + 1]
        del args[i:i + 2]
    if not args:
        raise SystemExit(__doc__)
    dump_dir = args[0]
    repo = args[1] if len(args) > 1 else os.path.normpath(
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

    asset = Asset.find(Memory(dump_dir), asset_name)
    structs, members = collect(asset)
    names = stat_names(asset)

    schema_path = os.path.join(repo, "src", "StatsSchema.h")
    schema_text = read_crlf(schema_path)
    taken = set(root_member_names(schema_text, "Mp")) | set(root_member_names(schema_text, "Zm"))
    signature = pick_signature(structs, members, taken)

    update_schema(schema_path, asset, structs, members, signature)
    write_keys(os.path.join(repo, "src", "StatsKeysCp.h"), asset, names)
    write_gui_names(os.path.join(repo, "gui", "StatNamesCp.h"), names)

    print("campaign asset : %s  version %d  checksum %#010x" % (asset.name, asset.version, asset.checksum))
    print("schema         : %d structs, %d members, %d root members"
          % (len(structs), len(members), structs[0]["count"]))
    print("stat names     : %d" % len(names))
    print("signature      : %s, %s" % tuple(signature))
    print("wrote src/StatsSchema.h, src/StatsKeysCp.h, gui/StatNamesCp.h")


if __name__ == "__main__":
    main()
