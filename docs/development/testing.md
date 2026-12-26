# Testing ripwn

Four test surfaces, three of them run without any real `Telegram.exe` and
one needs a live Telegram process (and only for upgrading a record from
`sites_approved` to `verified`).

| Surface | Script | Needs | Touches a real Telegram? |
|---|---|---|---|
| Engine | `tests\run_tests.py` | two Telegram.exe argv (any two known builds) | no — stand-ins are built from the inputs, the suite never attaches to a real process |
| CLI presentation | `tests\cli\scenarios.py` | two Telegram.exe argv | no — stand-ins only |
| Record validation | `scripts\verify_sites.py` | each real Telegram.exe whose sha256 appears in the registry | reads the file from disk only |
| Live `--check` | `bin\ripwn.exe --tg --check --all --pid <N>` | a live Telegram process | read-only; `OpenProcess` + `ReadProcessMemory` only, no write primitives requested |

## Prerequisites

- Built `bin\ripwn.exe` (`docs\development\building.md`)
- Python 3.11+ on the `PATH`
- `dumpbin.exe` on the `PATH` for the instruction-boundary case in
  `run_tests.py` and the per-site boundary check in `verify_sites.py`
  (skipped otherwise, not an error)
- Two real `Telegram.exe` images whose SHA-256 is in `registry\telegram\`

## Engine tests — the authoritative suite

```
python tests\run_tests.py <analysed Telegram.exe> <vendor Telegram.exe>
```

13 tests, roughly 70 seconds with `dumpbin` available:

- Builds the toolkit and the stand-ins (`tests\fixtures\build_tests.cmd`)
- Re-derives the registry from the binaries (`verify_sites.py` accept + reject)
- `--hash` on both real builds and refusal on a stand-in
- Apply/check/restore lifecycle on the analysed and vendor stand-ins,
  under `--all` and the default set
- Catches an in-flight thread parked strictly inside gate bytes, retries,
  completes without data race
- Refuses a tampered gate (one byte off), refuses wrong header stamps
- The on-disk file never changes across an apply (SHA-256 before == after)
- System and usage errors return the right exit codes
- Target-picker: ask when multiple Telegrams run, pick the one when there
  is exactly one

Any failure prints the asserting expression and the subprocess output
inline.

## CLI presentation — ten scenarios

```
python tests\cli\scenarios.py <analysed Telegram.exe> <vendor Telegram.exe>
```

Exercises the Matrix Vector CLI spec:

1. Normal execution on a console (banner + gradient + reset discipline)
2. Execution failure on a console
3. Execution failure redirected (no ANSI escapes)
4. Help redirected
5. Help on a console
6. `--no-color` and `NO_COLOR` honour and reinstate
7. Redirected scriptable output
8. `--ascii` fallback (doom/slant/elite art and attribution)
9. `--font slant|elite|doom`
10. `--color=always` forces colour through a pipe (byte-level assertion)

A scenario that needs a console-colour path skips with a stated reason
when the terminal refuses VT processing — it is a skip, not a failure,
and never silent.

## Record validation — one pass per release

```
python scripts\verify_sites.py <path\to\Telegram.exe> [<more...>]
```

For each supplied binary the validator:

- Loads the matching record from `registry\telegram\<sha256>.json`
- Re-derives `pe.time_date_stamp`, `pe.size_of_image` from the PE header
- Reads each site's `orig` bytes from the file, compares byte-for-byte
- Confirms no base relocation falls inside a signature range
- With `dumpbin` present: confirms the signature ends on an instruction
  boundary and, for sites marked `*** entry / *** dispatcher / *** branch
  / *** prologue` in the name, ends on an instruction start (prefix
  signatures allowed only for these cases)
- For the two 7.3.3 sites, matches the write-up's replacement bytes

The pass line is `every site matches its binary`. CI runs this with no
binary argv — schema and envelope only, which still catches a broken
record.

## Live `--check` — upgrading a record to `verified`

The strongest proof short of applying. `--check` opens the target with
`PROCESS_QUERY_INFORMATION | PROCESS_VM_READ`, walks the module list,
hashes the on-disk image, and reads each selected site via
`ReadProcessMemory` against the record's `orig`.

```
bin\ripwn.exe --tg --check --all --pid <N>
```

Every site must report `original`. A single clean run justifies editing
the record's `status` to `verified` and attaching a `verified` sibling
block with the date, method, PID, module base, workdir, and result. Two
independent instances (operator's own install plus a throwaway `-workdir`
launch of the same binary) is stronger evidence when it is free.

Never launch the vendor exe without `-workdir`: Telegram's single-instance
check kills the second process in milliseconds. Pattern:

```powershell
$workdir = Join-Path $env:TEMP "tg_<ver>_check"
$proc = Start-Process -FilePath <Telegram.exe> `
    -ArgumentList '-workdir', $workdir -PassThru -WindowStyle Minimized
# ... run --check with -Pid $proc.Id ...
Stop-Process -Id $proc.Id -Force
Remove-Item -Recurse -Force $workdir
```

## Environment traps worth knowing

- `tests\cli\scenarios.py` passes an environment with `NO_COLOR` stripped
  to every child, so the operator session can set `NO_COLOR=1` for its
  own comfort without silently invalidating the colour assertions.
- ConPTY rewrites SGR sequences on relay: a reset arrives as `ESC[m` not
  `ESC[0m`, and combined weight+colour SGRs are split apart. Byte-level
  colour assertions therefore belong on a pipe (`--color=always`); the
  console scenarios assert reconstructed text via `strip()`.
- `scripts\build.cmd` and `tests\fixtures\build_tests.cmd` both need
  MSVC's env. If neither `VCINSTALLDIR` nor `VCVARS64` is set, both
  scripts exit non-zero with a clear message.
