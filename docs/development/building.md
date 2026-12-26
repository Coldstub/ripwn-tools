# Building ripwn

## Requirements

- Windows x64 (the only supported platform today)
- Visual Studio 2022 with the **MSVC v14x x64 toolset** installed
- `clang-cl` and `lld-link` on the `PATH` (ship with VS 2022 under the
  "C++ Clang Compiler for Windows" individual component, or install the
  official LLVM Windows build)
- Optional: `dumpbin.exe` on the `PATH` — enables the instruction-boundary
  check in `scripts\verify_sites.py`

## One command

From an **x64 Native Tools Command Prompt for VS 2022** at the repo root:

```
scripts\build.cmd
```

Successful build is **exit 0, no output** (the compiler runs with `/nologo`
and `/W4 /WX`, so a new warning is a build failure). Output lands at
`bin\ripwn.exe`.

## Building from any shell

If you cannot launch the VS prompt directly (CI, a nested shell, a
non-interactive agent), set `VCVARS64` to the full path of the prompt's
batch file; `scripts\build.cmd` loads it on demand:

```
set "VCVARS64=D:\<vs install>\VC\Auxiliary\Build\vcvars64.bat"
scripts\build.cmd
```

From git-bash:

```bash
MSYS_NO_PATHCONV=1 powershell -NoProfile -Command \
  '$env:VCVARS64="<path to vcvars64.bat>"; \
   $env:PATH="<path to llvm bin>;"+$env:PATH; cmd /c scripts\build.cmd'
```

## What gets built

`scripts\build.cmd` compiles two translation units:

- `src\tg_noforwards_patch.c` — CLI entry, Telegram `--tg` subtool,
  presentation layer
- `src\registry.c` — schema-1 JSON loader

Linked by `lld-link` (named outright with `-fuse-ld=lld` because a Git
distribution's `link.exe` often sits ahead of MSVC's on the `PATH`).

Static CRT (`/MT`), C11 (`/std:c11`), optimised (`/O2`), console subsystem.
Single self-contained `ripwn.exe`; no runtime dependencies beyond the
standard Windows system DLLs.

## Output layout

```
bin\
  ripwn.exe             the toolkit binary
  registry.obj          per-TU object; stays here, gitignored
  tg_noforwards_patch.obj
```

`bin\` is gitignored. Release zips attach to GitHub Releases, never to git
history.

## Runtime registry discovery

`ripwn.exe` looks for records in this order (first hit wins):

1. The directory given to `--registry DIR`
2. `<exe-dir>\registry`
3. `<exe-dir>\..\registry`

Each candidate is walked at two levels: `<dir>\*.json` then
`<dir>\*\*.json`. So the dev layout (exe at `bin\ripwn.exe`, records at
`registry\telegram\*.json`) resolves via rule 3 + the subdir walk; a user
who drops the exe next to a flat `registry\` folder still works (rule 2 +
the root-level scan).

## CI

`.github\workflows\ci.yml` mirrors this process on `windows-latest`:

1. `ilammy/msvc-dev-cmd` sets up the MSVC x64 developer environment
2. `scripts\build.cmd`
3. Smoke `--version`, `--help`, bare run (toolkit gate), `--tg --list-builds`
4. `scripts\verify_sites.py --registry registry` — schema and envelope
   validation across every record

The per-binary byte check in `verify_sites.py` needs real `Telegram.exe`
inputs that cannot ship in CI; local validation covers that step
(`docs\development\testing.md`).
