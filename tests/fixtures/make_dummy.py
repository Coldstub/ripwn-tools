"""Plant the genuine noforwards gate functions into a built dummy target.

usage: python make_dummy.py --build analysed|vendor <real Telegram.exe>
                             <built dummy exe> <output exe>
                             [--tamper SITE] [--stamp]

Copies each gate byte for byte from a real Telegram.exe into the dummy's
.gate section at the same RVA, then stamps the dummy's PE header with the
real build's TimeDateStamp and SizeOfImage.

inputs : a Telegram.exe whose SHA-256 is one of the two in BUILDS, and an exe
          built from tests/dummy_target.c (with -DVENDOR_STANDIN for the
          vendor build)
outputs: a stand-in Telegram.exe for tests/run_tests.py

  --tamper SITE   flip one byte inside gate SITE (0-based), so the patcher
                  has to refuse it
  --stamp         change TimeDateStamp by one, so no known build matches

Exit codes: 0 ok, 1 bad input, 2 analysis error, 3 validation failure.
"""

import argparse
import hashlib
import struct
import sys
from typing import Dict, List, Tuple

# (name, rva, length): copied from the real file at the same RVA.
# Each list starts with the patcher's sites for that build, in its table's order.
BUILDS = {
    "analysed": {
        "sha256": "db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94",
        "stamp": 0x6AD9ED2C,
        "size_of_image": 0x0F935000,
        "sites": 5,
        "layout": [
            ("ChannelData::allowsForwarding", 0x15D0EF8, 15),
            ("ChatData::allowsForwarding", 0x159A958, 14),
            ("UserData::allowsForwarding", 0x17E4F6C, 24),
            ("PeerData::allowsForwarding", 0x16C2CE4, 90),
            ("HistoryItem::forbidsForward", 0x1FC1368, 10),
            ("PeerData::asUser", 0x16C3090, 11),
            ("PeerData::asChannel", 0x16C2FD8, 12),
            ("PeerData::asChat", 0x16C3008, 12),
        ],
        # (rva, length of the function as a whole): must end in ret, then int3 padding
        "padded": [(0x16C2CE4, 90)],
    },
    "vendor": {
        "sha256": "cee6f5f0e1f9556e827fb65c9eb422dbee3eca7b7723a29d6f1502756e6ca666",
        "stamp": 0x6AD91CC2,
        "size_of_image": 0x0F3CA000,
        "sites": 2,
        "layout": [
            ("PeerData::allowsForwarding", 0x1675EA0, 106),
            # only its first bytes are executed in the stand-in; the patch
            # site is the jb 0x11 bytes in
            ("HistoryItem::forbidsSaving", 0x1F04E60, 0x80),
        ],
        "padded": [(0x1675EA0, 106)],
    },
}


def sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_sections(data: bytes) -> List[Tuple[str, int, int, int, int]]:
    """(name, virtual_size, rva, raw_size, raw_offset) for every section."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE signature")
    count = struct.unpack_from("<H", data, pe + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    sections = []
    for index in range(count):
        base = pe + 24 + opt_size + 40 * index
        name = data[base:base + 8].rstrip(b"\0").decode("ascii", "replace")
        vsize, rva, rsize, raw = struct.unpack_from("<IIII", data, base + 8)
        sections.append((name, vsize, rva, rsize, raw))
    return sections


def file_offset(sections: List[Tuple[str, int, int, int, int]], rva: int, length: int) -> int:
    for _, vsize, start, rsize, raw in sections:
        if start <= rva and rva + length <= start + min(vsize, rsize):
            return raw + rva - start
    raise ValueError("RVA %08X..%08X is inside no section's raw data" % (rva, rva + length - 1))


def main() -> int:
    parser = argparse.ArgumentParser(description="Plant real gate functions into a dummy target.")
    parser.add_argument("--build", required=True, choices=sorted(BUILDS))
    parser.add_argument("real", help="that build's Telegram.exe")
    parser.add_argument("built", help="exe built from tests/dummy_target.c")
    parser.add_argument("output", help="the stand-in to write")
    parser.add_argument("--tamper", type=int, default=None, metavar="SITE",
                        help="flip one byte inside gate SITE (0-based)")
    parser.add_argument("--stamp", action="store_true",
                        help="change TimeDateStamp so no known build matches")
    args = parser.parse_args()
    spec = BUILDS[args.build]

    real_hash = sha256(args.real)
    print("real    sha256 %s  %s" % (real_hash, args.real))
    if real_hash != spec["sha256"]:
        print("not the %s build; its RVAs would mean nothing here" % args.build, file=sys.stderr)
        return 1

    with open(args.real, "rb") as handle:
        real = handle.read()
    with open(args.built, "rb") as handle:
        dummy = bytearray(handle.read())
    print("built   sha256 %s  %s" % (hashlib.sha256(dummy).hexdigest(), args.built))

    real_sections = read_sections(real)
    dummy_sections = read_sections(dummy)
    if not [s for s in dummy_sections if s[0] == ".gate"]:
        print("the dummy has no .gate section", file=sys.stderr)
        return 2

    planted: Dict[str, bytes] = {}
    for name, rva, length in spec["layout"]:
        source = file_offset(real_sections, rva, length)
        target = file_offset(dummy_sections, rva, length)
        code = real[source:source + length]
        dummy[target:target + length] = code
        planted[name] = code
        shown = code if length <= 32 else code[:24] + b"..." + code[-6:]
        print("planted %-30s base+%08X  %3d bytes  %s"
              % (name, rva, length, shown.hex().upper()))

    # whole functions are asserted to end in ret followed by int 3 padding
    for rva, length in spec["padded"]:
        name = next(n for n, r, _ in spec["layout"] if r == rva)
        after = real[file_offset(real_sections, rva, length + 1) + length]
        if planted[name][-1] != 0xC3 or after != 0xCC:
            print("%s is not %d bytes in this build" % (name, length), file=sys.stderr)
            return 3

    if args.tamper is not None:
        if not 0 <= args.tamper < spec["sites"]:
            print("--tamper takes a site number from 0 to %d" % (spec["sites"] - 1), file=sys.stderr)
            return 1
        name, rva, _ = spec["layout"][args.tamper]
        target = file_offset(dummy_sections, rva, 1) + 1
        dummy[target] ^= 0xFF
        print("tampered %-28s base+%08X byte 1 is now %02X" % (name, rva, dummy[target]))

    pe = struct.unpack_from("<I", dummy, 0x3C)[0]
    stamp = spec["stamp"] + (1 if args.stamp else 0)
    struct.pack_into("<I", dummy, pe + 8, stamp)
    struct.pack_into("<I", dummy, pe + 24 + 56, spec["size_of_image"])
    print("header  TimeDateStamp %08X  SizeOfImage %08X%s"
          % (stamp, spec["size_of_image"], "  (deliberately wrong)" if args.stamp else ""))

    with open(args.output, "wb") as handle:
        handle.write(dummy)
    print("wrote    %s  %d bytes" % (args.output, len(dummy)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
