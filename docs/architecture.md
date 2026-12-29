# Architecture

One Monorepo, one brand, one primary CLI (`ripwn.exe`) dispatching subtools
through `--<tag>` flags, plus zero or more standalone sibling binaries under
`apps/` for tools whose runtime shape or target platform does not fit the
main CLI. Sibling binaries share the install directory, the brand, the
`ripwn-*` naming convention and the Matrix Vector CLI presentation contract;
they share no code with `ripwn.exe` and are invoked by their own name
(`ripwn-quill`, not `ripwn --quill`).

## Repository layout

```
ripwn-public/
├── .github/workflows/        CI (windows-latest, MSVC + clang-cl)
├── src/                      C sources for the ripwn CLI
│   ├── tg_noforwards_patch.c   Telegram --tg subtool + CLI entry
│   ├── registry.c  registry.h  schema-1 JSON loader (shared with any
│   │                            future subtool that wants records)
│   └── patch_table.h           engine envelope (sites/bytes maxima)
├── apps/                     standalone sibling binaries
│   └── ripwn-quill/            loveletter operator console
│       ├── src/quill.c           single-TU C11, POSIX branch + Win32 branch
│       ├── tests/quill_scenarios.py  LLR1 stub harness (23 scenarios)
│       ├── build.cmd             clang-cl /W4 /WX → bin/ripwn-quill.exe
│       ├── README.md             in-tree reference (points at docs/tools/quill.md)
│       └── SPEC.md               design spec v0.1 (wire contract, grammar, open qs)
├── scripts/                  build and repository-maintenance scripts
│   ├── build.cmd               clang-cl /W4 /WX → bin/ripwn.exe
│   ├── make_release.ps1        packages bin/ripwn.exe + bin/ripwn-quill.exe
│   └── verify_sites.py         re-derives registry records from binaries
├── registry/                 record data (one subdir per subtool)
│   └── telegram/               *.json records read by the --tg subtool
├── tests/
│   ├── run_tests.py            engine tests (13 cases, ~70 s)
│   ├── cli/                    CLI presentation scenarios
│   │   ├── scenarios.py          ten colour/banner/help/ascii/font cases
│   │   └── conpty_run.py         ConPTY harness
│   └── fixtures/               stand-in builders + sources
│       ├── build_tests.cmd       produce stand-in Telegram.exe variants
│       ├── make_dummy.py         plant real gate bytes at matching RVAs
│       └── dummy_target.c        the stand-in itself
├── docs/
│   ├── index.md
│   ├── architecture.md
│   ├── tools/telegram.md
│   ├── research/telegram-noforwards.md
│   └── development/{building,testing}.md
├── bin/                      gitignored; `scripts\build.cmd` output
├── build/                    reserved; keep out of history even if used
├── README.md  CHANGELOG.md  LICENSE  CONTRIBUTING.md
├── .gitignore  .gitattributes
└── hashes.txt                SHA-256 + byte size of every tracked file
```

## Ownership

| Directory | Owns |
|---|---|
| `src/` | The CLI entry and every subtool's C implementation. One `tg_noforwards_patch.c` today; a second subtool lands alongside, not inside, this file. |
| `scripts/` | Build, release, and repository-maintenance scripts. Not tool code, not test code. Renamed from `tools/` to avoid semantic collision with the user-visible "tools" in `docs/tools/`. |
| `registry/<module>/` | Record data owned by one subtool. The engine loader walks the root for flat-layout backwards compatibility and every immediate subdirectory for module-per-subdir layout. |
| `tests/` | `run_tests.py` is the generic engine driver (apply/check/restore lifecycle across stand-ins). `tests/cli/` holds output and ConPTY scenarios. `tests/fixtures/` holds the stand-in builders and sources — anything built from a real Telegram.exe argv. |
| `docs/` | User documentation (`tools/`), research write-ups (`research/`), development reference (`development/`). The root `README.md` is the entry; `docs/index.md` is the map. |
| `apps/<tool>/` | A standalone sibling binary with its own `src/`, `tests/`, `build.cmd`, `README.md` and (if the design is non-trivial) `SPEC.md`. Shares the install directory and the brand with `ripwn.exe`; shares no code. `apps/ripwn-quill/` is the first one. |

## Subtool boundary

A `--<tag>` flag addresses one subtool. The flag is required: a bare `ripwn`
invocation prints help with a "pick a tool" message and exits with usage.
`--help` and `--version` bypass the gate.

Internally, `wmain` validates the toolkit flag before any subtool reads its
own arguments, so a typo like `ripwn --xx --list-builds` fails fast with a
clear error, not with "unknown option" from a subtool that never should have
seen the argv.

A subtool's record format lives in `registry/<tag>/*.json`. The C loader
(`registry.c`) reads `schema: 1` records with `image_sha256`, `pe` stamps,
`sites[]` of `{rva, sets, name, patch_asm, note, orig, patch}`. Every other
field is preserved for humans and ignored by the parser. A new subtool with
different record needs either extends the schema (add a `schema: 2` branch
in the loader) or defines its own loader next to the current one — the
decision is made when the second subtool arrives, not before.

## Registry loader walk

`registry_load(dir, …)` scans two levels:

1. `<dir>/*.json` — the flat layout. Backwards-compatible with any prior
   release that dropped JSONs directly in `<exe-dir>/registry` or
   `<exe-dir>/../registry`.
2. `<dir>/*/*.json` — one subdirectory deep. The module-per-subdir layout
   used today.

Duplicate `image_sha256` across both levels is detected and the second
occurrence is skipped with a `[WARN] registry:` line. OOM is fatal; any
other per-file problem (unreadable, unparseable, unknown schema, bad
envelope) is soft — the record is skipped, the rest load.

## CLI contract

| Contract | Stability |
|---|---|
| `ripwn --tg <flags>` | Tool addressing — stable. |
| `ripwn --help` / `--version` | Stable, bypass the gate. |
| Exit codes | `0` ok, `1` usage, `2` system error, `3` validation failure. Stable. |
| Output format of `--list-builds` / `--hash` / per-site check lines | Stable enough that `tests/cli/scenarios.py` asserts against it. A change needs the scenarios updated in the same commit. |
| `--color=auto\|always\|never`, `--no-color`, `--ascii`, `--font slant\|elite\|doom` | Stable. Default colour is auto-detect per handle. |

## Sibling binaries

A sibling binary is a standalone program that ships in the same install
directory as `ripwn.exe` and is invoked by its own name. `ripwn-quill` is
the first one; the pattern is:

1. **Own source tree** at `apps/<name>/src/` with its own `build.cmd`
   emitting `bin/<name>.exe` by default (so release staging finds both
   binaries in the same place).
2. **Own tests** at `apps/<name>/tests/` that take the built binary as an
   argument.
3. **Own version** — a sibling binary tracks its own version string; the
   release packager (`scripts/make_release.ps1`) does not gate on a match
   between `<name>.exe --version` and the release tag the way it does for
   `ripwn.exe`.
4. **Shared presentation contract** — the Matrix Vector CLI v1.0 palette
   and per-handle colour discipline are the only coupling. No shared code
   library is extracted until a third sibling creates real reuse; the
   palette is reimplemented locally in each sibling until then.
5. **No subtool dispatch** — a sibling is not reached through `ripwn <flag>`.
   A shim that re-execs the sibling from the main CLI was considered and
   rejected: it buys one invocation string, and pays for it in a
   `wchar_t → UTF-8` argv marshaller, a shared build matrix that forces
   the stricter of two flag sets on both tools, one CI job with two
   fixture dependencies, and a release that version-bumps both for either.

Why `ripwn-quill` is a sibling and not a subtool: `--tg` is a Windows-only
process-memory patcher with no network; `ripwn-quill` is a POSIX-primary C2
client with no process-memory primitives. They share a brand, an author
stamp, an install dir and a palette — nothing else. The sibling layout
keeps `wmain` honest about what it dispatches, keeps each tool at its own
warning level and its own ABI boundary, and lets each one release on its
own cadence.

## What is explicitly not here

- No framework, plugin ABI, dynamic loader or generic registration system
  for subtools. There is one subtool. Extraction happens when a second
  arrives and the shape is actually known.
- No per-subtool version inside `ripwn.exe`. A single `ripwn vX.Y.Z` carries
  every subtool the main CLI dispatches. Sibling binaries under `apps/`
  carry their own versions.
- No `site/` directory. Reserved; not created speculatively.
- No shared theme library. The Matrix Vector palette is a contract, not a
  module; each binary reimplements it locally until a third sibling creates
  real reuse worth extracting.
