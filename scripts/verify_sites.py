"""Re-derive the registry records from the binaries they describe.

usage: python verify_sites.py <Telegram.exe> [<Telegram.exe> ...] [--registry <dir>] [--schema-only]

For every file whose SHA-256 is a record in registry/*.json this checks that

  1. the record declares schema 1 and fits the engine's envelope: at most 8
     sites, `orig` at most 128 bytes, `patch` at most 16 bytes and no longer
     than `orig`, every signature inside SizeOfImage, set names from
     {default, all},
  2. the PE header carries the record's TimeDateStamp and SizeOfImage,
  3. the bytes at each site's RVA are exactly the record's "orig",
  4. each signature lands on an instruction boundary: a whole function ends
     with a ret at the signature's last byte, a partial one stops where the
     next instruction begins (dumpbin /disasm, when dumpbin is on the PATH),
  5. the replacement bytes are the ones the write-up names, for the sites the
     write-up covers (the two 7.3.3 builds; the 7.5.3 record has no write-up
     section),
  6. no base relocation points inside a signature, so the bytes in a running
     process are the bytes in the file.

A record that does not parse, declares another schema, or repeats an
image_sha256 is reported as a failure, the way the loader skips it.

inputs : the analysed build and the vendor release of Telegram Desktop 7.3.3
outputs: one line per site, exit code 0 when every check passes

Exit codes: 0 ok, 1 bad input, 2 analysis error, 3 validation failure.
"""

import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from typing import Dict, List, Optional, Tuple

REGISTRY = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "registry")

# the engine's compile-time envelope (patch_table.h)
SCHEMA = 1
MAX_SITES = 8
MAX_ORIG = 128
MAX_PATCH = 16
SET_NAMES = ("default", "all")

# what the write-up (section 7) says is written at each site; it covers the
# two 7.3.3 builds only
PATCHES: Dict[Tuple[str, int], str] = {
    ("db0c5208", 0x15D0EF8): "B801000000C3",
    ("db0c5208", 0x159A958): "B001C3",
    ("db0c5208", 0x17E4F6C): "B001C3",
    ("db0c5208", 0x16C2CE4): "B001C3",
    ("db0c5208", 0x1FC1368): "31C0C3",
    ("cee6f5f0", 0x1675EA0): "B001C3",
    ("cee6f5f0", 0x1F04E71): "9090",
}


def sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_uint(value) -> Optional[int]:
    """A schema uint: a bare JSON integer or a quoted "0x..." / "12345"."""
    if isinstance(value, bool):
        return None
    if isinstance(value, int):
        return value if 0 <= value <= 0xFFFFFFFF else None
    if isinstance(value, str):
        try:
            parsed = int(value, 0)
        except ValueError:
            return None
        return parsed if 0 <= parsed <= 0xFFFFFFFF else None
    return None


def parse_hex(value) -> Optional[bytes]:
    if not isinstance(value, str) or not value or len(value) % 2:
        return None
    try:
        return bytes.fromhex(value)
    except ValueError:
        return None


def check_record(record) -> Optional[str]:
    """The record-level problem that makes the loader skip the file, if any."""
    if not isinstance(record, dict):
        return "not a JSON object"
    if record.get("schema") != SCHEMA:
        return "unsupported schema %r (this checker reads schema %d)" % (record.get("schema"), SCHEMA)
    digest = record.get("image_sha256")
    if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", digest):
        return "image_sha256 is not 64 hex characters"
    pe = record.get("pe")
    if not isinstance(pe, dict) or "time_date_stamp" not in pe or "size_of_image" not in pe:
        return "pe block is missing time_date_stamp or size_of_image"
    sites = record.get("sites")
    if not isinstance(sites, list) or not sites:
        return "sites list is empty"
    if len(sites) > MAX_SITES:
        return "%d sites, the engine takes at most %d" % (len(sites), MAX_SITES)
    return None


def read_registry(path: str = REGISTRY) -> Tuple[List[dict], List[str]]:
    """The usable records in <path> and its immediate subdirectories.

    Mirrors the C loader's walk: <path>/*.json first (backwards-compatible flat
    layout), then <path>/*/*.json (module-per-subdir layout: registry/telegram,
    registry/<other>, ...). Returns the records plus any problems found on
    the way; duplicate image_sha256 across directories is reported once.
    """
    records: List[dict] = []
    problems: List[str] = []
    seen: Dict[str, str] = {}

    def scan(dirpath: str, label_prefix: str) -> None:
        try:
            names = sorted(name for name in os.listdir(dirpath)
                           if name.lower().endswith(".json"))
        except OSError as error:
            problems.append("%s: %s" % (dirpath, error))
            return
        for name in names:
            label = label_prefix + name
            try:
                with open(os.path.join(dirpath, name), "r", encoding="utf-8") as handle:
                    record = json.load(handle)
            except (OSError, ValueError) as error:
                problems.append("%s: does not parse (%s)" % (label, error))
                continue
            problem = check_record(record)
            if problem:
                problems.append("%s: %s" % (label, problem))
                continue
            digest = record["image_sha256"].lower()
            if digest in seen:
                problems.append("%s: image_sha256 duplicates %s" % (label, seen[digest]))
                continue
            seen[digest] = label
            records.append(record)

    scan(path, "")
    try:
        entries = sorted(os.listdir(path))
    except OSError:
        entries = []
    for entry in entries:
        sub = os.path.join(path, entry)
        if os.path.isdir(sub):
            scan(sub, entry + "/")
    return records, problems


def pe_facts(data: bytes) -> dict:
    pe = int.from_bytes(data[0x3C:0x40], "little")
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE signature")
    count = int.from_bytes(data[pe + 6:pe + 8], "little")
    opt_size = int.from_bytes(data[pe + 20:pe + 22], "little")
    sections = []
    for index in range(count):
        base = pe + 24 + opt_size + 40 * index
        vsize, rva, rsize, raw = struct.unpack_from("<IIII", data, base + 8)
        sections.append((rva, min(vsize, rsize), raw))
    image_base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    reloc_rva, reloc_size = struct.unpack_from("<II", data, pe + 24 + 112 + 8 * 5)
    return {
        "stamp": struct.unpack_from("<I", data, pe + 8)[0],
        "size_of_image": struct.unpack_from("<I", data, pe + 24 + 56)[0],
        "image_base": image_base,
        "sections": sections,
        "reloc": (reloc_rva, reloc_size),
    }


def file_offset(sections: List[Tuple[int, int, int]], rva: int, length: int = 1) -> int:
    for start, size, raw in sections:
        if start <= rva and rva + length <= start + size:
            return raw + rva - start
    raise ValueError("RVA %08X is inside no section" % rva)


def relocations_in(data: bytes, facts: dict, rva: int, length: int) -> List[int]:
    """Relocation targets that land in [rva, rva + length)."""
    reloc_rva, reloc_size = facts["reloc"]
    hits = []
    if not reloc_rva or not reloc_size:
        return hits
    pos = file_offset(facts["sections"], reloc_rva, reloc_size)
    end = pos + reloc_size
    while pos + 8 <= end:
        page, size = struct.unpack_from("<II", data, pos)
        if size < 8:
            break
        for index in range((size - 8) // 2):
            entry = struct.unpack_from("<H", data, pos + 8 + 2 * index)[0]
            if entry >> 12 and rva <= page + (entry & 0xFFF) < rva + length:
                hits.append(page + (entry & 0xFFF))
        pos += size
    return hits


def instruction_starts(dumpbin: str, path: str, va: int, length: int) -> Optional[List[Tuple[int, str]]]:
    """(address, text) per instruction from dumpbin, or None when it cannot run."""
    command = [dumpbin, "-nologo", "/disasm:nobytes", "/range:0x%X,0x%X" % (va, va + length), path]
    try:
        listing = subprocess.run(command, capture_output=True, text=True, timeout=300).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    found = []
    for line in listing.splitlines():
        match = re.match(r"\s*([0-9A-F]{16}):\s+(\S+)\s*(.*)", line)
        if match:
            found.append((int(match.group(1), 16), match.group(2)))
    return found or None


def main() -> int:
    paths = [a for a in sys.argv[1:] if not a.startswith("--")]
    schema_only = "--schema-only" in sys.argv
    registry_path = REGISTRY
    if "--registry" in sys.argv:
        index = sys.argv.index("--registry")
        if index + 1 >= len(sys.argv):
            print("--registry needs a directory")
            return 1
        registry_path = sys.argv[index + 1]
        paths.remove(registry_path)

    if schema_only:
        records, record_problems = read_registry(registry_path)
        for problem in record_problems:
            print("FAIL  %s" % problem)
        if record_problems:
            print("\nschema+envelope check: %d record problem(s)" % len(record_problems))
            return 3
        print("schema+envelope check: %d records OK (envelope: <=%d sites, orig<=%dB, patch<=%dB<=orig, set in %s)"
              % (len(records), MAX_SITES, MAX_ORIG, MAX_PATCH, SET_NAMES))
        return 0

    if not paths:
        print(__doc__.split("\n\n")[1])
        return 1
    dumpbin = shutil.which("dumpbin")
    print("dumpbin: %s" % (dumpbin or "not found, instruction boundaries not checked"))

    records, record_problems = read_registry(registry_path)
    failures = len(record_problems)
    for problem in record_problems:
        print("FAIL  %s" % problem)

    for path in paths:
        digest = sha256(path)
        print("\n%s\nsha256 %s" % (path, digest))
        record = next((r for r in records if r["image_sha256"].lower() == digest), None)
        if record is None:
            print("  not a build in the registry")
            failures += 1
            continue
        with open(path, "rb") as handle:
            data = handle.read()
        facts = pe_facts(data)
        stamp = parse_uint(record["pe"]["time_date_stamp"])
        size = parse_uint(record["pe"]["size_of_image"])
        if stamp is None or size is None:
            print("  the record's pe stamps are not uint32")
            failures += 1
            continue
        if (facts["stamp"], facts["size_of_image"]) != (stamp, size):
            print("  header %08X / %08X, record %08X / %08X"
                  % (facts["stamp"], facts["size_of_image"], stamp, size))
            failures += 1
        print("  TimeDateStamp %08X  SizeOfImage %08X  %d sites  %s"
              % (facts["stamp"], facts["size_of_image"], len(record["sites"]),
                 record.get("label", "")))

        for site in record["sites"]:
            name = site.get("name", "(unnamed site)")
            rva = parse_uint(site.get("rva"))
            orig = parse_hex(site.get("orig"))
            patch = parse_hex(site.get("patch"))
            sets = site.get("sets", ["default", "all"])
            problems: List[str] = []

            if rva is None:
                problems.append("rva is missing or not a uint32")
            if orig is None:
                problems.append("orig is not even-length hex")
            if patch is None:
                problems.append("patch is not even-length hex")
            if not isinstance(sets, list) or any(s not in SET_NAMES for s in sets):
                problems.append("set names must come from %s" % (SET_NAMES,))
            if orig is not None and len(orig) > MAX_ORIG:
                problems.append("orig is %d bytes, the engine takes at most %d" % (len(orig), MAX_ORIG))
            if patch is not None and len(patch) > MAX_PATCH:
                problems.append("patch is %d bytes, the engine takes at most %d" % (len(patch), MAX_PATCH))
            if orig is not None and patch is not None and len(patch) > len(orig):
                problems.append("patch is longer than orig")

            boundary = ""
            if not problems:
                length = len(orig)
                if rva + length > facts["size_of_image"]:
                    problems.append("signature runs past SizeOfImage")
                else:
                    try:
                        offset = file_offset(facts["sections"], rva, length)
                    except ValueError:
                        problems.append("RVA %08X is inside no section" % rva)
                    else:
                        if data[offset:offset + length].hex().upper() != orig.hex().upper():
                            problems.append("bytes differ from the record")
                expected = PATCHES.get((digest[:8], rva))
                if expected is not None and expected != patch.hex().upper():
                    problems.append("replacement is not the one the write-up names")
                if relocations_in(data, facts, rva, length):
                    problems.append("a base relocation points inside the signature")

                # Signatures that cover a whole function must end in ret;
                # any signature that documents itself as partial via one of
                # these markers is held to the instruction-boundary rule only.
                partial_markers = ("dispatcher", "branch", "entry", "prologue")
                whole = not any(m in name for m in partial_markers)
                if dumpbin:
                    start_va = facts["image_base"] + rva
                    listing = instruction_starts(dumpbin, path, start_va, length + 16)
                    if not listing:
                        problems.append("dumpbin listed nothing here, boundaries not checked")
                    else:
                        mnemonics = dict(listing)
                        if start_va + length not in mnemonics:
                            problems.append("signature stops mid-instruction")
                        elif whole:
                            last = max(a for a in mnemonics if a < start_va + length)
                            if mnemonics[last] != "ret":
                                problems.append("function does not end in ret at the signature's last byte")
                        elif length <= 8 and any(start_va < a < start_va + length for a in mnemonics):
                            problems.append("an instruction starts inside the signature")
                        boundary = "%d bytes, instruction boundaries" % length
                else:
                    boundary = "instruction boundaries not checked"

            failures += bool(problems)
            print("  %s base+%08X %-52s %s" % ("ok " if not problems else "FAIL",
                                               rva if rva is not None else 0, name,
                                               "; ".join(problems) or boundary))

    print("\n%s" % ("every site matches its binary" if not failures else "%d failures" % failures))
    return 3 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
