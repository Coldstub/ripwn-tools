# Changelog

All notable changes to `ripwn` land here. Dates are ISO-8601. Each tagged
release attaches a Windows x64 build zip to GitHub Releases; the SHA-256
of every asset is in the release body.

Sections per release: **CLI**, **Telegram**, **Build & CI**,
**Documentation**. A section with no entries is omitted.

## [Unreleased]

## [1.0.0] — 2026-12-26

First public release. The `ripwn` toolkit binary with one subtool, `--tg`,
the Telegram Desktop no-forwards RAM patcher.

### Install
- `install.ps1` + `uninstall.ps1` at the repo root: PowerShell one-liner
  installer (`iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex`)
  that resolves the latest release from the GitHub API, downloads the
  `ripwn-vX.Y.Z-win-x64.zip` asset, verifies its SHA-256 against the
  published `SHA256SUMS`, extracts to `%LOCALAPPDATA%\ripwn`, and
  prepends `%LOCALAPPDATA%\ripwn\bin` to the user PATH (with a
  `WM_SETTINGCHANGE` broadcast so new shells see it immediately). Flags:
  `-Version`, `-InstallDir`, `-NoPath`, `-Force`, `-Source` (local file
  or `file://` for CI / offline). Per-user; no admin rights.
  SHA-256 verification uses `[System.Security.Cryptography.SHA256]`
  rather than the `Get-FileHash` cmdlet, which is absent from the
  `Microsoft.PowerShell.Utility` 3.1.0.0 shipped with some Windows
  PowerShell 5.1 builds.
- `scripts/make_release.ps1`: reproducible packager that builds
  `bin\ripwn.exe`, stages `bin\`, `registry\telegram\`, `LICENSE`,
  `README.md` (short install/usage), `VERSION`, writes
  `ripwn-<Version>-win-x64.zip`, a matching `.sha256`, and
  `SHA256SUMS`. Run before every `gh release`.
- Repository additions are gitignored (`ripwn-*-win-*.zip`,
  `ripwn-*-win-*.zip.sha256`, `SHA256SUMS`, `dist/`) — release assets
  live on GitHub Releases, never in git history.

### CLI
- Toolkit wrapper: `--<tag>` subtool addressing, `--help` and
  `--version` gate bypass, bare-run usage refusal, `--color=auto|always|
  never`, `--no-color`, `--ascii` fallback, `--font slant|elite|doom`,
  per-handle colour auto-detection, Matrix Vector banner (doom/slant/elite
  art with a per-column green→purple gradient) + NFO block carrying
  `[ ripwn --tg v1.0.0 ]`, semantic colour palette on offsets / hashes /
  paths, console-only progress bar.

### Telegram
- `ripwn --tg` subtool: Telegram Desktop x64 "Restrict saving content"
  (noforwards) RAM patcher. Attaches via `OpenProcess` + `ReadProcessMemory`
  (plus `VirtualProtectEx` + `WriteProcessMemory` for the write path),
  SHA-256 build identification with `--force` PE-header fallback, thread-
  caught-inside-gate retry, `--check` read-only state report, `--restore`
  back to original bytes, `--hash` build identification, `--list-builds`
  registry dump. The file on disk is never written.
- Registry: four Telegram Desktop x64 build records.
  - `0ac56ab0….json` — **7.5.4 vendor Release**, verified 2026-12-25 via
    live `--check` against two independent instances.
  - `fce5bf72….json` — 7.5.3 vendor Release (`sites_approved`; one apply
    recorded on 2026-12-16).
  - `db0c5208….json` — 7.3.3 MinSizeRel, unsigned (the write-up's
    analysed build).
  - `cee6f5f0….json` — 7.3.3 vendor Release, signed
    (`td-portable-win-x64-7.3.3.zip`).

### Build & CI
- `scripts\build.cmd`: clang-cl `/W4 /WX /O2 /MT /TC /std:c11`, static
  CRT, single self-contained `bin\ripwn.exe`.
- `.github\workflows\ci.yml`: windows-latest matrix, MSVC x64 dev env,
  build + smoke (`--version`, `--help`, bare gate, `--tg --list-builds`)
  + record validation (`scripts\verify_sites.py --registry registry`).
- Tests: 13 engine tests (apply/check/`--all`/restore lifecycle across
  two stand-in builds, page-type preservation, thread-caught retry,
  tampered-gate refusal, usage errors) + 10 CLI presentation scenarios
  (console/redirected, help, colorless, ASCII fallback, font selection,
  forced colour). Nothing in either suite touches a real Telegram
  process.
- `scripts\verify_sites.py`: re-derives every record from its binary
  (schema, header stamps, bytes, no base relocations inside a signature,
  instruction boundaries via `dumpbin`, and the write-up's replacement
  bytes on the two 7.3.3 sites).

### Documentation
- Full reverse-engineering write-up at
  `docs/research/telegram-noforwards.md` including Appendix E (7.5.3 /
  7.5.4 follow-up).
- Tool reference at `docs/tools/telegram.md`.

### Verified
Live-process `--check` against two independent 7.5.4 instances on
2026-12-25: both report `5/5 original`, bytes in memory match the
record's `orig` byte-for-byte via `ReadProcessMemory`. Different ASLR
base, different `-workdir`, different filesystem path, different PID —
same binary identity confirmed from two sources.

### Not covered yet
- A live `--check` upgrade of the 7.5.3 record (no live 7.5.3 process
  available during the verification session; the hub's install had
  already auto-updated to 7.5.4).
- Chat-view right-click copy/save on messages (ListWidget /
  `history_view_*`) — separate code path from the overlay; not
  re-identified per build yet.
- Server-side `CHAT_FORWARDS_RESTRICTED` on `messages.forwardMessages`
  stands — no client patch touches that.
