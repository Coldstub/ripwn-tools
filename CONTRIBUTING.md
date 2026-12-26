# Contributing to ripwn

Thanks for the interest. This is a research tool, maintained by one person
primarily, so the bar for landing a change is honest evidence and a clean
diff rather than a formal process.

## Scope

- Reverse-engineering and systems-programming utilities for Windows.
- Each subtool lives in `src/` under the main toolkit binary and is addressed
  with a `--<tag>` flag on the command line.
- Research write-ups live in `docs/research/`. Tool references live in
  `docs/tools/`. Development reference lives in `docs/development/`.

Out of scope:

- Anything that touches a server-side protection. The Telegram `--tg`
  subtool is deliberately a client-side RAM patch; server refusals
  (`CHAT_FORWARDS_RESTRICTED`) are left standing.
- Tooling for un-authorised targets. Research work on software you do not
  own or are not authorised to analyse is yours to justify, not this
  project's to host.
- Platform ports (macOS, Linux) for a subtool that only makes sense on
  Windows.

## Issues

Please open an issue before a non-trivial pull request. Include:

- What you observed and the exact command and output
- The Windows build (`winver` → the build-number dialog)
- The `ripwn --version` line
- For a build-record question: the SHA-256 of the binary and its
  `pe.time_date_stamp` / `pe.size_of_image` (or just the full
  `ripwn --tg --hash <path>` output)

A PR without a preceding issue is fine for a one-line fix (typo, dead
link, obvious bug); larger changes benefit from discussing the shape
first.

## Pull requests

- Keep each PR focused: one subject per PR.
- Match the existing C style (no reformat PRs). `/W4 /WX`: your change
  compiles clean or it does not land.
- Update the matching document in `docs/` in the same PR. A code change
  whose observable behaviour differs from what the reference describes is
  incomplete until both move.
- Update `CHANGELOG.md` under `## [Unreleased]`, grouped by module
  (`### CLI`, `### Telegram`, `### Build & CI`, `### Documentation`).
- Refresh `hashes.txt` for every file your PR touches
  (`sha256sum <file>` + size). CI does not do this for you.
- Keep the commit shape conventional:
  `type(scope): imperative subject`
  ```
  fix(tg): accept the vendor build with an additional SizeOfImage value
  feat(cli): add --font selector
  docs(research): extend the Appendix E with the 7.5.5 record
  ```

## Adding a new Telegram build record

This is the most common contribution. The full derivation is in
`docs/research/telegram-noforwards.md`; the working recipe is:

1. **Hash the new `Telegram.exe`** (SHA-256). That is the record's
   identity. From this repository: `ripwn --tg --hash <path>`.
2. **Re-identify the gate chain for the new build.** Anchor on the ASCII
   string
   `Unexpected: SavePhotoVideo in OverlayWidget::checkForSaveLoaded.`
   and walk down. The chain for 7.3.3 is the per-class leaves; for 7.5.x
   it is the overlay `hasCopyMediaRestriction` entry plus the inlined
   `PeerData::allowsForwarding` dispatcher.
3. **Write a schema-1 record** at
   `registry/telegram/<sha256>.json`: `schema`, `image_sha256`,
   `image_size`, `pe.{machine, time_date_stamp, size_of_image}`, `label`,
   `source_reference`, `status: sites_approved`, `sites[]` of
   `{name, rva, sets, patch_asm, note, orig, patch}`. The engine reads
   only the listed engine fields; everything else is preserved for
   humans.
4. **Validate the record** against the real binary:
   ```
   python scripts\verify_sites.py <new Telegram.exe>
   ```
   Pass line: `every site matches its binary`. CI runs this with no
   argv (schema + envelope only); the per-binary byte check is yours
   before you open the PR.
5. **Live `--check` the record** if you have a live Telegram instance
   whose hash matches. Follow the throwaway `-workdir` pattern in
   `docs/development/testing.md` so you do not collide with your own
   install's single-instance lock. Every site must read back `original`.
   Add a `"verified"` sibling block to the record with the date, method,
   PID, module base, workdir, and result.
6. **Refresh `hashes.txt`** for the new JSON (and every other file you
   touched) and open the PR with a one-paragraph description of the
   gate chain and how you re-identified it.

## Adding a new subtool

The second subtool is the one that teaches the shared-code boundary.
Until then there is no framework and no plugin system — opening with
"this would be cleaner with a module registry" is the right conversation
to have in an issue before writing code. In short:

- Pick a `--<tag>` that is short, unambiguous, and not a common typo of
  `--tg`.
- Add the subtool source next to `src/tg_noforwards_patch.c`
  (`src/<tag>_<purpose>.c`). Reuse `src/registry.c` only if your record
  schema fits schema 1; otherwise define your own loader next to it.
- Add `--<tag>` to the toolkit gate in `wmain` and to the `--help` text.
- Add `registry/<tag>/*.json` records (one per supported identity) if
  your subtool is record-driven.
- Add `tests/modules/<tag>/` tests when there is anything subtool-specific
  to assert that the shared engine tests do not cover.
- Add `docs/tools/<tag>.md` (user reference) and, when warranted, a
  `docs/research/<tag>-<subject>.md` write-up.
- Add a `### <Tool>` section to `CHANGELOG.md` under `## [Unreleased]`.

## Legal and safety

- Only target software you own or are authorised to analyse. The
  Telegram write-up in this repo was derived on the authors' own
  installs, at the authors' own cost.
- Do not open a PR that bakes in credentials, session identifiers, or
  any PII — not in a sample, not in a stacktrace, not in a log.
- Report a security issue in the toolkit itself privately first
  (`SECURITY.md`-style contact in the repository metadata). Public
  issues for bugs; private contact for vulnerabilities.
