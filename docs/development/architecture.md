# Architecture

What this edition adds to Aegisub, and where. The rest of the program is the regular Aegisub.

## Where things are

| Path | Content |
|---|---|
| `src/mcp_bridge/` | `aegisub-mcp`, the program which assistants start |
| `libaegisub/common/mcp/` | Protocol, sockets, and `tools.cpp`, which describes all tools |
| `src/mcp/` | What the tools do, in `tools_*.cpp`. `request.h` has the functions they share |
| `libaegisub/motion/` | Tracking, without any dependency on the interface. `projection.cpp` converts between a perspective and override tags |
| `src/track_controller.cpp` | What is followed in the open video, in the background |
| `src/visual_tool_track.cpp` | The outline over the video |
| `src/line_follower.cpp` | Makes lines follow a motion |
| `tests/tests/`, `tests/mcp_app.py` | See [testing](testing.md) |

## From the assistant to the window

`aegisub-mcp` speaks MCP (JSON-RPC, one message per line) on its standard input and output, and passes the calls on to the open window through a local socket. It has no logic of its own, so it can stay connected while windows open and close.

Each window listens on a socket of its own. The sockets are in `/run/user/<uid>/aegisub-mcp` on Linux, and in `%APPDATA%\Aegisub\mcp` on Windows. Only the user account can open them. `AEGISUB_MCP_DIR` changes the directory, which keeps tests away from the Aegisub you use.

`src/mcp/server.cpp` receives the calls and runs them in the main thread, one after the other. What takes long, such as rendering, decoding and tracking, runs in other threads, and the call ends when it is done. `modal_guard.cpp` refuses calls while the user has a dialog open, because dialogs expect that nothing changes behind them. It also answers the dialogs which a call brings up, and the tool tells the model what the answer was.

## Rules for tools

- Describe a tool in `tools.cpp`, and implement it in one of the files `src/mcp/tools_*.cpp`. The description is all that the model knows about it.
- Check everything before changing anything, then change everything in a single undo step.
- Throw `ToolError` with a message for the model, which says what to do instead.
- Coordinates are those of the script, times are in milliseconds and frames start at 0.
- Lines have an ID which stays the same when others are added or removed.
- What can't be undone needs an explicit argument, such as `overwrite`.
- `command_policy.cpp` has the commands which `run_command` refuses: those which a tool replaces, and those which only make sense for the user.

## Tracking

`RegionTracker` compares the region in the reference frame with each following frame. `Follower` moves on frame by frame, stops when the region is lost, and guesses its place while it is hidden. `Track` keeps what was found from each anchor, which is a frame where someone said where the region is. Between two anchors, it blends what was found from both sides. A track made by hand only has anchors, and goes straight from one to the next, or stays at each until the next one with `hold`.

`line_follower::Follow` turns the motion into copies of a line with override tags. A copy lasts for as long as the corners of the text stay within the tolerance of a straight line, with `\move` and `\t`, and there is a line per frame otherwise. It makes nothing for the frames in which the text is outside of the video. With `light`, the size of texts stays the same for a few frames rather than being animated, and `\h` joins their words: xy-VSFilter creates the font again for each word whenever the size changes, but draws shapes without it. A `Mask` gives each frame an `\iclip`, or a `\clip`, made of the outlines of other tracks.
