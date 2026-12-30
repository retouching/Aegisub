# Testing

```sh
meson test -C build --suite Aegisub --print-errorlogs
```

| Test | What it covers |
|---|---|
| `gtest main` | `libaegisub`: files, formats, times, JSON, MCP protocol, image operations |
| `gtest motion 1` to `8` | Tracking, on scenes which the tests draw and whose motion is known |
| `automation` | The Lua modules. Needs `busted` for Lua 5.1 |
| `mcp bridge` | `aegisub-mcp` alone |
| `mcp app` | All tools, in a real Aegisub. Needs Xvfb on Linux |
| `luajit-52` | LuaJIT has what Aegisub expects of Lua 5.2 |

Meson leaves out `automation` and `mcp app` when it doesn't find what they need. The CI checks that they are there.

## In a real Aegisub

`tests/mcp_app.py` starts Aegisub with settings of its own, and calls the tools as an assistant would. On Linux it runs in Xvfb, so no window appears.

```sh
python3 tests/mcp_app.py build/aegisub build/aegisub-mcp
python3 tests/mcp_app.py build/aegisub build/aegisub-mcp draw track    # only these
```

A new tool needs a test there.

## What the CI lacks

The CI builds in plain images of Fedora 45 and Ubuntu 24.04, without D-Bus, without a sound card and without a graphics card. A test which passes on your computer and fails there often expects one of these.
