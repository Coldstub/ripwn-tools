# Architecture

One Monorepo, one brand, one primary CLI, multiple subtools. Standalone
programs are allowed later under `apps/` but there are none today, so
`apps/` is not created.

## Repository layout

```
ripwn-public/
├── .github/workflows/        CI (windows-latest, MSVC + clang-cl)
├── src/                      C sources for the ripwn CLI
│   ├── tg_noforwards_patch.c   Telegram --tg subtool + CLI entry
│   ├── registry.c  registry.h  schema-1 JSON loader (shared with any
│   │                            future subtool that wants records)
│   └── patch_table.h           engine envelope (sites/bytes maxima)
├── scripts/                  build and repository-maintenance scripts
│   ├── build.cmd               clang-cl /W4 /WX → bin/ripwn.exe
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
| `apps/` | Standalone programs with their own entry point / build system / release cycle. Not created yet. |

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

## What is explicitly not here

- No framework, plugin ABI, dynamic loader or generic registration system
  for subtools. There is one subtool. Extraction happens when a second
  arrives and the shape is actually known.
- No per-subtool version. A single `ripwn vX.Y.Z` carries everything until
  a standalone app under `apps/` needs an independent release cadence.
- No `apps/` or `site/` directory. Both are reserved; neither is created
  speculatively.
