"""Validate the Matrix Vector CLI presentation layer (design spec v1.0).

usage: python cli_scenarios.py <analysed Telegram.exe> <vendor Telegram.exe>

The spec's success metric, plus the ascii fallback, font selection and the
forced-colour path:

  1 normal execution   console apply against a stand-in: doom banner with the
                       green->purple gradient and the NFO block, semantic color
                       on values and paths, progress bar, footer, exit 0
  2 failure, console   tampered gate on a console: [FAIL]/[ABORTED] in the error
                       token, exit 3, no success tag, footer still printed
  3 failure, redirected  the refusal stays on stderr, stdout keeps the report,
                       no escapes, exit 3
  4 help, redirected   --help: USAGE/OPTIONS/PROJECT with Author, Brand and URL,
                       exit 0, no escapes
  5 help, console      the same layout, colored
  6 colorless          console with --no-color, and with NO_COLOR set: no ANSI
                       escapes at all; an empty NO_COLOR does not disable color
  7 redirected         piped stdout: minimal banner, no escapes, no progress
                       bar, no footer; stdout/stderr split; exit codes intact
  8 ascii fallback     --ascii: nothing outside ASCII, the NFO rule drawn with
                       '-', ascii watermark and attribution, and --font elite
                       printing doom's art byte for byte
  9 font selection     console with --font slant | elite | doom: each art and
                       its NFO block; an unknown name is a usage error
 10 forced colour      --color=always through a pipe: the first gradient colour
                       is in the bytes and the output ends with a reset;
                       --color=never emits nothing; a bad mode is a usage error

Scenarios 1, 2, 5 and the colour half of 6 need a console that accepts VT
sequences. When the tool reports that the console refused them they SKIP with
that reason instead of failing: the degraded output is the contract, not a
defect, and a real colour regression must not hide among them.

Every run uses an environment without NO_COLOR: this process's own environment
may set it, and the tool would then rightly emit no colour at all.

Builds the stand-ins first when tests/build is missing. Nothing here touches
a real Telegram process. Exit code 0 when every scenario passes or skips, 1
otherwise. The patch engine itself is covered by run_tests.py, not here.
"""

import os
import re
import subprocess
import sys
from contextlib import contextmanager
from typing import Iterator, List, Optional, Tuple

# tests/cli/scenarios.py — ROOT is three dirnames up (repo/tests/cli/scenarios.py)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PATCHER = os.path.join(ROOT, "bin", "ripwn.exe")
BUILD = os.path.join(ROOT, "tests", "fixtures", "build")
import conpty_run  # noqa: E402  (ConPTY harness, sibling in tests/cli/)

# the tool's own color is 24-bit SGR; ConPTY never emits this introducer
TRUECOLOR = "\x1b[38;2;"
CSI = re.compile(r"\x1b\[([0-9;?]*)([a-zA-Z])")
OSC = re.compile(r"\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)")


def strip(raw: str) -> str:
    """Reconstruct the text ConPTY rendered.

    ConPTY adds its own control traffic (clear, home, OSC title, cursor
    visibility) and turns runs of spaces into cursor-forward sequences, so
    simply deleting escapes would lose spacing. Replay the cursor commands
    onto a character grid instead; SGR and other no-op sequences are skipped.
    Plain (redirected) text passes through unchanged.
    """
    lines: List[List[str]] = []
    row = col = 0

    def cell(r: int, c: int) -> None:
        while len(lines) <= r:
            lines.append([])
        while len(lines[r]) <= c:
            lines[r].append(" ")

    i = 0
    while i < len(raw):
        ch = raw[i]
        if ch == "\x1b":
            m = CSI.match(raw, i)
            if m:
                params, cmd = m.group(1), m.group(2)
                nums = [int(x) if x.isdigit() else 0 for x in params.split(";")] \
                    if params and not params.startswith("?") else []
                if cmd in ("H", "f"):
                    row = nums[0] - 1 if nums and nums[0] else 0
                    col = nums[1] - 1 if len(nums) > 1 and nums[1] else 0
                elif cmd == "C":
                    col += nums[0] if nums and nums[0] else 1
                elif cmd == "D":
                    col = max(0, col - (nums[0] if nums and nums[0] else 1))
                elif cmd == "A":
                    row = max(0, row - (nums[0] if nums and nums[0] else 1))
                elif cmd == "B":
                    row += nums[0] if nums and nums[0] else 1
                elif cmd == "J" and (not nums or nums[0] == 2):
                    lines, row, col = [], 0, 0
                elif cmd == "K":
                    cell(row, col)
                    lines[row] = lines[row][:col]
                i = m.end()
                continue
            m = OSC.match(raw, i)
            if m:
                i = m.end()
                continue
            i += 1
            continue
        if ch == "\r":
            col = 0
        elif ch == "\n":
            row += 1
            col = 0
        else:
            cell(row, col)
            lines[row][col] = ch
            col += 1
        i += 1
    return "\n".join("".join(line).rstrip() for line in lines)
ART = "______ ___________ _    _ _   _  ___________"
# the three selectable fonts, first art row of each (trailing padding dropped)
FONT_ART = {
    "slant": "    ____  ________ _       ___   ____________",
    "elite": "▄▄▄  ▪   ▄▄▄·▄▄▌ ▐ ▄▌ ▐ ▄ ▄▄▄ .·▄▄▄▄",
    "doom": ART,
}
DOOM_ROWS = 6          # doom art height; elite falls back to it under --ascii
NFO_RULE = "[ ripwn --tg v1.0.0 ]"
NFO_FIELDS = ("type ......", "code ......", "release ...", "www .......")
ATTRIBUTION_ASCII = "Written by Crystub - Published by ripwned"
TAGLINE = "ripwned_ / Reverse Engineering · Systems · Security"
TAGLINE_ASCII = "ripwned_ / Reverse Engineering - Systems - Security"
MINIMAL = "ripwn v1.0.0"

# the spec's 24-bit tokens, as the tool must emit them
BRAND = "\x1b[38;2;120;230;163m"
VALUE = "\x1b[38;2;200;180;236m"
PATHC = "\x1b[38;2;184;214;196m"
ERROR = "\x1b[38;2;237;145;152m"
RESET = "\x1b[0m"
# the banner gradient's first column: weight and colour in one SGR
GRADIENT_FIRST = "\x1b[1;38;2;120;230;163m"
# every truecolor introducer, with or without a leading weight parameter
COLOR = re.compile(r"\x1b\[[\d;]*38;2;(\d+);(\d+);(\d+)m")
# what the tool says on stderr when a console refuses VT processing
VT_NOTE = "does not accept VT sequences"


class Skip(Exception):
    """A scenario that cannot run here. Not a failure, and never silent."""


def clean_env(**extra: str) -> dict:
    """The child environment with NO_COLOR removed.

    This process's own environment may set NO_COLOR (it does in some sessions);
    the tool would then rightly emit no colour, and every colour assertion
    would pass or fail for the wrong reason.
    """
    env = {key: value for key, value in os.environ.items() if key != "NO_COLOR"}
    env.update(extra)
    return env


def banner_gradient(out: str) -> bool:
    """A green-dominant and a purple-dominant colour both appear in the art."""
    colors = [(int(r), int(g), int(b)) for r, g, b in COLOR.findall(out)]
    return (any(g > r and g > b for r, g, b in colors)
            and any(r > g and b > g for r, g, b in colors))


def _with_tg(args: List[str]) -> List[str]:
    """Prepend --tg to any invocation that reaches the toolkit gate.

    The toolkit requires `--tg` to address the Telegram subtool. `-h`/`--help`/
    `-V`/`--version` return before the gate, so --tg is redundant there; every
    other invocation (including the negative `--bogus` / `--font bogus` /
    `--color=bogus` cases, which fail in parse_args before the gate) stays
    semantically unchanged when --tg is prepended.
    """
    if "--tg" in args:
        return args
    return ["--tg"] + args


def run(args: List[str], env: Optional[dict] = None) -> subprocess.CompletedProcess:
    return subprocess.run([PATCHER] + _with_tg(args), capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=120,
                          env=clean_env() if env is None else env)


def conpty(args: List[str], env: Optional[dict] = None) -> Tuple[str, int]:
    raw, code = conpty_run.run_conpty([PATCHER] + _with_tg(args),
                                      env=clean_env() if env is None else env)
    return raw.decode("utf-8", errors="replace"), code


def require(condition: bool, message: str, detail: str = "") -> None:
    if not condition:
        raise AssertionError(message + (("\n  " + detail.strip()) if detail else ""))


def require_console_colour() -> None:
    """Skip when this console cannot carry colour.

    The tool says so itself when SetConsoleMode refuses
    ENABLE_VIRTUAL_TERMINAL_PROCESSING; that is the environment, not a defect,
    and the tool then prints plain text as the contract requires.
    """
    out, _ = conpty(["--version"])
    if VT_NOTE in out:
        raise Skip("this console refused ENABLE_VIRTUAL_TERMINAL_PROCESSING, so the tool "
                   "degraded to plain output and colour cannot be asserted here")


@contextmanager
def stand_in(exe: str) -> Iterator[str]:
    proc = subprocess.Popen([exe, "idle"], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, encoding="utf-8", errors="replace")
    try:
        header = proc.stdout.readline()
        require(header.startswith("pid="), "stand-in did not announce its pid", header)
        yield header.split()[0][len("pid="):]
    finally:
        proc.kill()
        proc.wait(timeout=20)


def ensure_build() -> None:
    if not os.path.exists(os.path.join(BUILD, "Telegram.exe")):
        result = subprocess.run(["cmd", "/c", os.path.join(ROOT, "tests", "fixtures", "build_tests.cmd"),
                                 ANALYSED, VENDOR], capture_output=True, text=True, timeout=900)
        require(result.returncode == 0, "build_tests.cmd failed", result.stdout + result.stderr)


# ---- 1 normal execution, on a console ----

def normal_execution() -> None:
    require_console_colour()
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        out, code = conpty(["--force", "--pid", pid])
    plain = strip(out)
    require(code == 0, "console apply exit code", out)
    require(ART in plain, "banner art missing", plain)
    require(BRAND in out, "banner brand colour missing", out)
    require(banner_gradient(out), "banner gradient missing", out)
    require(NFO_RULE in plain, "NFO rule missing", plain)
    for field in NFO_FIELDS:
        require(field in plain, "NFO field %r missing" % field, plain)
    require("https://ripwned.rip" in plain, "brand URL missing", plain)
    require("[ TARGET ]" in plain and "[ EXECUTION ]" in plain, "section headers missing", plain)
    require(VALUE in out, "no value token (purple) on offsets/hashes", out)
    require(PATHC in out, "no path token on the image path", out)
    require("wrote 1 of 1 sites that needed it (1 selected)" in plain, "write report missing", plain)
    require("[SUCCESS] patch completed." in plain, "success state missing", plain)
    require("█" in out and "100%" in plain, "progress bar missing", out)
    require(TAGLINE in plain, "footer watermark missing", plain)
    # ConPTY re-encodes the tool's ESC[0m as ESC[m, so accept both spellings;
    # the exact byte form is asserted on a pipe in the forced-colour scenario
    colors = [m.start() for m in COLOR.finditer(out)]
    resets = [m.start() for m in re.finditer(r"\x1b\[0?m", out)]
    require(colors and resets and colors[-1] < resets[-1],
            "color leaks past the final ANSI reset", out[-120:])


# ---- 2 execution failure, on a console ----

def execution_failure_console() -> None:
    require_console_colour()
    exe = os.path.join(BUILD, "Telegram_tampered.exe")
    with stand_in(exe) as pid:
        out, code = conpty(["--all", "--force", "--pid", pid])
    plain = strip(out)
    require(code == 3, "tampered gate console exit code", out)
    require("[FAIL]" in plain and "nothing was written" in plain, "failure state missing", plain)
    require(ERROR in out, "failure not in the error token", out)
    require("[SUCCESS]" not in plain, "success tag on a failed run", plain)
    require(TAGLINE in plain, "footer missing on a failed run", plain)


# ---- 3 execution failure, redirected ----

def execution_failure_redirected() -> None:
    exe = os.path.join(BUILD, "Telegram_tampered.exe")
    with stand_in(exe) as pid:
        result = run(["--all", "--force", "--pid", pid])
    require(result.returncode == 3, "tampered gate redirected exit code", result.stdout)
    require("nothing was written" in result.stderr, "refusal not on stderr", result.stderr)
    require("nothing was written" not in result.stdout, "refusal leaked to stdout", result.stdout)
    require("\x1b" not in result.stdout + result.stderr, "escapes in redirected output",
            result.stdout + result.stderr)


# ---- 4 help, redirected ----

def help_redirected() -> None:
    result = run(["--help"])
    require(result.returncode == 0, "--help exit code", result.stdout)
    for marker in ("USAGE:", "OPTIONS:", "PROJECT:", "Author:  Crystub", "Brand:   ripwned",
                   "https://ripwned.rip", "--no-color", "--color=<mode>", "-V, --version",
                   "ripwn --tg [OPTIONS]", "--tg"):
        require(marker in result.stdout, "help missing %r" % marker, result.stdout)
    require("\x1b" not in result.stdout, "escapes in redirected help", result.stdout)


# ---- 5 help, on a console ----

def help_console() -> None:
    require_console_colour()
    out, code = conpty(["--help"])
    require(code == 0 and "PROJECT:" in strip(out), "console help layout", out)
    require(TRUECOLOR in out, "console help not colored", out)


# ---- 6 colorless: --no-color and NO_COLOR on a console ----

def colorless() -> None:
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        out, code = conpty(["--check", "--force", "--pid", pid, "--no-color"])
        require(code == 0, "--no-color check exit code", out)
        require(TRUECOLOR not in out, "--no-color still emits color", out)
        require(ART in strip(out) and NFO_RULE in strip(out), "--no-color dropped the banner", out)

        out, code = conpty(["--check", "--force", "--pid", pid], env=clean_env(NO_COLOR="1"))
        require(code == 0, "NO_COLOR check exit code", out)
        require(TRUECOLOR not in out, "NO_COLOR still emits color", out)

        require_console_colour()
        out, code = conpty(["--check", "--force", "--pid", pid], env=clean_env(NO_COLOR=""))
        require(code == 0 and TRUECOLOR in out, "empty NO_COLOR must not disable color", out)


# ---- 7 redirected / scriptable output ----

def redirected() -> None:
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        result = run(["--force", "--pid", pid])
    require(result.returncode == 0, "redirected apply exit code", result.stdout + result.stderr)
    require(result.stdout.splitlines()[0] == MINIMAL, "minimal banner not the first line",
            result.stdout)
    require("\x1b" not in result.stdout + result.stderr, "escapes in redirected output",
            result.stdout + result.stderr)
    require("█" not in result.stdout + result.stderr, "progress bar on non-TTY", result.stderr)
    require(TAGLINE not in result.stdout, "footer on non-TTY", result.stdout)
    require("wrote 1 of 1 sites that needed it (1 selected)" in result.stdout,
            "write report missing on stdout", result.stdout)
    require("Elapsed:" in result.stderr and "[INFO]" in result.stderr,
            "diagnostics missing on stderr", result.stderr)

    result = run(["--version"])
    require(result.returncode == 0 and strip(result.stdout).strip() == MINIMAL,
            "--version output", result.stdout)
    result = run(["--list-builds"])
    require(result.returncode == 0 and result.stdout.splitlines()[0] == MINIMAL,
            "--list-builds banner", result.stdout)
    result = run(["--bogus"])
    require(result.returncode == 1 and "unknown argument" in result.stderr,
            "usage error stream/code", result.stdout + result.stderr)


# ---- 8 ascii fallback ----

def ascii_fallback() -> None:
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        out, code = conpty(["--force", "--pid", pid, "--ascii"])
    plain = strip(out)
    require(code == 0, "ascii apply exit code", out)
    require(all(ord(ch) < 128 for ch in plain), "non-ASCII glyph under --ascii", plain)
    require("---" + NFO_RULE in plain, "ascii NFO rule missing", plain)
    require(TAGLINE_ASCII in plain, "ascii footer watermark missing", plain)

    # elite is half-blocks: no one-to-one transliteration keeps the vertical
    # joining, so under --ascii the font table draws doom's art instead
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        out, code = conpty(["--check", "--force", "--pid", pid, "--ascii", "--font", "elite"])
        plain = strip(out)
        require(code == 0, "ascii elite exit code", out)
        require(ART in plain, "ascii elite does not print doom's art", plain)
        require(all(ord(ch) < 128 for ch in plain), "non-ASCII under --ascii --font elite", plain)

        elite = run(["--check", "--force", "--pid", pid, "--color=always", "--ascii",
                     "--font", "elite"])
        doom = run(["--check", "--force", "--pid", pid, "--color=always", "--ascii",
                    "--font", "doom"])
    require(elite.returncode == 0 and doom.returncode == 0, "ascii font runs failed",
            elite.stdout + doom.stdout)
    elite_art = "\n".join(elite.stdout.splitlines()[:DOOM_ROWS])
    doom_art = "\n".join(doom.stdout.splitlines()[:DOOM_ROWS])
    require(elite_art and elite_art == doom_art,
            "--ascii --font elite art is not byte-for-byte doom's art",
            "elite:\n%s\ndoom:\n%s" % (elite_art, doom_art))
    require(all(ord(ch) < 128 for ch in elite.stdout),
            "non-ASCII byte under --ascii --font elite", elite.stdout)

    out, code = conpty(["--list-builds", "--ascii"])
    require(code == 0 and ATTRIBUTION_ASCII in strip(out),
            "ascii attribution on the compact banner", out)


# ---- 9 font selection: --font slant | elite | doom ----

def font_selection() -> None:
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        for font, row in FONT_ART.items():
            out, code = conpty(["--check", "--force", "--pid", pid, "--font", font])
            plain = strip(out)
            require(code == 0, "%s exit code" % font, out)
            require(row in plain, "%s art missing" % font, plain)
            require(NFO_RULE in plain, "%s NFO rule missing" % font, plain)
            for field in NFO_FIELDS:
                require(field in plain, "%s NFO field %r missing" % (font, field), plain)

    result = run(["--font", "bogus"])
    require(result.returncode == 1 and "--font needs one of" in result.stderr,
            "unknown font must be a usage error", result.stdout + result.stderr)


# ---- 10 forced colour: --color=always through a pipe ----

def forced_color() -> None:
    with stand_in(os.path.join(BUILD, "Telegram.exe")) as pid:
        result = run(["--check", "--force", "--pid", pid, "--color=always"])
        out = result.stdout
        require(result.returncode == 0, "forced colour exit code", out + result.stderr)
        require(GRADIENT_FIRST in out, "first gradient colour missing from the bytes", out[:400])
        require(out.rstrip("\r\n").endswith(RESET), "output does not end with a reset", out[-160:])
        require(ART in strip(out), "forced banner art missing", strip(out))

        result = run(["--check", "--force", "--pid", pid, "--color=never"])
        require(result.returncode == 0 and "\x1b" not in result.stdout,
                "--color=never still emits escapes", result.stdout)

    result = run(["--color=bogus"])
    require(result.returncode == 1 and "--color needs one of" in result.stderr,
            "unknown colour mode must be a usage error", result.stdout + result.stderr)


SCENARIOS = [
    ("normal execution on a console", normal_execution),
    ("execution failure on a console", execution_failure_console),
    ("execution failure, redirected", execution_failure_redirected),
    ("help page, redirected", help_redirected),
    ("help page on a console", help_console),
    ("colorless: --no-color and NO_COLOR", colorless),
    ("redirected / scriptable output", redirected),
    ("ascii fallback", ascii_fallback),
    ("font selection on a console", font_selection),
    ("forced colour through a pipe", forced_color),
]


def main() -> int:
    global ANALYSED, VENDOR
    if len(sys.argv) != 3:
        print(__doc__.split("\n\n")[1])
        return 1
    ANALYSED, VENDOR = sys.argv[1], sys.argv[2]
    ensure_build()
    failures = skipped = 0
    for name, scenario in SCENARIOS:
        try:
            scenario()
            print("ok    %s" % name)
        except Skip as reason:
            skipped += 1
            print("skip  %s\n      %s" % (name, str(reason).strip()))
        except Exception as error:
            failures += 1
            print("FAIL  %s\n      %s" % (name, str(error).strip()))
    summary = "every scenario passed" if not failures else "%d scenarios failed" % failures
    if skipped:
        summary += " (%d skipped)" % skipped
    print("\n%s" % summary)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
