# ripwn-quill

**v0.1.0** · Loveletter operator console · Written by Crystub · Published by
ripwned · <https://ripwned.rip>

Terminal operator console for the loveletter team server, built for two
audiences from one binary:

- **Agents** — one-shot invocations with deterministic exit codes, `--json`
  replies, no prompt when stdin is not a TTY.
- **Teammates** — an interactive console with a prompt, banner and colour.

`ripwn-quill` is a sibling binary of `ripwn.exe`, not a `ripwn --<tag>`
subtool: it is invoked by its own name. It ships in the same install
directory, shares the brand and the Matrix Vector CLI presentation contract,
and shares no code with `ripwn.exe`. See
[`architecture.md`](../architecture.md) for the full rationale.

Status: **unverified** — bench-verified only, one engineer. The client has
been run against an `LLR1` stub and against a live `c2_server.py` control
endpoint over loopback TCP; nothing has run on a VPS.

## Install

Shipped alongside `ripwn.exe` in the same `bin/` directory. The repo's
`install.ps1` places both on PATH in the same step:

```powershell
iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex
```

After install (or after opening a new shell so PATH takes effect):

```
ripwn-quill --version
ripwn-quill --help
```

The design spec is at
[`apps/ripwn-quill/SPEC.md`](../../apps/ripwn-quill/SPEC.md); this page is
the user-facing reference.

## Usage

```
ripwn-quill [options] [<verb>...]

  --socket PATH         control socket (POSIX; default /run/loveletter/control.sock)
  --tcp HOST:PORT       loopback control endpoint (refuses non-loopback)
  --timeout SEC         send/receive timeout (default 10)
  --color=MODE          auto | always | never (NO_COLOR honoured)
  --no-color            same as --color=never
  --ascii               ASCII glyphs instead of box drawing
  --json                one object per reply, never colour
  -h, --help            usage text
  --version             version line

verbs: sessions | task <sid|all> <text> | result <sid|all> |
       status | events [n] | log | help | quit
```

**Agent, one-shot:**

```
ripwn-quill --tcp 127.0.0.1:9444 sessions
ripwn-quill --tcp 127.0.0.1:9444 --json status
ripwn-quill --tcp 127.0.0.1:9444 task 1 beacon-ping
```

**Teammate, interactive (POSIX, unix socket default):**

```
ripwn-quill --socket /run/loveletter/control.sock
quill> sessions
quill> status
quill> quit
```

**Over SSH (operator at home, server in a lab):**

```
ssh -L 9444:/run/loveletter/control.sock operator@lab
ripwn-quill --tcp 127.0.0.1:9444 status
```

### Exit codes

| Code | Meaning |
|---|---|
| `0` | ok — every reply was `LLR1 ok …` |
| `1` | usage — bad flag, bad argument, bad verb grammar |
| `2` | transport — connect failed, read timed out, framing broke |
| `3` | the server answered `LLR1 err …` on at least one request |

### Transport

| Carrier | Where | Gate |
|---|---|---|
| unix socket | VPS default, `/run/loveletter/control.sock` | filesystem mode `0660`, `root:loveletter` |
| loopback TCP | bench and boxes without `AF_UNIX` | bind refuses a non-loopback address (`127.0.0.1`, `::1`, `localhost`) |
| SSH-forwarded unix socket | remote operators (`ssh -L`) | the tool never speaks to a public port |

The Windows build of `ripwn-quill.exe` carries the TCP carrier only; the
POSIX source branch (`apps/ripwn-quill/src/quill.c`, `#ifdef _WIN32 ... #else`)
also builds the unix-socket carrier on Linux. The Windows build refuses
`--socket` with a transport error.

### Wire contract — `LLR1`

- Request: one UTF-8 line, max 8 KiB, `\n` terminated. Many per connection.
- Response: `LLR1 <ok|err> <nbytes>\n` followed by exactly `nbytes` bytes of
  UTF-8 payload.
- Rationale: length-prefixed so no payload content — task text included —
  can desync the client.
- Idle: the server drops a connection after `--control-idle` (default
  900 s).
- Failure modes: over-long or unterminated line → `err` then close;
  non-UTF-8 → `err` then close; unknown verb → `err` carrying
  `[-] unknown command '<verb>'`; an exception inside a command is
  answered as `err` and **never** kills the server.
- Every command is journalled server-side (`control_open`, `control_cmd`,
  `control_close` in `events.jsonl`) so an operator action is evidence,
  not scrollback.

Full wire detail in [`apps/ripwn-quill/SPEC.md`](../../apps/ripwn-quill/SPEC.md).

## Presentation

Matrix Vector CLI v1.0 — same palette and per-handle discipline as
`ripwn --tg`, reimplemented locally in `quill.c` on purpose (no shared
theme library is extracted until a third sibling creates real reuse).

- **Per-handle colour.** `--color=auto` (default) is off per handle for
  non-TTY output; `--color=always` paints at the print point and the
  stripped text still equals the payload; `--color=never` / `--no-color`
  / `NO_COLOR` (non-empty) disables.
- **`--json` is sacred.** `--json` emits exactly one object per reply
  (`{"status":"ok|err","lines":[…]}`), never a banner, never colour.
  A piped `--json` stream is byte-identical to what the server sent plus
  the JSON framing.
- **Stream split.** Replies on stdout; banner, diagnostics and `err`
  payloads on stderr. Progress never on stdout.
- **Banner by context.** Interactive-on-console gets the figlet + NFO
  block; one-shot-on-console gets a compact banner; stdout-redirected
  gets a minimal one-line banner on stderr.
- **Semantic levels.** `[INFO] [ OK ] [WARN] [FAIL]`; the displayed state
  always matches the runtime state.

## Tests

```
python apps\ripwn-quill\tests\quill_scenarios.py bin\ripwn-quill.exe
```

23 scenarios against a stdlib `LLR1` stub (no real server needed):
framing, piped-is-plain, `--color=always` through a pipe, `--json`,
the `err` path, the transport path, batch stdin, wire fidelity,
`quit` closes the client. Negative control: `QUILL_TEST_BREAK=1` flips
one expectation to a wrong value; the harness must then exit non-zero
with 1 failure. A harness that cannot fail proves nothing.

The harness runs in CI through
[`.github/workflows/ci.yml`](../../.github/workflows/ci.yml); the same
command runs locally once `bin\ripwn-quill.exe` is built.

## Build

```
apps\ripwn-quill\build.cmd
```

From an **x64 Native Tools Command Prompt for VS 2022** at the repo root;
from any other shell, set `VCVARS64` to the path of that prompt's
`vcvars64.bat`. Successful build is **exit 0, no output**: clang-cl
`/W4 /WX /O2 /MT /TC /std:c11`, linked by `lld-link`, winsock via
`ws2_32.lib`. Output lands at `bin\ripwn-quill.exe` next to
`bin\ripwn.exe`.

## What this tool does not do

- **Not a mesh, not a second C2 framework.** The implant stays small C
  on the loveletter wire; the beacon side is untouched.
- **No GUI.** Terminal in everything.
- **Not a rewrite of the server's operator grammar.** The client speaks
  the same grammar the server's stdin REPL and `--command` speak, through
  one dispatcher server-side.
- **No new in-protocol authentication yet.** `LLR1` v0.1 relies on the
  reachability gate (unix-socket permissions, loopback-only TCP,
  SSH-forwarded unix socket). A per-command signature is on the open-
  questions list in [`SPEC.md`](../../apps/ripwn-quill/SPEC.md) §10.

## Known gaps

- **Not run against a VPS.** The release binary has only been exercised
  on the bench. The `not-yet-run` rows in
  [`apps/ripwn-quill/README.md`](../../apps/ripwn-quill/README.md) stay
  open until it is.
- **No `--help` for individual verbs.** `help` over the wire returns the
  server's own grammar page; the client's `--help` lists its flags and
  the verb grammar in one block.
- **No ConPTY banner/colour scenarios.** The scenarios harness covers
  piped behaviour; the ConPTY rows are blocked on wiring the
  `knowledge/systems/conpty-child-stdio.md` harness.

## See also

- [`architecture.md`](../architecture.md) — why `ripwn-quill` is a sibling
  binary and not a `--<tag>` subtool
- [`apps/ripwn-quill/SPEC.md`](../../apps/ripwn-quill/SPEC.md) — design
  spec v0.1 (wire contract, grammar, open questions)
- [`tools/telegram.md`](telegram.md) — reference for the `ripwn --tg`
  sibling in the main CLI
