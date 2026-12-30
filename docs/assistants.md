# Guide to AI assistants

Aegisub - Sakiko Edition has an [MCP](https://modelcontextprotocol.io) server. Claude, GPT and other assistants connect to it to work in the window you have open: they see the video with its subtitles, follow signs through a shot, draw, edit lines, and run the commands and macros of Aegisub. You see each change right away, and Ctrl+Z reverts it.

## Connecting Claude Code or Codex

1. In Aegisub, open **View > Options > AI assistants** and check **Let AI assistants on this computer control Aegisub**. The status bar then shows **MCP: ready**.
2. The same page has a command for Claude Code and one for Codex, with the right path for your computer. Run the one of your assistant in a terminal, once:

   ```sh
   claude mcp add --scope user aegisub -- "/usr/bin/aegisub-mcp"
   codex mcp add aegisub -- "/usr/bin/aegisub-mcp"
   ```

   On Windows, `aegisub-mcp.exe` is next to `aegisub.exe`, both in the installed and in the portable version.
3. Start a new conversation and ask "What is open in Aegisub?". The status bar shows **MCP: connected** once the assistant uses it.

<p align="center"><img src="images/options.webp" width="740" alt="The page AI assistants of the options. The box is checked, and below it are a command for Claude Code and one for Codex."></p>

GPT works through Codex, whose command line program and editor extensions share the settings which this command changes. ChatGPT on the web and on phones can only connect to servers on the Internet, so it can't reach Aegisub.

## Connecting Claude Desktop and other programs

Any program which starts local MCP servers works. It needs the path of `aegisub-mcp` as the command, without arguments. In Claude Desktop, this goes in the file which **Settings > Developer > Edit Config** opens:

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
- "Someone walks past the sign. Have the translation go behind them."
- "Cover the Japanese text on the phone with a shape of the same color, and have it follow the phone."
- "Find the lines which start before anyone speaks, and fix their times from the audio."
- "Snap the times to the keyframes, then list the lines which are over 20 characters per second."
- "Open the English subtitles of this MKV, the ones with the signs."
- "The signs at 18:58 make playback stutter. Measure them, and make them lighter."
- "Check the spelling, but leave the names."
- "Run the karaoke templater on the opening."

An assistant sees what it does through pictures of the video. When something moves, ask it to check its work on several frames. Before it works on a sign, it reads `get_sign_guide`, which tells how to cover the original, match it, check the edges and keep the lines quick to draw. If it doesn't, ask it to.

To have text follow a sign, read the [guide to tracking](tracking.md) too.

## Tools

| For | Tools |
|---|---|
| Windows | `list_windows`, `select_window`, `launch_aegisub` |
| The script | `get_status`, `list_lines`, `list_styles`, `get_script_info`, `set_script_info`, `undo`, `redo` |
| Lines | `add_lines`, `update_lines`, `delete_lines`, `duplicate_lines`, `move_lines`, `split_line`, `join_lines`, `sort_lines`, `set_selection`, `find_replace` |
| Times | `shift_times`, `postprocess_timing`, `transform_framerate`, `match_karaoke` |
| Styles and fonts | `set_style`, `delete_styles`, `manage_style_catalog`, `collect_fonts`, `manage_attachments` |
| Text | `check_spelling` |
| Seeing the video | `view_frame`, `view_contact_sheet`, `get_rendered_bounds`, `measure_rendering`, `pick_colors`, `seek_video` |
| Audio | `view_audio`, `get_audio_levels`, `play`, `stop` |
| Typesetting | `get_line_geometry`, `set_tags`, `offset_position`, `set_perspective`, `set_clip`, `draw_shape`, `resample_resolution` |
| Tracking | `track_region`, `track_points`, `place_track`, `list_tracks`, `get_track`, `view_track`, `show_track`, `correct_track`, `smooth_track`, `apply_track`, `delete_track` |
| Files | `open_file`, `close_file`, `save_subtitles`, `export_subtitles`, `save_file`, `open_dummy_video` |
| Everything else | `list_commands`, `run_command`, `list_macros`, `run_macro`, `get_options`, `set_option` |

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
| The assistant says that Aegisub isn't running | Check the option in **View > Options > AI assistants**, and that the status bar shows **MCP: ready**. |
| The assistant doesn't know Aegisub at all | Start a new conversation after running the command. `claude mcp list` or `codex mcp list` must show `aegisub`. |
| It worked before you moved the portable version | Run `claude mcp remove aegisub` or `codex mcp remove aegisub`, then the command from the options again. |
| Changes go to the wrong window | Tell the assistant which file you mean. It can choose among the open windows. |
| It says that Aegisub is busy | Close the dialog which is open in Aegisub. |
