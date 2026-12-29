# ripwn documentation

Reverse-engineering and systems-programming utilities for Windows. A main
`ripwn.exe` dispatches subtools through `--<tag>` flags; standalone sibling
binaries (`ripwn-quill` today) ship in the same install directory and are
invoked by name. This page is the map.

## Tools

| Tool | Invocation | What it does | Reference |
|---|---|---|---|
| Telegram noforwards patcher | `ripwn --tg` | RAM patcher for Telegram Desktop x64 "Restrict saving content" (noforwards) gates. File on disk is never written; restart restores. | [tools/telegram.md](tools/telegram.md) |
| Loveletter operator console | `ripwn-quill` | Terminal client for the `LLR1` control contract — unix socket or loopback TCP; one-shot for agents, interactive for teammates. | [tools/quill.md](tools/quill.md) |

## Reverse-engineering research

Long-form derivations: anchors, gate chains, source maps, byte signatures,
debugger sessions. One canonical copy per article; tool reference pages link
here instead of duplicating.

| Article | Subject |
|---|---|
| [research/telegram-noforwards.md](research/telegram-noforwards.md) | Full derivation of the Telegram Desktop noforwards gates across 7.3.3 / 7.5.3 / 7.5.4 — oracles, chain, byte signatures, verification, Appendix E (7.5.x follow-up). |

## Architecture

| Page | Subject |
|---|---|
| [architecture.md](architecture.md) | Monorepo layout, module boundaries, registry schema, how a new subtool is added without disturbing existing ones. |

## Development

| Page | Subject |
|---|---|
| [development/building.md](development/building.md) | Toolchain, environment, `scripts\build.cmd`, build options, CI mirror. |
| [development/testing.md](development/testing.md) | Engine tests, CLI presentation scenarios, record validation, live `--check`. |

## Contributing

See [CONTRIBUTING.md](../CONTRIBUTING.md) at the repository root for the issue
and pull-request shape, the "what a new build record looks like" recipe, and
the house rules on evidence.
