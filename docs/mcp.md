# Using Aegisub with an AI assistant

Aegisub Sakiko Edition has an [MCP](https://modelcontextprotocol.io) server, which lets Claude, GPT and other assistants work in the window you have open. They see the video with its subtitles, follow signs through a shot, draw, edit lines, and run the commands and macros of Aegisub. You see each change right away, and Ctrl+Z reverts it.

## Setup

1. In Aegisub, open *View > Options > AI assistants* and check *Let AI assistants on this computer control Aegisub*. This is off by default. The status bar then shows *MCP: ready*.
2. The same page has a command for Claude Code and one for Codex, with the right path for your installation. Run the one of your assistant in a terminal:

   ```
   claude mcp add --scope user aegisub -- "/usr/bin/aegisub-mcp"
   codex mcp add aegisub -- "/usr/bin/aegisub-mcp"
   ```

   On Windows, `aegisub-mcp.exe` is next to `aegisub.exe`, both in the installed and in the portable version.
3. Start a new conversation and ask for something, for instance "What is open in Aegisub?". The status bar shows *MCP: connected* once the assistant uses it.

GPT works through Codex, whose command line program and editor extensions share the settings that the command above changes. ChatGPT on the web and on phones can only connect to servers on the Internet, so it can't reach Aegisub.

Other programs which start local MCP servers work too. They need the path of `aegisub-mcp` as the command, without arguments. In Claude Desktop, this goes in the file which *Settings > Developer > Edit Config* opens:

```json
{
  "mcpServers": {
    "aegisub": { "command": "C:\\Program Files\\Aegisub\\aegisub-mcp.exe" }
  }
}
```

## What to ask for

- "Look at the sign at 3:12 and typeset its translation over it. Match its font size, color and perspective."
- "The sign moves until the end of the shot. Make line 48 follow it."
- "Cover the Japanese text on the phone with a shape of the same color, and have it follow the phone."
- "Find the lines which start before anyone speaks, and fix their times from the audio."
- "Snap the times to the keyframes, then list the lines which are over 20 characters per second."
- "Check the spelling, but leave the names."
- "Run the karaoke templater on the opening."

An assistant sees what it does through pictures of the video, so ask it to check its work on several frames when something moves.

## Tools

| For | Tools |
|---|---|
| Windows | `list_windows`, `select_window`, `launch_aegisub` |
| The script | `get_status`, `list_lines`, `list_styles`, `get_script_info`, `set_script_info`, `undo`, `redo` |
| Lines | `add_lines`, `update_lines`, `delete_lines`, `duplicate_lines`, `move_lines`, `split_line`, `join_lines`, `sort_lines`, `set_selection`, `find_replace` |
| Times | `shift_times`, `postprocess_timing`, `transform_framerate`, `match_karaoke` |
| Styles and fonts | `set_style`, `delete_styles`, `manage_style_catalog`, `collect_fonts`, `manage_attachments` |
| Text | `check_spelling` |
| Seeing the video | `view_frame`, `view_contact_sheet`, `get_rendered_bounds`, `pick_colors`, `seek_video` |
| Audio | `view_audio`, `get_audio_levels`, `play`, `stop` |
| Typesetting | `get_line_geometry`, `set_tags`, `offset_position`, `set_perspective`, `set_clip`, `draw_shape`, `resample_resolution` |
| Tracking | `track_region`, `track_points`, `list_tracks`, `get_track`, `view_track`, `show_track`, `correct_track`, `smooth_track`, `apply_track`, `delete_track` |
| Files | `open_file`, `close_file`, `save_subtitles`, `export_subtitles`, `save_file`, `open_dummy_video` |
| Everything else | `list_commands`, `run_command`, `list_macros`, `run_macro`, `get_options`, `set_option` |

### Tracking

`track_region` follows a part of the picture. Its model says how that part can change: `position`, `similarity` (also turns and changes size), `affine`, or `perspective`. `track_points` follows points one by one, for what bends, such as cloth. Neither changes the script: `apply_track` then makes lines follow the result, usually with one line per frame.

Once something is tracked, the tracking button next to the video shows its outline and its path. Drag the outline where it is wrong, and Aegisub follows it again from there.

Tracking needs details to hold on to. It loses a plain surface, something which turns away, and anything behind an object for long. The outline is then yellow or red, and the assistant can correct it too.

## What an assistant can and can't do

- Programs of your user account can connect while the option is on, and nobody can from the network.
- What the assistant looks at goes to the company which runs it: subtitle text, file names, pictures of the video and of the audio's spectrum. Aegisub itself sends nothing.
- Changes to the script are marked *(AI)* in the undo history. Saving, exporting and opening files can't be undone. Replacing a file or dropping unsaved changes takes an argument which the assistant has to give explicitly.
- An assistant can't load automation scripts, change where Aegisub looks for them, turn on the update checker, or turn on its own access. It can run the macros of the scripts you have loaded, and those can do anything a program can.
- The assistant has to stop while a dialog is open in Aegisub.

Claude Code and Codex ask before they use a tool. The tools which only look at things are marked as such, so you can allow those once and keep being asked about the others.

## When it doesn't work

| Problem | What to do |
|---|---|
| The assistant says that Aegisub isn't running | Check the option in *View > Options > AI assistants*, and that the status bar shows *MCP: ready*. |
| The assistant doesn't know Aegisub at all | Start a new conversation after running the command. `claude mcp list` or `codex mcp list` must show `aegisub`. |
| It worked before you moved the portable version | Run `claude mcp remove aegisub` or `codex mcp remove aegisub`, then the command from the options again. |
| Changes go to the wrong window | Tell the assistant which file you mean. It can choose among the open windows. |
| "Aegisub is busy" | Close the dialog which is open in Aegisub. |

## How it works

`aegisub-mcp` is a small program which the assistant starts. It speaks MCP (JSON-RPC, one message per line) on its standard input and output, and passes the calls on to the open window through a local socket. On Linux, the sockets are in `/run/user/<uid>/aegisub-mcp`, and on Windows in `%APPDATA%\Aegisub\mcp`. Only your user account can open them.

| Where | What |
|---|---|
| `src/mcp_bridge/` | The program `aegisub-mcp` |
| `libaegisub/common/mcp/` | Protocol, sockets, and `tools.cpp`, which describes all tools |
| `src/mcp/` | What the tools do. `request.h` has the functions they share |
| `libaegisub/motion/` | Tracking, without any dependency on the interface |
| `src/line_follower.cpp` | Makes lines follow a motion |

To add a tool, describe it in `tools.cpp` and implement it in one of the files `src/mcp/tools_*.cpp`. Tools run in the main thread, one after the other. They throw `ToolError` with a message for the model, and check everything before they change anything.

`tests/mcp_app.py` runs all tools in a real Aegisub with its own settings:

```
python3 tests/mcp_app.py build/aegisub build/aegisub-mcp
python3 tests/mcp_app.py build/aegisub build/aegisub-mcp draw track
```

`AEGISUB_MCP_DIR` changes the directory of the sockets, to keep tests away from the Aegisub you use.
