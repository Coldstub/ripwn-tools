# ripwn

[![ci](https://github.com/Coldstub/ripwn-tools/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/Coldstub/ripwn-tools/actions/workflows/ci.yml)

**Reverse · Build · Break · Document.** A monorepo of small CLI utilities for
authorised reverse-engineering and systems-programming work on Windows. A main
`ripwn.exe` dispatches its subtools through `--<tag>` flags, and standalone
sibling binaries (`ripwn-quill` today) ship in the same install directory
when their runtime shape or target platform does not fit the main CLI.

**License**: [MIT](LICENSE) · **Author**: Crystub · **Brand**: ripwned —
[ripwned.rip](https://ripwned.rip)

---

## Tools

| Tool | Invocation | What it does | Platform | Status | Reference |
|---|---|---|---|---|---|
| Telegram noforwards patcher | `ripwn --tg` | RAM patcher for Telegram Desktop x64 "Restrict saving content" (noforwards) gates. File on disk is never written; restart restores. | Windows x64 | Available | [docs/tools/telegram.md](docs/tools/telegram.md) |
| Loveletter operator console | `ripwn-quill` | Terminal client for the `LLR1` control contract — unix socket or loopback TCP, one-shot for agents, interactive for teammates. | Windows x64 (POSIX source carried) | v0.1.0 (bench-verified; not yet run against a VPS) | [docs/tools/quill.md](docs/tools/quill.md) |

## Install

### One-liner (PowerShell, per-user, no admin)

```powershell
iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex
```

Downloads the latest release zip, verifies its SHA-256 against the published
`SHA256SUMS`, extracts to `%LOCALAPPDATA%\ripwn`, and prepends
`%LOCALAPPDATA%\ripwn\bin` to the user PATH so `ripwn` works from any
directory. Open a new shell, or run the one-shot suggested by the installer,
to pick the PATH change up in the current session.

Pin a version or override the install dir:

```powershell
& ([scriptblock]::Create((iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1).Content)) -Version v1.0.0 -Force
```

Flags: `-Version vX.Y.Z` (default `latest`), `-InstallDir <path>`,
`-NoPath` (skip PATH), `-Force` (overwrite an existing install),
`-Source <file|file:// url>` (install from a local zip, offline).

From a POSIX shell (git-bash, WSL interop):

```bash
powershell -NoProfile -ExecutionPolicy Bypass -Command \
  "iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex"
```

### Download the zip directly

```powershell
# latest; swap vX.Y.Z for a pinned tag
$v = (iwr -useb https://api.github.com/repos/Coldstub/ripwn-tools/releases/latest | ConvertFrom-Json).tag_name
iwr -useb "https://github.com/Coldstub/ripwn-tools/releases/download/$v/ripwn-$v-win-x64.zip" -OutFile "ripwn-$v-win-x64.zip"
iwr -useb "https://github.com/Coldstub/ripwn-tools/releases/download/$v/SHA256SUMS"          -OutFile 'SHA256SUMS'
# verify
(Get-FileHash "ripwn-$v-win-x64.zip" -Algorithm SHA256).Hash.ToLower()
Get-Content 'SHA256SUMS'
# extract wherever you want
Expand-Archive "ripwn-$v-win-x64.zip" -DestinationPath .\ripwn
```

The zip ships `bin\ripwn.exe` and `registry\telegram\*.json` under a common
root. Point PATH at `<extract-root>\bin`, or always invoke the full path and
override `--registry <dir>` if you move things around.

### Uninstall

```powershell
iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/uninstall.ps1 | iex
```

Removes `%LOCALAPPDATA%\ripwn` and strips it from the user PATH. `-KeepFiles`
keeps the install dir and only edits PATH; `-InstallDir <path>` works like the
installer.

## Quick start

```
ripwn --help                                   show every subtool and its flags
ripwn --version                                print the version and exit
ripwn --tg --list-builds                       every known build in the registry
ripwn --tg --hash <path\to\Telegram.exe>       identify a binary by its sha256
ripwn --tg --check --all --pid <N>             read-only verify a live process
ripwn --tg --all --pid <N>                     apply every gate for the --all set
ripwn --tg --restore --all --pid <N>           write the original bytes back

ripwn-quill --help                             show every flag and verb
ripwn-quill --version                          print the version and exit
ripwn-quill --tcp 127.0.0.1:9444 sessions      one-shot verb over loopback TCP
ripwn-quill --tcp 127.0.0.1:9444 --json status one object per reply, never colour
ripwn-quill --socket /run/loveletter/control.sock  interactive console (POSIX)
```

For `ripwn`, the `--<tag>` flag is required — every invocation addresses
one subtool. `--help` and `--version` bypass the gate. A bare `ripwn`
prints help and exits with usage (code 1).

`ripwn-quill` is a sibling binary, not a subtool: it is invoked by its
own name. It shares the install directory, the brand and the presentation
contract with `ripwn.exe`, and shares no code. See
[docs/architecture.md](docs/architecture.md) for the sibling-binary
rationale.

Exit codes: `0` ok, `1` usage, `2` system error, `3` validation failure
(unknown build or unexpected bytes; nothing is written).

## Supported platforms

Windows x64. The `--tg` subtool and the shipped `ripwn-quill` binary are
built for Windows; `apps/ripwn-quill/src/quill.c` carries a POSIX branch
for a Linux build, which is not in the release zip. Cross-platform tools
that do not fit the main CLI land under `apps/` with their own build and
release cadence rather than being wedged into `ripwn.exe`.

## Documentation

- [docs/index.md](docs/index.md) — the map
- [docs/architecture.md](docs/architecture.md) — monorepo shape and
  subtool boundaries
- [docs/development/building.md](docs/development/building.md) — toolchain
  and `scripts\build.cmd`
- [docs/development/testing.md](docs/development/testing.md) — the four
  test surfaces
- [docs/research/](docs/research/) — the reverse-engineering derivations
- [docs/tools/](docs/tools/) — per-tool reference

## Build from source

Needs `clang-cl` and MSVC (both carried by Visual Studio 2022's
"x64 Native Tools" prompt). From that prompt at the repo root:

```
scripts\build.cmd
```

Successful build is exit 0, no output. Output is `bin\ripwn.exe`.
`/W4 /WX`: a new warning is a build failure. Full detail in
[docs/development/building.md](docs/development/building.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the issue and pull-request
shape, the "adding a new Telegram build record" recipe, and the "adding
a new subtool" sketch. A new standalone sibling binary lands under
`apps/<name>/` with its own `build.cmd` and tests, the way
`apps/ripwn-quill/` does.

---

*Lab and research context. Published for study and defensive analysis;
server-side rules are left standing.*
