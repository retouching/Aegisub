# Aegisub - Sakiko Edition

An edition of the subtitle editor Aegisub, for Windows and Linux. AI assistants connect to it through MCP and work in the open window. It can also follow what moves in the video. Everything else comes from [the regular Aegisub](https://github.com/TypesettingTools/Aegisub).

## Layout

| Path | Content |
|---|---|
| `libaegisub/` | What doesn't need a window. `motion/` is the tracking, `common/mcp/` the protocol |
| `src/` | The program, made with wxWidgets. `mcp/` has the tools, `command/` the menus and shortcuts |
| `src/mcp_bridge/` | `aegisub-mcp`, which assistants start |
| `automation/` | Lua and MoonScript modules and macros |
| `packages/` | Installer, portable version, RPM and Debian package |
| `po/` | Translations of the interface |
| `subprojects/` | Libraries which Meson can build |
| `tests/` | See below |
| `tools/` | Versions and releases |
| `README.md`, `CHANGELOG.md`, `docs/*.md` | For people who use Aegisub |
| `docs/development/` | For you |

Read before you change something:

- [docs/development/architecture.md](docs/development/architecture.md): how a call reaches the window, the rules for tools, tracking
- [docs/development/building.md](docs/development/building.md): what to install, options, packages
- [docs/development/testing.md](docs/development/testing.md): what each test covers
- [docs/development/code.md](docs/development/code.md): style of the code, Doxygen, MoonScript
- [docs/development/releasing.md](docs/development/releasing.md): CI, releases, signing for macOS

## Commands

```sh
meson setup build -Dbuildtype=debugoptimized
meson compile -C build
meson test -C build --suite Aegisub --print-errorlogs
python3 tests/mcp_app.py build/aegisub build/aegisub-mcp draw    # one test in a real Aegisub
```

## Rules

- Code, comments, docs and commits are in English. Texts of the interface go through `_()`, and `po/fr_FR.po` has the French ones.
- `README.md`, `CHANGELOG.md` and `docs/*.md` are for people who use Aegisub. How it works inside goes in `docs/development/`, which describes the program as it is, without plans or history.
- Texts which people read are short and concrete, without marketing words.
- Tests and trials use a profile of their own, with `AEGISUB_USER_DIR` and `AEGISUB_MCP_DIR`. They never touch the settings of the person at the computer.
- Everything has to work on Windows and on Linux, without a sound card and without D-Bus.
- A fix for the regular Aegisub is a commit of its own, so that it can be sent there.
- The person who maintains this decides when a tag is put. Never put one without being told.
- Work on `sakiko-edition`. Commits are small and follow Conventional Commits.
