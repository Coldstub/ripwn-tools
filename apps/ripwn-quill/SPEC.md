# ripwn-quill — design spec v0.1 (draft)

Status: implemented as v0.1.0 — the contract below is what the client
speaks; the rows marked not-yet-run in `README.md` stay open.
Location: `projects/ripwn-quill/`, tagged `tool/ripwn-quill-v0.1.0` (promoted
from `lab/20261229-ripwn-quill/` after the version ran and was recorded).
Brand: ripwned · Author: Crystub · family `ripwn-*`.

## 1. What it is

A terminal operator console for the loveletter team server, built for two
audiences from one binary:

- **agents** — one-shot invocations, deterministic exit codes, `--json` replies,
  never a prompt when stdin is not a TTY.
- **teammates** — an interactive console with prompt, banner and colour.

The gap it closes is recorded in the lab: under the installed systemd unit the
server has `stdin = /dev/null`, the stdin REPL dies on EOF, and a command queued
at start lands on zero sessions — so an installed box can be proven to
handshake → register → poll, but not tasked.

## 2. Non-goals

- Not a mesh, not a second C2 framework. The implant stays small C on the v3
  plane; the beacon wire is untouched.
- No GUI. Terminal in everything.
- No new authentication *inside* the protocol until open question 2 is settled;
  reachability is the gate.
- Not a rewrite of the server's operator grammar — it speaks it.

## 3. Transport — one protocol, three carriers

| Carrier | Where | Gate |
|---|---|---|
| unix socket | VPS default, `/run/loveletter/control.sock` | filesystem mode `0660`, `root:loveletter` |
| loopback TCP | bench (this host's Python has no `AF_UNIX`) and boxes without it | bind refuses a non-loopback address |
| SSH-forwarded unix socket | remote operators (`ssh -L`) | the tool never speaks to a public port |

The server end is part of this project: a reference adapter plus the integration
commit into `labs/loveletter/tools/c2_server.py`. The console never stops the
server; `quit` closes the client side only.

## 4. Wire contract — `LLR1`

- Request: one UTF-8 line, max 8 KiB, `\n` terminated. Many per connection.
- Response: `LLR1 <ok|err> <nbytes>\n` followed by exactly `nbytes` of UTF-8
  payload.
- Rationale: length-prefixed, so no payload content — task text included — can
  desync the client. A sentinel line can.
- Idle: the server drops a connection after `--control-idle` (default 900 s).
- Failure modes: over-long or unterminated line → `err` then close; non-UTF-8 →
  `err` then close; unknown verb → `err` carrying `[-] unknown command '<verb>'`;
  an exception inside a command is answered as `err` and **never** kills the
  server.
- Every command is journalled server-side (`control_open`, `control_cmd`,
  `control_close` in `events.jsonl`) so an operator action is evidence, not
  scrollback.

## 5. Verb grammar

Shared verbatim with the server's stdin REPL and `--command`, through one
dispatcher — the property the `--command` fix established (`795ae9c`):

```
sessions | task <sid|all> <text> | result <sid|all> | status | events [n] | log | help | quit
```

New verbs, both read-only:

- `status` — sessions / unregistered / queued counts, admission mode, outbox,
  events path, control endpoint.
- `events [n]` — tail of `events.jsonl`, default 10, capped at 200.

## 6. Agent contract

- One-shot: `ripwn-quill [--socket PATH | --tcp HOST:PORT] <verb...>`.
- Exit codes: `0` ok, `1` usage, `2` transport, `3` the server answered `err`.
- `--json`: exactly one object per reply — `{"status":"ok","lines":[…]}`.
- `--timeout SEC`; no interactive prompt unless stdin is a TTY.
- Deterministic ordering: sessions by `sid`, events in file order.

## 7. Presentation — Matrix Vector contract v1.0

Reuse the frozen palette as-is (`BRAND`, `TEXT`, `MUTED`, `SUCCESS`, `INFO`,
`WARNING`, `ERROR`, `VALUE`, `PATH`, `ACTION`, `BORDER`). No new colours, no
background override.

- Banner by context: A (figlet + NFO block) interactive on a console; B compact
  for a one-shot on a console; C minimal once stdout is redirected or piped.
- Semantic colour only; levels `[INFO] [ OK ] [WARN] [FAIL]`.
- Streams: stdout = results, stderr = diagnostics. Progress never on stdout.
- `--color=auto|always|never`; `NO_COLOR` honoured when non-empty; `--ascii`
  with the same per-font fallback rules.
- **Freeze interaction.** The contract says a shared theme library is not
  extracted "until a second tool creates real reuse". This tool is that second
  tool, so extraction is now a live option — an operator decision, not a silent
  refactor of the frozen `ripwn-patch`.

## 8. What RaccoonsDen contributes — and what it does not

Taken, as design input only:

- the admission/cover split (gatekeeper vs cover site) as a **checklist for the
  receiver**, not as code;
- the fallback-lane catalogue as a lane inventory;
- the verification honesty: their README states outright what has never run. The
  console's own ledger carries the same three tags the lab uses —
  `bench-verified` / `code-read` / `not-yet-run`.

Not taken: the libp2p mesh, Yggdrasil/Ratatoskr, the PSK-derived knock (our
admission stays asymmetric), the Go/Rust stack.

## 9. Verification plan

- Bench: a Python harness drives the built binary over loopback TCP against a
  real `c2_server.py` — v3 handshake + register, then `sessions`, `task`,
  poll → decrypted `T_TASK` frame, `result` round trip, the `err` paths, and
  "server survives `quit`".
- Console scenarios through ConPTY (`knowledge/systems/conpty-child-stdio.md`)
  for banner and colour; piped scenarios for byte-level colour assertions.
- VPS rows stay `not-yet-run` until the gate window.

## 10. Open questions

1. **Server end** — resolved 2026-12-29: the endpoint lives inside
   `c2_server.py` (`--control` / `--control-tcp`, commit `ac19da2` in the lab
   repo), so one process and one lock. The adapter option is dropped.
2. **Auth** — is reachability enough, or does the console sign each command
   (P-256 over the line, mirroring the admission design) so an operator key can
   be revoked per engagement?
3. **Multi-operator** — two teammates tasking one session: last-write-wins on
   the queue, or per-operator attribution in `events.jsonl`?
4. **Theme library** — extract now that a second tool exists, or keep the
   presentation local until a third?
