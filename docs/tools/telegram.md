# ripwn --tg (Telegram noforwards patcher)

**ripwn v1.1.0** · subtool `--tg` · Written by Crystub · Published by ripwned ·
<https://ripwned.rip>

A command-line RAM patcher for the client-side "Restrict saving content"
gates of Telegram Desktop 7.3.3 and 7.5.x x64 on Windows 10 19045. It rewrites
the gates inside a running `Telegram.exe`. The file on disk is not touched,
and restarting the client puts the original code back.

The toolkit binary is `ripwn.exe`; `--tg` selects this (the Telegram)
subtool. The source file keeps its development name `tg_noforwards_patch.c`
for history continuity. Branding lives only in the presentation layer — see
[Brand and output](#brand-and-output). The patch engine is unchanged by it.

The addresses and the replacement bytes come from
[`telegram-noforwards-writeup.md`](telegram-noforwards-writeup.md), section 7. Every
value in [`patch_table.h`](patch_table.h) was re-derived from the two
binaries it describes before this tool was written (see
[Checks](#checks)).

Status: the write path is verified against stand-ins that carry the genuine
gate bytes (see [Tests](#tests)); the vendor 7.5.3 x64 build was applied once
in a live client on 2026-12-16 (see [Live run](#live-run-2026-12-16)); and
the vendor 7.5.4 x64 build's record is **`verified`** as of 2026-12-25 by live
`--check` against two independent instances (see
[Verified 7.5.4](#verified-754-2026-12-25)). Neither 7.3.3 build has been
patched in a running client by this tool; the only 7.3.3 site ever run live is
`ChannelData::allowsForwarding`, in the write-up's debugger session. Run
`--check` first on anything else.

## Brand and output

Matrix Vector CLI (ripwned design specification v1.0): ASCII branding plus
semantic highlighting, not a green-washed terminal. Implemented in the output
section of `tg_noforwards_patch.c`; no shared theme library is extracted yet
(the spec's stop condition: wait for a second tool to create real reuse).

- **Identity.** Banner carries the figlet `RIPWNED` mark in one of three
  selectable fonts — `--font slant`, `--font elite`, `--font doom` (the
  default) — with a per-column green→purple gradient, and under it a
  scene-style NFO block: a rule reading `───[ ripwn --tg v1.1.0 ]───` across
  that font's art width (the toolkit brand in TK_BRAND, the `--tg` subtool
  selector in TK_ACTION, the version in TK_VALUE), then dot-aligned
  `type` / `code` / `release` / `www` fields carrying the descriptor,
  `Crystub`, `ripwned` and `https://ripwned.rip`. An unknown font name is a
  usage error. A console run ends with the watermark footer
  `ripwned_ / Reverse Engineering · Systems · Security`. Under `--ascii` the
  art comes from the font's ASCII fallback: slant and doom are pure ASCII,
  elite draws doom's art.
- **Banner sizes by context.** A full (art + NFO block) for an interactive
  patch run on a console; B compact (`[ ripwned_ ]` + identity) for `--hash` /
  `--list-builds` on a console; C minimal (`ripwn v1.1.0`) once stdout is
  redirected or piped. `--help` uses the brand head + USAGE/OPTIONS/PROJECT
  layout.
- **Semantic color.** Only level tags, section headers, state words, values
  (offsets, hashes, stamps, versions, counts — purple), paths (gray-green) and
  URLs carry tokens; body text stays neutral. 24-bit ANSI
  (`ESC[38;2;R;G;Bm`), reset at every line end so nothing leaks into the shell.
  The tool never changes the terminal background.
- **Log levels.** `[INFO]`, `[ OK ]`, `[WARN]`, `[SKIP]`, `[FAIL]`, `[DBG ]`,
  plus `[SUCCESS]` / `[ABORTED]` for the final state. The displayed state always
  matches the runtime state: `[ABORTED] nothing was written.` only prints when
  nothing was written.
- **Streams.** Normal results on stdout; errors, warnings, diagnostics
  (`[INFO]` stages, `Elapsed:`) and the progress bar on stderr. Exit codes
  unchanged: 0 ok, 1 usage, 2 system, 3 validation.
- **Color policy.** `--color=auto|always|never` (default `auto`); `--no-color`
  is `--color=never`, and `NO_COLOR` present and non-empty is the same unless a
  flag overrides it (an empty `NO_COLOR` does not disable). `auto` is off per
  handle for non-TTY output, and a console that cannot enable VT processing
  degrades to plain rather than emitting escapes a legacy console would print
  as text — and says so once on stderr. `always` emits colour whatever the
  destination and asks for the full banner, so it also works through a pipe.
- **Progress.** A real per-site bar on console stderr only; disabled on
  non-TTY. No fake progress.
- **ASCII fallback.** `--ascii` swaps the decorative glyphs for plain
  equivalents: the NFO rule and the separators use `-`, the progress bar `#`
  and `.`, and the middle dot in the attribution and the watermark becomes
  `-`. The art comes from the font's ASCII fallback — slant and doom are
  already pure ASCII; elite is built from half-blocks whose vertical joining no
  one-to-one mapping can recover, so each font declares the art it falls back
  to and elite draws doom's. Output is then pure ASCII with any font; the
  color policy is unchanged.

**Frozen at v1.0 (2026-12-11); banner revised 2026-12-18 on operator request.**
The palette is unchanged. Banner A moved from the hand-set `RIPWN` mark to
figlet art with an NFO block, selectable with `--font`; `--ascii` and
`--color=<mode>` were added. No shared theme library until a second tool
creates real reuse.
Durable notes: [`knowledge/systems/matrix-vector-cli-presentation.md`](../../knowledge/systems/matrix-vector-cli-presentation.md)
(the contract) and [`knowledge/systems/conpty-child-stdio.md`](../../knowledge/systems/conpty-child-stdio.md)
(the console-test harness wiring).

## Usage

```
ripwn --tg [--pid N] [--all] [--check | --restore] [--force]
ripwn --tg --hash <Telegram.exe>
ripwn --tg --list-builds
```

`--tg` is required: every invocation of this subtool must name it. The
toolkit binary (`ripwn.exe`) refuses to run without a subtool flag so there
is always a visible mode in the command line.

With no mode flag it applies the default patch set to the one
`Telegram.exe` that is running:

Redirected / piped (minimal banner, plain, results on stdout):

```
> ripwn.exe --tg
ripwn v1.1.0
[ TARGET ]
Telegram.exe pid <pid>
  image   <path>\Telegram.exe
  base    <module base>, SizeOfImage 0F935000
  sha256  db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94
  build   Telegram Desktop 7.3.3 x64, MinSizeRel, unsigned (the build the write-up analyses)
  mode    apply, default set (--all for every site)

[ EXECUTION ]
  original   base+015D0EF8  ChannelData::allowsForwarding
             in memory: 8b81e801000048c1e814f6d02401c3
             would write b801000000c3 over the first 6 bytes (mov eax, 1 ; ret)
             runtime-tested in the write-up, section 6

wrote 1 of 1 sites that needed it (1 selected), with <n> thread(s) suspended for <ms> ms
[ OK ]  read back: all 1 selected sites are patched.
[SUCCESS] patch completed.
```

On a console the same run opens with the doom banner and its NFO block and
closes with the watermark footer; `[INFO]` stages, `Elapsed:` and the progress
bar go to stderr. Errors and refusals go to stderr on every handle.

The text is the tool's own; the angle-bracketed fields depend on the run.
Without `--force`, the `sha256` line above appears as shown. With it, that
line reads `header  TimeDateStamp <stamp>, SizeOfImage <size> (--force:
file hash not checked)` instead.

| Option | Meaning |
|---|---|
| (no mode flag) | apply the default patch set |
| `--all` | use every known site for the build instead of the default set; applies to `--check` and `--restore` too |
| `--check` | read-only: report the state of each selected site, write nothing |
| `--restore` | write the original bytes back over a patch |
| `--pid N` | target that process, when several are called `Telegram.exe` |
| `--force` | skip the SHA-256 of the on-disk image and key the build on the PE header stamps and the bytes at the sites |
| `--hash <file>` | print the SHA-256 of a `Telegram.exe` and name its build |
| `--list-builds` | print every record in the registry and exit |
| `--registry DIR` | override the registry directory |
| `--no-color` | disable ANSI colors (also honored: `NO_COLOR`, non-TTY) |
| `--ascii` | draw the banner rule, separators and progress bar in plain ASCII; elite art falls back to doom |
| `--color=<mode>` | `always`, `never` or `auto` (default `auto`); `always` also forces the full banner |
| `--font <name>` | banner art: `slant`, `elite` or `doom` (default `doom`) |
| `--tg` | select the Telegram subtool (required; every other mode flag below is a Telegram sub-flag and needs `--tg`) |
| `-V`, `--version` | print `ripwn v1.1.0` and exit |
| `-h`, `--help` | the branded help page (USAGE / OPTIONS / PROJECT) |

Exit codes: `0` ok, `1` usage, `2` system error, `3` validation failure
(unknown build or unexpected bytes; nothing is written).

Run it from the same account as Telegram.

## Which sites

Four build records are known: the two 7.3.3 x64 builds below, the vendor
7.5.3 x64 build in
`registry/telegram/fce5bf728d920b570e449a398230bd032ca80f4ce1d2ac63d5da301fbb85c483.json`
(sites in [7.5.3 record](#vendor-753-record), 2026-12-16 live apply in
[Live run](#live-run-2026-12-16)), and the vendor 7.5.4 x64 build in
`registry/telegram/0ac56ab05ede2864853c68db824f3b4b40a4a25e2e96d6ea37f1abe1e54d03bd.json`
(sites in [7.5.4 record](#vendor-754-record), verification in
[Verified 7.5.4](#verified-754-2026-12-25)). The patcher identifies the build
from the SHA-256 of the on-disk image and refuses anything else.

**Analysed build**, `db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94`,
unsigned, `MinSizeRel`. This is the build the write-up reversed.

| Set | RVA | Function | Original bytes | Written | Effect |
|---|---|---|---|---|---|
| default | `015D0EF8` | `ChannelData::allowsForwarding` | `8B81E801000048C1E814F6D02401C3` | `B801000000C3` | channels are always allowed |
| `--all` | `0159A958` | `ChatData::allowsForwarding` | `8B8180020000C1E808F6D02401C3` | `B001C3` | basic groups are always allowed |
| `--all` | `017E4F6C` | `UserData::allowsForwarding` | `8B91180200000FBAE21D72090FBAE21E7203B001C332C0C3` | `B001C3` | private chats are always allowed |
| `--all` | `016C2CE4` | `PeerData::allowsForwarding` | `40534883EC20` and 26 more bytes | `B001C3` | every peer type, for callers of the dispatcher |
| `--all` | `01FC1368` | `HistoryItem::forbidsForward` | `8B412848C1E8112401C3` | `31C0C3` | no message is flagged |

**Vendor build**, `cee6f5f0e1f9556e827fb65c9eb422dbee3eca7b7723a29d6f1502756e6ca666`,
signed, from `td-portable-win-x64-7.3.3.zip`. Its `Release` build inlines
the three peer tests into one function.

| Set | RVA | Function | Original bytes | Written | Effect |
|---|---|---|---|---|---|
| default | `01675EA0` | `PeerData::allowsForwarding` | 106 bytes, starting `440FB6410E` | `B001C3` | every peer type is always allowed |
| `--all` | `01F04E71` | `HistoryItem::forbidsSaving`, its `NoForwards` branch | `7244` | `9090` | that branch is never taken; the TTL and paid-media checks are untouched |

`HistoryItem::forbidsSaving` is not replaced as a whole in the analysed
build, deliberately. Doing so would also disable the time-to-live and
paid-media checks it shares a function with.

### Vendor 7.5.3 record

`fce5bf728d920b570e449a398230bd032ca80f4ce1d2ac63d5da301fbb85c483`, 267,890,728 B,
`TimeDateStamp 0x6B1AD430`, `SizeOfImage 0x10536000`, source tag `v7.5.2`
(closest; live leads upstream by one patch). Signed by Telegram FZ-LLC
(GlobalSign EV, thumbprint `C8CB11E5352916312801039AEDC5F9E8C78E48D8`). The
per-class `allowsForwarding` leaves are inlined into one `PeerData::allowsForwarding`
dispatcher; the overlay has grown a two-call `hasCopy`/`showCopy` entry; the
screenshot block is patched at the inlined `jnz` that selects the enable path.

| Set | RVA | Function | Written | Effect |
|---|---|---|---|---|
| default | `02C30ED0` | `OverlayWidget::hasCopyMediaRestriction` (entry) | `32C0C3` | overlay treats every media as unrestricted |
| `--all` | `02C30FF0` | `OverlayWidget::showCopyMediaRestriction` (entry) | `32C0C3` | toast suppressed; redundant with site 1, kept for OPSEC |
| default | `01977260` | `PeerData::allowsForwarding` (peer dispatcher) | `B001C3` | every peer type is always allowed |
| default | `0237B8F0` | `HistoryItem::forbidsSaving` (entry) | `32C0C3` | every message allows saving (tradeoff: also neutralises TTL/paid-media checks) |
| default | `02C28E52` | `OverlayWidget::applyScreenshotProtection` (skip enable branch) | `9090` | NOPs the `jnz` that selects `WDA_EXCLUDEFROMCAPTURE` |

### Vendor 7.5.4 record

`0ac56ab05ede2864853c68db824f3b4b40a4a25e2e96d6ea37f1abe1e54d03bd`, 268,992,552 B,
`TimeDateStamp 0x6B29ADCA`, `SizeOfImage 0x10644000`, source tag `v7.5.4`
(exact match). Signed by Telegram FZ-LLC (same thumbprint). Byte-identical
`orig` prefixes to 7.5.3 for sites 1–4; site 5 differs only in two IAT `rel32`
displacements, same two-byte `75 0E -> 90 90` patch target.

| Set | RVA | Function | Written | Effect |
|---|---|---|---|---|
| default | `02CB1930` | `OverlayWidget::hasCopyMediaRestriction` (entry) | `32C0C3` | same as 7.5.3 |
| `--all` | `02CB1A50` | `OverlayWidget::showCopyMediaRestriction` (entry) | `32C0C3` | same as 7.5.3 |
| default | `019C0CF0` | `PeerData::allowsForwarding` (peer dispatcher) | `B001C3` | same as 7.5.3 |
| default | `023E6470` | `HistoryItem::forbidsSaving` (entry) | `32C0C3` | same as 7.5.3 |
| default | `02CA98B2` | `OverlayWidget::applyScreenshotProtection` (skip enable branch) | `9090` | same as 7.5.3 |

## What it does

1. Finds `Telegram.exe`, or takes `--pid`, and opens it with
   `PROCESS_QUERY_INFORMATION | PROCESS_VM_READ`, plus
   `PROCESS_VM_WRITE | PROCESS_VM_OPERATION` unless the mode is `--check`.
2. Reads the main module's base, path and size with `K32EnumProcessModules`
   and `K32GetModuleInformation`, then reads the PE header out of the
   process: `Machine`, `TimeDateStamp`, `SizeOfImage`. It stops unless the
   machine is x64.
3. Hashes the image on disk with SHA-256 and looks the digest up in the
   records loaded from `registry\*.json`. With `--force` it skips the hash
   and looks the header stamps up instead.
4. Reads every selected site and compares it with the bytes the build is
   known to hold there. Each site must be the original function or exactly
   what this tool writes. Anything else and it stops before writing.
5. Suspends every thread of the target. If a thread is standing strictly
   inside bytes that are about to change, it resumes them all and tries
   again; see [Why threads are checked](#why-threads-are-checked).
6. For each site: `VirtualProtectEx` to `PAGE_EXECUTE_READWRITE`,
   `WriteProcessMemory`, `VirtualProtectEx` back to the previous
   protection, `FlushInstructionCache`.
7. Resumes the threads, reads every site back, and reports.

The client freezes for the length of steps 5 and 6, and the tool prints
how long that was. On the stand-ins, which have one to five threads, it was
62 to 78 ms per run. The real client has hundreds of threads, and no figure
has been measured for it.

## Why threads are checked

A thread suspended between two instructions resumes at that spot. If the
spot is inside bytes that were just replaced, the thread continues into the
new code with part of the old instructions already done. For
`PeerData::allowsForwarding`, a thread stopped right after its `push rbx`
resumes into the new `ret`, which pops the saved `rbx` as a return address.
On the way back, restoring the original bytes does the same to a thread
stopped on the `ret` of the written stub.

Without the check, a stand-in with four threads calling the gates crashed
in three runs out of three, within two to eight apply-and-restore cycles.
With it, the same stand-in survived 39 to 45 cycles in each of eight runs,
and the check fired 11 to 17 times per run.

## Build

```
build.cmd
```

Builds `bin\ripwn.exe` with `clang-cl` 23.1.1 over the MSVC
14.51 headers and static CRT, linked by `lld-link`. Run it from an "x64
Native Tools Command Prompt for VS", or set `VCVARS64` to that prompt's
`vcvars64.bat`. The build is one source file and `patch_table.h`, and stops
on any warning (`/W4 /WX`).

`-fuse-ld=lld` is passed with a dash because that is the only form
`clang-cl` takes, and it is passed at all because a Git `link.exe` often
sits ahead of the MSVC linker on the `PATH`.

The source also compiles without warnings under MSVC `cl` 19.51
(`-W4 -WX`, compile step only) and MinGW `gcc` (`-Wall -Wextra -std=c11
-municode`). Neither of those was used for the binaries here.

## Checks

`scripts/verify_sites.py` re-derives the records from the binaries:

```
python scripts\verify_sites.py <analysed Telegram.exe> <vendor Telegram.exe> [--registry <dir>]
```

It reads `registry\*.json` — the same files the engine loads — and for each
build whose SHA-256 is a record it confirms the schema and the engine's
envelope (at most 8 sites, `orig` at most 128 bytes, `patch` at most 16 bytes
and no longer than `orig`, every signature inside `SizeOfImage`, set names from
`default`/`all`), the header stamps, the bytes at every site, the replacement
bytes the write-up names for the 7.3.3 sites, and that no base relocation
points inside a signature, which is what makes the bytes in a running process
the same as the bytes in the file. With `dumpbin` on the `PATH` it also checks
that each signature ends on an instruction boundary: a whole function ends in
`ret` at its last byte, a partial one stops where the next instruction begins.
A record that does not parse, declares another schema, or repeats an
`image_sha256` is reported as a failure.

**Records are validated where they are loaded.** `registry.c` reads schema 1
only: a record declaring anything else is rejected, never reinterpreted. A
record that cannot be read, does not parse, declares another schema, or repeats
an `image_sha256` is skipped with a `[WARN] registry:` line on stderr, and the
other records still load; the tool fails only when no usable record remains or
memory runs out. One bad file in `registry\` no longer disables every build —
and it no longer stops the run either, so read the warnings.

## Tests

```
python tests\run_tests.py <analysed Telegram.exe> <vendor Telegram.exe>
python tests\cli\scenarios.py <analysed Telegram.exe> <vendor Telegram.exe>
```

`run_tests.py` builds the patcher and five stand-ins, then runs every engine
check. Nothing in the suite touches a real Telegram process. Its assertions
name the stream they read: results on stdout, errors/warnings on stderr (the
Matrix Vector output contract); the strings and exit codes are the tool's own.

`cli_scenarios.py` validates the presentation layer with ten scenarios: the
spec's five (normal execution, execution failure, help, colorless, redirected)
split so the console and piped halves run independently, plus `--ascii`,
`--font` and a forced-colour run. Console cases use the ConPTY harness
(`work/conpty_run.py`, `run_conpty`), piped cases use pipes. **All ten pass**
on 2026-12-18.

Two things that kept the colour scenarios red for two days, both worth
remembering:

- **The session's own `NO_COLOR=1` was inherited by every child.** The tool
  was right to print plain text; the tests were wrong to assume colour. Every
  run now passes an environment without `NO_COLOR`.
- **ConPTY re-encodes the tool's `ESC[0m` as `ESC[m`** and splits a combined
  weight+colour SGR back apart, so byte-level colour assertions belong on a
  pipe, not on a console. The forced-colour scenario asserts
  `ESC[1;38;2;120;230;163m` in the bytes and a final `ESC[0m` through a pipe.

A scenario that needs colour skips — with the reason, never silently — when
the tool reports that the console refused `ENABLE_VIRTUAL_TERMINAL_PROCESSING`.

A stand-in is a small program called `Telegram.exe` with a large
executable section. `tests/fixtures/make_dummy.py` copies the genuine gate
functions out of a real `Telegram.exe` into it at their real RVAs and
stamps its PE header with that build's `TimeDateStamp` and `SizeOfImage`.
The patcher sees the bytes it would see in the real process.

| Test | What it establishes |
|---|---|
| `verify_sites.py` accepts the registry | every site of both 7.3.3 records is re-derived from the binaries: stamps, bytes, relocations, instruction boundaries |
| `verify_sites.py` rejects broken records | a wrong byte, a replacement the write-up does not name, another schema, a patch longer than `orig`, and — with `dumpbin` on the `PATH` — a signature that stops mid-instruction |
| analysed build lifecycle | default apply, a second apply doing nothing, `--check`, `--all`, `--restore`; every step read back |
| vendor build lifecycle | the same for the vendor's two sites |
| the file is not touched | the stand-in's SHA-256 is the same while every site is patched, and again after a process that was left patched has exited |
| threads inside a gate | 40-odd apply-and-restore cycles under four threads that call the gates without pausing; no crash, and the check from step 5 fires |
| tampered gate | one wrong byte inside a gate: every mode refuses, and the other gates are untouched afterwards |
| wrong header stamps | `--force` refuses a `TimeDateStamp` no build has |
| unknown image | without `--force`, an image whose hash is not known is refused |
| no `--pid` | with several `Telegram.exe` it lists them and asks. The other branch, where it uses the only one, was not reached: the real client was running too |
| errors | a dead pid is a system error, bad arguments are usage errors |

Five complete runs passed every test on Windows 10.0.19045.6456. The logs
`run_tests_1.log` to `run_tests_3.log` are three consecutive runs of one
build; `run_tests_final.log` is a run of the source as it stands, which
differs from that build only in the wording of its output.
`run_tests_branding.log` is a run of the branding build, taken before
`verify_sites.py` was ported to the registry: every engine test passes there
and the two `verify_sites` tests fail. `cli_scenarios_1.log` records the five
presentation scenarios passing.

`run_tests_registry.log` is the 2026-12-16 run of the ported verifier and the
hardened loader: all 13 tests pass, the two verifier tests included. The
loader was also exercised by hand against a directory holding one good record,
one declaring schema 2, one that does not parse and one duplicate: it loaded
the good record, warned once per skipped file on stderr, and exited 0; with
only the bad records left it failed with `no usable registry records` and
exit 2.

Each run creates `tests/build`, about 270 MB of stand-ins. It is rebuilt
on every run and can be deleted. It was deleted after the last run
recorded here.

## Live run, 2026-12-16

One early apply against a running vendor 7.5.3 x64 client. Status
`unverified` at the time: a single run, no second method. The 7.5.3 record
in `registry/` was promoted to `sites_approved` from that run; a `--check`
upgrade to `verified` has not been recorded yet (the operator's install
auto-updated to 7.5.4 before a second 7.5.3 live check ran).

| Field | Value |
|---|---|
| Record | `registry/fce5bf72….json` — Telegram Desktop 7.5.3 x64, vendor Release, signed |
| Mode | apply, default set — 4 of 4 sites |
| Freeze | 283 threads suspended for 78 ms |
| Read-back | all 4 selected sites patched |

The four sites are the record's `default` set:
`OverlayWidget::hasCopyMediaRestriction` (`0x02C30ED0`, `32C0C3`),
`PeerData::allowsForwarding` (`0x01977260`, `B001C3`),
`HistoryItem::forbidsSaving` (`0x0237B8F0`, `32C0C3`) and
`OverlayWidget::applyScreenshotProtection` (`0x02C28E52`, `9090`). The
fifth site, `OverlayWidget::showCopyMediaRestriction` (`0x02C30FF0`), is
`--all` only and was not exercised.

What the run does not establish: the `--all` site, `--restore` against a live
client, a second apply. For the strongest evidence a single live check
produces, see the 7.5.4 section below — a `--check` run with the sha256,
in-memory bytes and read-back state all matching the record.

## Verified 7.5.4, 2026-12-25

The 7.5.4 record was upgraded from `sites_approved` to **`verified`** by live
`--check` against two independent live processes, both reporting
`5/5 original` and `nothing was written`:

| PID | Image | Base | SizeOfImage | sha256 | Result |
|---|---|---|---|---|---|
| 29608 | `Telegram_7.5.4.exe` (fresh launch into a throwaway `-workdir`) | `0x7FF6BBCA0000` | `0x10644000` | `0ac56ab0…03bd` | 5/5 `original` |
| 27380 | `Telegram.exe` (an install auto-updated from 7.5.3 to 7.5.4) | `0x7FF6D3860000` | `0x10644000` | `0ac56ab0…03bd` | 5/5 `original` |

Same binary identity at two ASLR bases, two filesystem paths, two workdirs,
two PIDs — the strongest evidence `--check` produces short of running a
real apply. `ReadProcessMemory` returned the record's `orig` byte-for-byte at
every one of the five sites. The record's `verified` block in the JSON cites
both runs; raw console captures from the verification are not shipped in
the public tree (release notes carry the summary instead), and the launcher
that sidesteps the single-instance mutex is reproduced in the
[Reproducing the verification](#reproducing-the-verification) section below.

**Any live install auto-updates.** The same `Telegram.exe` that was 7.5.3
for the 2026-12-16 live apply was 7.5.4 by 2026-12-25 — same filesystem
path, new sha256. Trust the `--check` sha256 line, never the folder name.

## Reproducing the verification

A live `--check` against a running Telegram process is the strongest
offline evidence `--check` produces. To spin up a throwaway instance
that does not collide with an operator's own install:

```powershell
param([string]$Exe, [string]$Workdir)
New-Item -ItemType Directory -Force -Path $Workdir | Out-Null
$p = Start-Process -FilePath $Exe -ArgumentList '-workdir', $Workdir `
    -PassThru -WindowStyle Minimized
Start-Sleep -Seconds 6
Get-Process -Id $p.Id | Select-Object Id, ProcessName, Path, StartTime
Write-Host ('PID=' + $p.Id)
```

Then:

```
ripwn --tg --check --all --pid <PID>
```

A clean run prints `original` for every site and ends with
`[ OK ]  checked N sites; nothing was written.`. Tear down:
`Stop-Process -Id <PID> -Force; Remove-Item -Recurse -Force <Workdir>`.

## Limits

- **Forwarding is not restored.** The write-up shows that the server
  answers `messages.forwardMessages` from a restricted channel with
  `400 CHAT_FORWARDS_RESTRICTED`, and that a patched client shows nothing
  when that happens. The patch only removes the client's own check.
- **It does not persist.** Restarting Telegram, or letting it update,
  brings the original code back. Run the tool again.
- **It is tied to the recorded images.** An image with no record is
  refused; `--force` keys on `TimeDateStamp` and `SizeOfImage` instead, and
  the site bytes still have to match. New builds need their addresses
  recovered first.
- **Live runs are few.** The four default sites of the vendor 7.5.3 build
  were applied once in a running client (see
  [Live run](#live-run-2026-12-16)). On 7.3.3, the only site ever run live
  is `ChannelData::allowsForwarding`, in the write-up's debugger session;
  the other sites were read from the files and exercised only in stand-ins.
- **Not tried:** copy, drag out, quick save and text selection, basic
  groups, private chats, and stories.
- **Not exercised here:** the access-denied path when Telegram runs at a
  higher integrity level than the tool, and a write failing part way.
  Both are handled in the code and neither could be triggered in the
  session that wrote it.

## Detection notes

No sensor was run. Everything in this section is what the tool does, plus
one measurement from a stand-in, and none of it is a statement about what
an EDR reports.

The patcher's own process performs, against `Telegram.exe`:

- `OpenProcess` with `0x438`: `PROCESS_QUERY_INFORMATION | PROCESS_VM_READ |
  PROCESS_VM_WRITE | PROCESS_VM_OPERATION`. `--check` asks for `0x410`.
- `VirtualProtectEx` to `PAGE_EXECUTE_READWRITE` on the pages that hold the
  gates, and back to what they were.
- `WriteProcessMemory` into those pages.
- `OpenThread`, `SuspendThread`, `GetThreadContext` and `ResumeThread` on
  every thread of the target.

These are the usual signs of one process altering another. Sysmon's
ProcessAccess event (ID 10) records the access mask when its rule covers
it.

In the target, measured on a stand-in: the page that held a gate keeps its
`PAGE_EXECUTE_READ` protection and stays `MEM_IMAGE` before the patch,
after it and after a restore. A scan that looks at page protections sees
nothing unusual. A scan that compares the module's code with the file on
disk sees the replaced bytes. The file itself is unchanged.

## Notes on the write-up

These came up while deriving the table. The write-up has not been edited.

- The gate reads the channel flags at `[rcx+1E8h]`. Section 4.3 and the
  debugger session show this. The prose in the conclusion, in section 5 and
  in Appendix B gives `ChannelData+0x488`, and Appendix A gives `+0x488`
  for `PeerData::isBroadcast` with a `[guess]` tag. The function the
  write-up names `isBroadcast`, at `0x16C548C`, reads
  `mov eax,[rax+1E8h]; shr rax,0Ah`, so it uses the same word at `+0x1E8`.
- `UserData::allowsForwarding` is 24 bytes. Its `ret` is at `0x17E4F83` and
  the next getter begins at `0x17E4F84` with no padding between them.

## Files

| Path | What it is |
|---|---|
| `tg_noforwards_patch.c` | the tool, including the Matrix Vector presentation layer |
| `patch_table.h` | type definitions for a parsed build record (data lives in `registry/`) |
| `registry.c` / `registry.h` | load the JSON build records at runtime |
| `registry\*.json` | the four build records, their sites and their bytes |
| `scripts\build.cmd` | the build |
| `bin\ripwn.exe` | the built toolkit binary (`--tg` selects this subtool) |
| `scripts\verify_sites.py` | re-derives the records from the binaries, reading `registry\telegram\*.json` |
| `tests\fixtures\dummy_target.c` | the stand-in |
| `tests\fixtures\make_dummy.py` | plants genuine gate functions into a stand-in |
| `tests\fixtures\build_tests.cmd` | builds the stand-ins |
| `tests\run_tests.py` | the engine test suite |
| `tests\cli\scenarios.py` | the ten presentation scenarios (spec success metric) |
| `work\hammer.py` | apply-and-restore cycles against one stand-in; used to compare the build with and without the thread check |
| `work\conpty_run.py` | runs a command under a pseudo-console (`run_conpty`), to exercise console output without opening a window |
| `work\probe_live.ps1` | lists the running `Telegram.exe` processes and reads nothing else |
| `work\run_tests_*.log` | engine test logs |
| `work\cli_scenarios_1.log` | presentation scenario log |
| `hashes.txt` | hashes of the inputs and the tool |
