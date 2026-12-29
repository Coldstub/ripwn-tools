# ripwn-quill

Loveletter operator console — standalone binary in the ripwn family. Speaks
the `LLR1` control contract (see [SPEC.md](SPEC.md) §4) over a unix socket
or loopback TCP. One-shot for agents, interactive for teammates. Shares the
install directory and brand with `ripwn.exe`; shares no code.

- User reference: [`../../docs/tools/quill.md`](../../docs/tools/quill.md)
- Design spec: [`SPEC.md`](SPEC.md)
- Version: `v0.1.0`

## Build

From an **x64 Native Tools Command Prompt for VS 2022** at the repo root:

```
apps\ripwn-quill\build.cmd
```

Successful build is **exit 0, no output**: clang-cl `/W4 /WX /O2 /MT /TC
/std:c11`, linked by `lld-link`, winsock via `ws2_32.lib`. Output lands at
`bin\ripwn-quill.exe`, next to `bin\ripwn.exe`.

From any shell (git-bash, CI, nested) set `VCVARS64`:

```
set "VCVARS64=D:\<vs install>\VC\Auxiliary\Build\vcvars64.bat"
apps\ripwn-quill\build.cmd
```

Pass a directory to override the output location:

```
apps\ripwn-quill\build.cmd apps\ripwn-quill\build
```

## Tests

```
python apps\ripwn-quill\tests\quill_scenarios.py bin\ripwn-quill.exe
```

23 scenarios against a stdlib `LLR1` stub: framing, piped-is-plain, forced
colour, `--json`, the `err` path, the transport path, batch stdin, wire
fidelity, `quit` closes the client. Negative control: `QUILL_TEST_BREAK=1`
flips one expectation to a wrong value; the harness must then exit
non-zero (a harness that cannot fail proves nothing).

## Status

**Unverified** (bench only, one engineer). The client has run against an
`LLR1` stub and against a live `c2_server.py` control endpoint on loopback;
nothing has run on the VPS.

## Why sibling, not subtool

`--tg` and `ripwn-quill` share a brand, an author stamp, an install dir
and a presentation contract (Matrix Vector CLI v1.0). They share no code:
`--tg` is a Windows-only process-memory patcher with no network; quill is
a POSIX-primary C2 client with no process-memory primitives. Honest
independence sits better than a shim dispatcher that would ossify
coupling that does not exist. See
[`../../docs/architecture.md`](../../docs/architecture.md) for the full
rationale.
