#!/usr/bin/env python3
"""ripwn-quill bench harness - drives the built console against an LLR1 stub.

Purpose : prove the client end of the LLR1 contract on the bench, without the
          lab server: framing, plain-when-piped, colour when forced, --json,
          the err path, the transport path, batch stdin, wire fidelity and
          "quit closes the client, the server survives".
Usage   : python tests/quill_scenarios.py [path-to-ripwn-quill.exe]
Inputs  : the built binary (default build/ripwn-quill.exe next to this file).
Outputs : [PASS]/[FAIL] lines; exit 0 = every scenario passed.
Case ID : reusable (lab draft 20261229-ripwn-quill)
Tools   : Python 3.11+ (stdlib only).

QUILL_TEST_BREAK=1 flips one expectation to a wrong value: the harness must
then FAIL and exit non-zero. A harness that cannot fail proves nothing.
"""
from __future__ import annotations

import json
import os
import re
import socket
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "ripwn-quill.exe")
BREAK = os.environ.get("QUILL_TEST_BREAK", "") != ""
ANSI = re.compile(rb"\x1b\[[0-9;]*m")

MAX_LINE = 8192
STATUS = (
    "[=] sessions=0 unregistered=0 queued=0\n"
    "[=] admission=on outbox=/srv/outbox\n"
    "[=] events=/var/lib/loveletter/events.jsonl control=/run/loveletter/control.sock\n"
)


class Stub:
    """Minimal LLR1 server: one reply per request line, framed by length."""

    def __init__(self) -> None:
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.closed = 0
        self.thread = threading.Thread(target=self._accept, daemon=True)
        self.thread.start()

    def _accept(self) -> None:
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn: socket.socket) -> None:
        reader = conn.makefile("rb")
        try:
            while True:
                raw = reader.readline(MAX_LINE + 1)
                if not raw:
                    break
                line = raw.decode("utf-8", "replace").rstrip("\r\n")
                status, payload, close = self.respond(line)
                body = payload.encode("utf-8")
                conn.sendall(f"LLR1 {status} {len(body)}\n".encode("ascii") + body)
                if close:
                    break
        except OSError:
            pass
        finally:
            self.closed += 1
            try:
                conn.close()
            except OSError:
                pass

    @staticmethod
    def respond(line: str) -> tuple[str, str, bool]:
        if line.startswith("echo "):
            return "ok", line[5:] + "\n", False
        verb = line.split(" ", 1)[0].lower()
        if verb == "sessions":
            return "ok", "[] no sessions\n", False
        if verb == "status":
            return "ok", STATUS, False
        if verb == "task":
            return "ok", "[+] queued for 1 session(s): 'ping'\n", False
        if verb == "log":
            return "ok", "[=] events: /var/lib/loveletter/events.jsonl\n", False
        if verb == "big":
            return "ok", "".join(f"[=] line {i}\n" for i in range(200)), False
        if verb in ("quit", "exit"):
            return "ok", "", True
        return "err", f"[-] unknown command '{verb}'\n", False


def run(args: list[str], stdin: bytes = b"") -> subprocess.CompletedProcess:
    return subprocess.run([EXE] + args, input=stdin, capture_output=True, timeout=30)


FAILURES: list[str] = []


def check(name: str, ok: bool, detail: str = "") -> None:
    if ok:
        print(f"[PASS] {name}")
    else:
        FAILURES.append(name)
        print(f"[FAIL] {name}{(' - ' + detail) if detail else ''}")


def main() -> int:
    if not os.path.exists(EXE):
        print(f"[FAIL] binary not found: {EXE}")
        return 1
    stub = Stub()
    tcp = ["--tcp", f"127.0.0.1:{stub.port}"]

    # 1 - plain when piped: results on stdout, byte-identical to the wire
    res = run(tcp + ["sessions"])
    expected = b"[] no sessions\n"
    if BREAK:
        expected = b"[] one session\n"
    check("one-shot piped stdout is the payload verbatim",
          res.stdout == expected and res.returncode == 0,
          f"stdout={res.stdout!r} exit={res.returncode}")
    check("piped stdout carries no escapes", ANSI.search(res.stdout) is None)
    check("banner is one plain line on stderr when piped",
          b"ripwn-quill v0.1.0" in res.stderr and ANSI.search(res.stderr) is None,
          f"stderr={res.stderr!r}")

    # 2 - forced colour paints at the print point and never rewrites the text
    res = run(tcp + ["--color=always", "sessions"])
    check("--color=always emits a truecolour SGR",
          b"\x1b[38;2;" in res.stdout, f"stdout={res.stdout!r}")
    check("colour output strips back to the payload",
          ANSI.sub(b"", res.stdout) == b"[] no sessions\n",
          f"stripped={ANSI.sub(b'', res.stdout)!r}")

    # 3 - status: key=value painting, values by type
    res = run(tcp + ["--color=always", "status"])
    stripped = ANSI.sub(b"", res.stdout)
    check("status payload survives colour", stripped == STATUS.encode(),
          f"stripped={stripped!r}")
    check("a path value carries the PATH token",
          b"\x1b[38;2;184;214;196m/srv/outbox" in res.stdout,
          f"stdout={res.stdout!r}")

    # 4 - --json: one object, no colour, parseable
    res = run(tcp + ["--json", "status"])
    try:
        obj = json.loads(res.stdout.decode())
        ok = obj["status"] == "ok" and obj["lines"][0].startswith("[=] sessions=")
    except Exception as exc:  # noqa: BLE001 - the harness reports, never raises
        obj, ok = {}, False
        print(f"       json error: {exc}")
    check("--json emits one parseable object", ok and res.returncode == 0,
          f"stdout={res.stdout!r}")
    check("--json emits no colour and no banner",
          ANSI.search(res.stdout) is None and b"ripwn-quill" not in res.stderr,
          f"stderr={res.stderr!r}")

    # 5 - the err path: exit 3, payload on stderr, stdout clean
    res = run(tcp + ["bogus"])
    check("unknown verb exits 3", res.returncode == 3, f"exit={res.returncode}")
    check("err payload goes to stderr", b"unknown command 'bogus'" in res.stderr
          and res.stdout == b"", f"stdout={res.stdout!r} stderr={res.stderr!r}")

    # 6 - err under --json still returns the object, and still exits 3
    res = run(tcp + ["--json", "bogus"])
    try:
        obj = json.loads(res.stdout.decode())
        ok = obj["status"] == "err" and "unknown command" in obj["lines"][0]
    except Exception as exc:  # noqa: BLE001
        ok = False
        print(f"       json error: {exc}")
    check("--json err object + exit 3", ok and res.returncode == 3,
          f"exit={res.returncode} stdout={res.stdout!r}")

    # 7 - transport failure: a closed port is exit 2
    dead = socket.socket()
    dead.bind(("127.0.0.1", 0))
    dead_port = dead.getsockname()[1]
    dead.close()
    res = run(["--tcp", f"127.0.0.1:{dead_port}", "sessions"])
    check("connect failure exits 2", res.returncode == 2, f"exit={res.returncode}")

    # 8 - usage failures are exit 1
    res = run(["--tcp", "8.8.8.8:1", "sessions"])
    check("non-loopback --tcp is refused with exit 1",
          res.returncode == 1 and b"non-loopback" in res.stderr,
          f"exit={res.returncode} stderr={res.stderr!r}")
    res = run(["--nonsense"])
    check("unknown option exits 1", res.returncode == 1, f"exit={res.returncode}")
    res = run(["--color=purple", "sessions"])
    check("bad --color value exits 1", res.returncode == 1, f"exit={res.returncode}")

    # 9 - batch stdin: every line answered, no prompt
    res = run(tcp, stdin=b"sessions\nstatus\n")
    check("batch stdin answers every line",
          b"[] no sessions\n" in res.stdout and b"admission=on" in res.stdout
          and b"quill>" not in res.stdout and res.returncode == 0,
          f"stdout={res.stdout!r} exit={res.returncode}")

    # 10 - wire fidelity: an escape in the payload is data, never re-encoded
    payload = "[+] fake \x1b[31mred"
    res = run(tcp + ["echo", payload])
    check("payload bytes pass through unchanged",
          res.stdout.decode("utf-8") == payload + "\n", f"stdout={res.stdout!r}")

    # 11 - a 200-line payload frames correctly
    res = run(tcp + ["big"])
    check("large payload frames correctly",
          res.stdout.count(b"\n") == 200 and res.returncode == 0,
          f"lines={res.stdout.count(b'\\n')} exit={res.returncode}")

    # 12 - quit closes the client only: the stub still serves afterwards
    res = run(tcp + ["quit"])
    check("quit exits 0", res.returncode == 0, f"exit={res.returncode}")
    res = run(tcp + ["sessions"])
    check("server survives a quit", res.returncode == 0
          and res.stdout == b"[] no sessions\n", f"exit={res.returncode}")

    # 13 - version and help
    res = run(["--version"])
    check("--version prints the version line",
          res.returncode == 0 and res.stdout.strip() == b"ripwn-quill v0.1.0",
          f"stdout={res.stdout!r}")
    res = run(["--help"])
    check("--help prints usage", res.returncode == 0 and b"usage:" in res.stdout,
          f"stdout={res.stdout[:80]!r}")

    print()
    if FAILURES:
        print(f"FAILED: {len(FAILURES)} scenario(s): {', '.join(FAILURES)}")
        return 1
    print("all quill scenarios passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
