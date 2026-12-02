"""Reads a loaded Black Ops III DDL asset out of raw memory dumps.

The shipped executable is Arxan-packed, so nothing below exists statically:
dump the live process first with t7scan, then point this at the dump folder.

    go build -o t7scan.exe ./t7scan
    t7scan.exe find "gamedata/ddl/mp/mp_stats.ddl"      # note the zone address
    t7scan.exe dump 0x8aa50000 0x800000 dumps/8aa50000.bin
    t7scan.exe dump 0x8a700000 0x350000 dumps/8a700000.bin
    python ddlread.py dumps gamedata/ddl/mp/mp_stats.ddl

Dump files are named <start-address-in-hex>.bin; that name is the only record
of where the bytes came from. Addresses move every launch, so re-run `find`
for each session.

Structure layouts (recovered from the live asset, stride in bytes):

    asset header   name, version/checksum +0x08, structs +0x20 (count +0x28),
                   enums +0x30 (count +0x38)
    struct  0x38   name, bits +0x08, memberCount +0x0c, members +0x10,
                   hashTable +0x18, hashCount +0x20
    member  0x48   name, leafIndex +0x08, owner +0x10, totalBits +0x18,
                   itemBits +0x1c, offsetBits +0x20, type +0x24,
                   structIndex +0x28, min +0x2c, max +0x30, arrayCount +0x38
    enum    0x28   name, count +0x08, values (const char**) +0x10
"""
import bisect
import glob
import os
import re
import struct
import sys

MEMBER_STRIDE = 0x48
STRUCT_STRIDE = 0x38
ENUM_STRIDE = 0x28

TYPE_NAMES = {
    0: "byte",
    1: "ushort",
    2: "uint",
    3: "int",
    4: "uint64",
    5: "float",
    6: "fixed",
    7: "string",
    8: "struct",
    9: "enum",
    10: "pad",
}

NAME_RX = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


class Memory:
    """Flat view over <hex-address>.bin dumps."""

    def __init__(self, directory):
        self.blobs = []
        for path in sorted(glob.glob(os.path.join(directory, "*.bin"))):
            stem = os.path.splitext(os.path.basename(path))[0]
            try:
                addr = int(stem, 16)
            except ValueError:
                continue
            self.blobs.append((addr, open(path, "rb").read()))
        if not self.blobs:
            raise SystemExit("no <hex-address>.bin dumps in %s" % directory)
        self.blobs.sort()
        self._starts = [b[0] for b in self.blobs]

    def blob_of(self, addr):
        i = bisect.bisect_right(self._starts, addr) - 1
        if i < 0:
            return None
        start, data = self.blobs[i]
        return (start, data) if start <= addr < start + len(data) else None

    def read(self, addr, size):
        b = self.blob_of(addr)
        if not b:
            return None
        off = addr - b[0]
        return b[1][off:off + size] if off + size <= len(b[1]) else None

    def q(self, addr):
        b = self.read(addr, 8)
        return struct.unpack("<Q", b)[0] if b else None

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<I", b)[0] if b else None

    def i32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<i", b)[0] if b else None

    def cstr(self, addr, limit=160):
        b = self.blob_of(addr)
        if not b:
            return None
        off = addr - b[0]
        end = b[1].find(b"\x00", off, off + limit)
        if end <= off:
            return None
        try:
            return b[1][off:end].decode("ascii")
        except UnicodeDecodeError:
            return None

    def name_at(self, addr):
        s = self.cstr(addr)
        return s if s and NAME_RX.match(s) else None

    def find_bytes(self, needle):
        for start, data in self.blobs:
            off = 0
            while True:
                i = data.find(needle, off)
                if i < 0:
                    break
                yield start + i
                off = i + 1

    def find_qword(self, value):
        yield from self.find_bytes(struct.pack("<Q", value))


class Asset:
    """One DDL asset: its struct table, member tables and enums."""

    def __init__(self, mem, header):
        self.mem = mem
        self.header = header
        self.name = mem.cstr(mem.q(header) or 0)
        self.version = mem.u32(header + 0x08)
        self.checksum = mem.u32(header + 0x0C)
        self.structs_ptr = mem.q(header + 0x20)
        self.struct_count = mem.q(header + 0x28) or 0
        self.enums_ptr = mem.q(header + 0x30)
        self.enum_count = mem.q(header + 0x38) or 0

    @classmethod
    def find(cls, mem, asset_name):
        """Locates the asset by name: a pointer to the name string, whose
        containing record has a usable struct table."""
        for name_addr in mem.find_bytes(asset_name.encode() + b"\x00"):
            for ptr_addr in mem.find_qword(name_addr):
                a = cls(mem, ptr_addr)
                if not (0 < a.struct_count < 4096):
                    continue
                root = a.struct(0)
                if root["member_count"] and 0 < root["member_count"] < 4096 \
                        and mem.name_at(mem.q(a.structs_ptr + STRUCT_STRIDE) or 0):
                    return a
        raise SystemExit("asset %r not found in the dumps" % asset_name)

    def struct(self, index):
        b = self.structs_ptr + STRUCT_STRIDE * index
        return {
            "addr": b,
            "name": self.mem.name_at(self.mem.q(b) or 0) or "root",
            "bits": self.mem.u32(b + 0x08),
            "member_count": self.mem.u32(b + 0x0C),
            "members": self.mem.q(b + 0x10),
        }

    def members(self, index):
        s = self.struct(index)
        out = []
        for i in range(s["member_count"] or 0):
            a = s["members"] + MEMBER_STRIDE * i
            out.append({
                "addr": a,
                "name": self.mem.name_at(self.mem.q(a) or 0),
                "leaf_index": self.mem.u32(a + 0x08),
                "total_bits": self.mem.u32(a + 0x18),
                "item_bits": self.mem.u32(a + 0x1C),
                "offset_bits": self.mem.u32(a + 0x20),
                "type": self.mem.u32(a + 0x24),
                "struct_index": self.mem.i32(a + 0x28),
                "min": self.mem.i32(a + 0x2C),
                "max": self.mem.i32(a + 0x30),
                "count": self.mem.u32(a + 0x38),
            })
        return out

    def enum(self, index):
        b = self.enums_ptr + ENUM_STRIDE * index
        count = self.mem.u32(b + 0x08) or 0
        values_ptr = self.mem.q(b + 0x10) or 0
        return {
            "addr": b,
            "name": self.mem.name_at(self.mem.q(b) or 0),
            "count": count,
            "values": [self.mem.name_at(self.mem.q(values_ptr + 8 * k) or 0)
                       for k in range(count)],
        }


def format_member(m):
    kind = TYPE_NAMES.get(m["type"], "type%s" % m["type"])
    bits = m["item_bits"] or m["total_bits"]
    array = "" if m["count"] in (0, 1) else "[%d]" % m["count"]
    extra = ""
    if m["type"] == 8:
        extra = " -> struct #%d" % m["struct_index"]
    elif m["max"]:
        extra = " max=%d" % (m["max"] & 0xFFFFFFFF)
    return "%-34s %-8s %6s bits  off=%-8d%s" % (
        (m["name"] or "?") + array, kind, bits, m["offset_bits"], extra)


def main():
    if len(sys.argv) < 3:
        raise SystemExit("usage: ddlread.py <dump-dir> <asset-name>")
    mem = Memory(sys.argv[1])
    a = Asset.find(mem, sys.argv[2])
    print("asset   :", a.name)
    print("header  : %#x" % a.header)
    print("version : %s  checksum: %#010x" % (a.version, a.checksum or 0))
    print("structs : %d    enums: %d" % (a.struct_count, a.enum_count))
    print()
    for i in range(a.struct_count):
        s = a.struct(i)
        print("struct #%-2d %-32s %8s bits  %4s members"
              % (i, s["name"], s["bits"], s["member_count"]))
    print()
    for i in range(a.enum_count):
        e = a.enum(i)
        print("enum   #%-2d %-32s %5d values" % (i, e["name"], e["count"]))
    print()
    print("root members:")
    for i, m in enumerate(a.members(0)):
        print("%4d %s" % (i, format_member(m)))


if __name__ == "__main__":
    main()
