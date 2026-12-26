"""Run the patcher's tests.

usage: python run_tests.py <analysed Telegram.exe> <vendor Telegram.exe>

Builds the patcher and the stand-in targets, then checks:

  - scripts/verify_sites.py accepts the registry against both binaries and
    rejects broken records
  - --hash on both binaries
  - the write path against a stand-in for each build: apply, apply again,
    check, restore, read-back, page protection put back, and four threads
    that are inside the gate while the patch lands
  - repeated apply and restore under those threads: a thread caught between
    two instructions of the bytes being changed is waited out, not resumed
    into them
  - refusals: unknown build, wrong header stamps, a tampered gate, a dead pid
  - usage errors, and the choice offered when several Telegram.exe run

Nothing here touches a real Telegram process. Exit code 0 when every test
passes, 1 otherwise.

Output contract (Matrix Vector CLI spec): normal results on stdout, errors,
warnings and diagnostics on stderr. Every assertion names the stream it
reads; the strings and exit codes it checks are the tool's own.
"""

import hashlib
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
from typing import Callable, Dict, List, Optional

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATCHER = os.path.join(ROOT, "bin", "ripwn.exe")
BUILD = os.path.join(ROOT, "tests", "fixtures", "build")
REGISTRY = os.path.join(ROOT, "registry", "telegram")

# a restricted fake peer, before any patch
RESTRICTED = {"chan": 0, "chat": 0, "user": 0, "peer": 0, "msg": 1}
# after --all
ALL_PATCHED = {"chan": 1, "chat": 1, "user": 1, "peer": 1, "msg": 0}
# after the default set on the analysed build: only the channel leaf is
# written, and the dispatcher reaches it for a channel
DEFAULT_ANALYSED = {"chan": 1, "chat": 0, "user": 0, "peer": 1, "msg": 1}
# after the default set on the vendor build: every peer type, in one function
DEFAULT_VENDOR = {"chan": 1, "chat": 1, "user": 1, "peer": 1, "msg": 1}

STATE = re.compile(r"^\s+(original|patched|UNEXPECTED|UNREADABLE)\s+base\+", re.M)


def run(args: List[str], timeout: float = 120) -> subprocess.CompletedProcess:
    return subprocess.run(args, capture_output=True, text=True, encoding="utf-8",
                          errors="replace", timeout=timeout)


def sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def states(report: str) -> List[str]:
    return STATE.findall(report)


def require(condition: bool, message: str, detail: str = "") -> None:
    if not condition:
        raise AssertionError(message + (("\n  " + detail.strip()) if detail else ""))


class StandIn:
    """One run of a stand-in target, read line by line while it lives."""

    def __init__(self, exe: str, *args: str) -> None:
        self.proc = subprocess.Popen([exe] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                     text=True, encoding="utf-8", errors="replace")
        self.lines: "queue.Queue[str]" = queue.Queue()
        self.seen: List[str] = []
        threading.Thread(target=self._pump, daemon=True).start()
        header = self.wait_for("pid=", 15)
        self.windows_pid = int(header.split()[0][len("pid="):])

    def _pump(self) -> None:
        assert self.proc.stdout is not None
        for line in self.proc.stdout:
            self.lines.put(line)
        self.lines.put("")

    def wait_for(self, prefix: str, timeout: float) -> str:
        seen: List[str] = []
        while True:
            try:
                line = self.lines.get(timeout=timeout)
            except queue.Empty:
                raise AssertionError("no line starting with %r within %s s" % (prefix, timeout))
            if line == "":
                raise AssertionError("the stand-in exited before %r" % prefix)
            seen.append(line)
            if line.startswith(prefix):
                self.seen.extend(seen)
                return line

    def stage(self, name: str) -> Dict[str, int]:
        line = self.wait_for("stage=%s " % name, 15)
        values = {}
        for field in line.split():
            key, _, value = field.partition("=")
            if key != "stage":
                values[key] = int(value, 16 if key in ("protect", "type") else 10)
        return values


def expect_stage(got: Dict[str, int], want: Dict[str, int], when: str) -> None:
    for key, value in want.items():
        require(got.get(key) == value, "%s: %s reads %r, expected %r" % (when, key, got.get(key), value))


def patch(*args: str) -> subprocess.CompletedProcess:
    # Toolkit gate: every invocation the engine tests exercise is a Telegram
    # subtool call, so --tg is prepended once here. Help/version tests that
    # bypass the gate are not exercised by run_tests.py (they live in
    # cli_scenarios.py), so unconditional prepend is safe.
    extended = list(args)
    if "--tg" not in extended:
        extended = ["--tg"] + extended
    return run([PATCHER] + extended)


# ---- builds ----

def build() -> None:
    # build.cmd lives in scripts/; build_tests.cmd in tests/fixtures/
    for script, args in ((os.path.join("scripts", "build.cmd"), []),
                         (os.path.join("tests", "fixtures", "build_tests.cmd"), [ANALYSED, VENDOR])):
        result = run(["cmd", "/c", os.path.join(ROOT, script)] + args, timeout=900)
        require(result.returncode == 0, "%s failed" % script, result.stdout + result.stderr)


# ---- the table against the binaries ----

def verifier_accepts() -> None:
    result = run(["python", os.path.join(ROOT, "scripts", "verify_sites.py"), ANALYSED, VENDOR], timeout=900)
    require(result.returncode == 0 and "every site matches its binary" in result.stdout,
            "verify_sites.py does not accept the registry", result.stdout)


def verifier_rejects() -> None:
    source = os.path.join(REGISTRY, sha256(ANALYSED) + ".json")
    require(os.path.exists(source), "no registry record for the analysed build", source)
    original = json.load(open(source, encoding="utf-8"))
    user_data = "8B91180200000FBAE21D72090FBAE21E7203B001C332C0C3"
    require(sum(1 for s in original["sites"] if s["orig"].upper() == user_data) == 1,
            "UserData signature not found once in the record")

    def flip_byte(record: dict) -> None:
        record["sites"][0]["orig"] = "8B81E801000048C1E815F6D02401C3"

    def wrong_patch(record: dict) -> None:
        for site in record["sites"]:
            if site["orig"].upper() == "8B412848C1E8112401C3":
                site["patch"] = "B001C3"

    def other_schema(record: dict) -> None:
        record["schema"] = 2

    def long_patch(record: dict) -> None:
        # 16 bytes over a 15-byte signature: inside the engine's 16-byte cap,
        # but longer than orig, which the loader refuses
        record["sites"][0]["patch"] = "B801000000C3" + "90" * 10

    def short_signature(record: dict) -> None:
        for site in record["sites"]:
            if site["orig"].upper() == user_data:
                site["orig"] = user_data[:44]

    cases = {
        "byte": (flip_byte, "bytes differ from the record"),
        "patch": (wrong_patch, "replacement is not the one the write-up names"),
        "schema": (other_schema, "unsupported schema"),
        "envelope": (long_patch, "patch is longer than orig"),
    }
    # the boundary check needs dumpbin; without it the truncated signature is
    # not detectable and the case would fail for the wrong reason
    if shutil.which("dumpbin"):
        cases["short"] = (short_signature, "signature stops mid-instruction")

    directories = []
    try:
        for name, (change, message) in cases.items():
            record = json.loads(json.dumps(original))
            change(record)
            require(record != original, "the %s mutation changed nothing" % name)
            directory = os.path.join(BUILD, "registry_%s" % name)
            os.makedirs(directory, exist_ok=True)
            directories.append(directory)
            with open(os.path.join(directory, os.path.basename(source)), "w", encoding="utf-8") as handle:
                json.dump(record, handle)
            result = run(["python", os.path.join(ROOT, "scripts", "verify_sites.py"), ANALYSED,
                          "--registry", directory], timeout=900)
            require(result.returncode == 3 and message in result.stdout,
                    "verify_sites.py let the %s record through or for the wrong reason" % name,
                    result.stdout)
    finally:
        # a failing case must not leave a broken record behind for the next run
        for directory in directories:
            shutil.rmtree(directory, ignore_errors=True)


# ---- --hash ----

def hash_names_both_builds() -> None:
    for path in (ANALYSED, VENDOR):
        digest = sha256(path)
        result = patch("--hash", path)
        require(result.returncode == 0 and ("sha256 " + digest) in result.stdout,
                "--hash on %s" % path, result.stdout + result.stderr)


def hash_refuses_stand_in() -> None:
    result = patch("--hash", os.path.join(BUILD, "Telegram.exe"))
    require(result.returncode == 3 and "not a known build" in result.stderr,
            "--hash did not refuse the stand-in", result.stdout + result.stderr)


# ---- the write path ----

def lifecycle_analysed() -> None:
    exe = os.path.join(BUILD, "Telegram.exe")
    digest = sha256(exe)
    target = StandIn(exe)
    try:
        before = target.stage("before")
        expect_stage(before, RESTRICTED, "before")
        pid = str(target.windows_pid)

        result = patch("--check", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["original"] * 5,
                "check before any patch", result.stdout)
        result = patch("--all", "--pid", pid)
        require(result.returncode == 3 and "not a known build" in result.stderr,
                "the file hash gate let an unknown image through", result.stdout + result.stderr)

        result = patch("--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 1 of 1 sites that needed it (1 selected)" in result.stdout,
                "default apply", result.stdout)
        result = patch("--force", "--pid", pid)
        require(result.returncode == 0 and "already patched" in result.stdout,
                "second default apply", result.stdout)
        result = patch("--check", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["patched"],
                "check of the default set", result.stdout)
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["patched"] + ["original"] * 4,
                "check of every site after the default set", result.stdout)

        mid = target.stage("mid")
        expect_stage(mid, DEFAULT_ANALYSED, "mid (default set)")

        result = patch("--all", "--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 4 of 4 sites that needed it (5 selected)" in result.stdout,
                "--all", result.stdout)
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["patched"] * 5,
                "check after --all", result.stdout)
        require(sha256(exe) == digest, "the file on disk changed while every site was patched")
        result = patch("--restore", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 5 of 5 sites that needed it (5 selected)" in result.stdout,
                "--restore", result.stdout)

        after = target.stage("after")
        expect_stage(after, RESTRICTED, "after (restored)")
        require(after["protect"] == before["protect"],
                "page protection was not put back: %X before, %X after" % (before["protect"], after["protect"]))
        require(mid["worker_allowed"] > before["worker_allowed"], "the worker never saw the patch")
        require(after["worker_restricted"] > mid["worker_restricted"], "the worker never saw the restore")
        require(target.proc.wait(timeout=20) == 0, "the stand-in did not exit cleanly")
        print("    page type before %X, after the first patch %X, restored %X; protection %X throughout"
              % (before["type"], mid["type"], after["type"], before["protect"]))
    finally:
        target.proc.kill()


def lifecycle_vendor() -> None:
    target = StandIn(os.path.join(BUILD, "Telegram_vendor.exe"))
    try:
        before = target.stage("before")
        expect_stage(before, RESTRICTED, "vendor before")
        pid = str(target.windows_pid)

        result = patch("--check", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["original"] * 2,
                "vendor check before any patch", result.stdout)
        result = patch("--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 1 of 1 sites that needed it (1 selected)" in result.stdout,
                "vendor default apply", result.stdout)

        mid = target.stage("mid")
        expect_stage(mid, DEFAULT_VENDOR, "vendor mid (default set)")

        result = patch("--all", "--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 1 of 1 sites that needed it (2 selected)" in result.stdout,
                "vendor --all", result.stdout)
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and states(result.stdout) == ["patched"] * 2,
                "vendor check after --all", result.stdout)
        result = patch("--restore", "--all", "--force", "--pid", pid)
        require(result.returncode == 0 and "wrote 2 of 2 sites that needed it (2 selected)" in result.stdout,
                "vendor restore", result.stdout)

        after = target.stage("after")
        expect_stage(after, RESTRICTED, "vendor after (restored)")
        require(after["protect"] == before["protect"], "vendor page protection was not put back")
        require(target.proc.wait(timeout=20) == 0, "the vendor stand-in did not exit cleanly")
    finally:
        target.proc.kill()


# ---- refusals ----

def refuses_tampered_gate() -> None:
    target = StandIn(os.path.join(BUILD, "Telegram_tampered.exe"), "idle")
    try:
        pid = str(target.windows_pid)
        for args in (("--check", "--all", "--force"), ("--force",), ("--all", "--force")):
            result = patch(*(args + ("--pid", pid)))
            require(result.returncode == 3 and "nothing was written" in result.stderr,
                    "%s did not refuse a tampered gate" % " ".join(args), result.stdout + result.stderr)
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(states(result.stdout) == ["UNEXPECTED"] + ["original"] * 4,
                "after three refusals the other gates must be untouched", result.stdout)
    finally:
        target.proc.kill()


def refuses_wrong_header_stamps() -> None:
    target = StandIn(os.path.join(BUILD, "Telegram_stamp.exe"))
    try:
        pid = str(target.windows_pid)
        result = patch("--check", "--force", "--pid", pid)
        require(result.returncode == 3 and "no known build has those header stamps" in result.stderr,
                "--force with unknown header stamps", result.stdout + result.stderr)
        result = patch("--check", "--pid", pid)
        require(result.returncode == 3 and "not a known build" in result.stderr
                and "--force" not in result.stderr and "--force" not in result.stdout,
                "unknown hash with unknown header stamps", result.stdout + result.stderr)
    finally:
        target.proc.kill()


def refuses_vendor_tampered_gate() -> None:
    target = StandIn(os.path.join(BUILD, "Telegram_vendor_tampered.exe"), "idle")
    try:
        pid = str(target.windows_pid)
        result = patch("--all", "--force", "--pid", pid)
        require(result.returncode == 3 and "nothing was written" in result.stderr,
                "vendor: a tampered gate was not refused", result.stdout + result.stderr)
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(states(result.stdout) == ["UNEXPECTED", "original"],
                "vendor: the untouched gate changed", result.stdout)
    finally:
        target.proc.kill()


def patch_never_reaches_disk() -> None:
    exe = os.path.join(BUILD, "Telegram.exe")
    digest = sha256(exe)
    target = StandIn(exe, "idle")
    try:
        result = patch("--all", "--force", "--pid", str(target.windows_pid))
        require(result.returncode == 0, "patch before the disk check", result.stdout)
        require(sha256(exe) == digest, "the file changed while the patch was in place")
        require(target.proc.wait(timeout=20) == 0, "the stand-in did not exit cleanly")
    finally:
        target.proc.kill()
    time.sleep(2)
    require(sha256(exe) == digest, "the file changed after the patched process exited")


ATTEMPTS = re.compile(r"needed (\d+) attempts")


def catches_threads_parked_inside_a_gate() -> None:
    """Apply and restore over and over while four threads hammer the gates."""
    target = StandIn(os.path.join(BUILD, "Telegram.exe"), "hammer")
    try:
        pid = str(target.windows_pid)
        retries, cycles = 0, 0
        deadline = time.time() + 8
        while time.time() < deadline:
            for args in (("--all", "--force"), ("--restore", "--all", "--force")):
                result = patch(*(args + ("--pid", pid)))
                require(result.returncode == 0, "%s in cycle %d" % (" ".join(args), cycles), result.stdout)
                found = ATTEMPTS.search(result.stdout)
                if found:
                    retries += int(found.group(1)) - 1
            cycles += 1
        result = patch("--check", "--all", "--force", "--pid", pid)
        require(states(result.stdout) == ["original"] * 5, "state after the cycles", result.stdout)
        require(target.proc.wait(timeout=20) == 0, "the stand-in crashed after %d cycles" % cycles)
        require(cycles >= 10, "only %d cycles fit in the time" % cycles)
        require(retries > 0, "no thread was ever caught inside a gate in %d cycles" % cycles)
        print("    %d apply and restore cycles, %d retries after a thread was caught inside a gate"
              % (cycles, retries))
    finally:
        target.proc.kill()


def system_and_usage_errors() -> None:
    result = patch("--check", "--pid", "4294967000")
    require(result.returncode == 2 and "OpenProcess" in result.stderr, "a dead pid", result.stdout + result.stderr)
    for args in (("--check", "--restore"), ("--pid", "abc"), ("--bogus",), ("--pid",)):
        result = patch(*args)
        require(result.returncode == 1, "%s should be a usage error" % " ".join(args), result.stdout)
    require(patch("--help").returncode == 0, "--help")


def finds_the_target_without_pid() -> str:
    """With no --pid: ask when several Telegram.exe run, otherwise pick the one."""
    target = StandIn(os.path.join(BUILD, "Telegram.exe"))
    try:
        target.stage("before")
        listing = run(["tasklist", "/FI", "IMAGENAME eq Telegram.exe", "/FO", "CSV", "/NH"]).stdout
        running = [line.split(",")[1].strip('"')
                   for line in listing.splitlines() if line and not line.startswith("INFO:")]
        require(str(target.windows_pid) in running, "tasklist does not list the stand-in", listing)
        result = patch()
        if len(running) >= 2:
            require(result.returncode == 1 and "pick one with --pid" in result.stderr,
                    "several Telegram.exe, no --pid", result.stdout + result.stderr)
            for pid in running:
                require(pid in result.stderr, "pid %s missing from the list" % pid, result.stderr)
            return "several Telegram.exe running: asked for --pid and listed %d" % len(running)
        require(result.returncode == 3 and "not a known build" in result.stderr
                and "pid %s" % running[0] in result.stdout,
                "one Telegram.exe, no --pid: should pick it and be stopped by the hash gate",
                result.stdout + result.stderr)
        return "one Telegram.exe running: picked it, the file hash gate refused it"
    finally:
        target.proc.kill()


# ---- driver ----

TESTS: List[tuple] = [
    ("build", build),
    ("verify_sites.py accepts the registry", verifier_accepts),
    ("verify_sites.py rejects broken records", verifier_rejects),
    ("--hash names both builds", hash_names_both_builds),
    ("--hash refuses a stand-in", hash_refuses_stand_in),
    ("analysed build: apply, check, --all, restore", lifecycle_analysed),
    ("vendor build: apply, check, --all, restore", lifecycle_vendor),
    ("a patched page never reaches the file on disk", patch_never_reaches_disk),
    ("a thread caught inside a gate is waited out", catches_threads_parked_inside_a_gate),
    ("a tampered gate is refused, nothing written", refuses_tampered_gate),
    ("unknown header stamps are refused", refuses_wrong_header_stamps),
    ("vendor: a tampered gate is refused", refuses_vendor_tampered_gate),
    ("system and usage errors", system_and_usage_errors),
]


def main() -> int:
    global ANALYSED, VENDOR
    if len(sys.argv) != 3:
        print(__doc__.split("\n\n")[1])
        return 1
    ANALYSED, VENDOR = sys.argv[1], sys.argv[2]
    for path in (ANALYSED, VENDOR):
        print("%s  sha256 %s" % (path, sha256(path)))

    failures = 0
    try:
        build()
        print("ok    build")
    except Exception as error:  # nothing else can mean anything on stale binaries
        print("FAIL  build\n      %s" % str(error).strip())
        return 1
    for name, test in TESTS[1:]:
        try:
            test()
            print("ok    %s" % name)
        except Exception as error:  # every test runs; the table says which failed
            failures += 1
            print("FAIL  %s\n      %s" % (name, str(error).strip()))
    try:
        print("ok    no --pid: %s" % finds_the_target_without_pid())
    except Exception as error:
        failures += 1
        print("FAIL  no --pid\n      %s" % str(error).strip())

    print("\n%s" % ("every test passed" if not failures else "%d tests failed" % failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
