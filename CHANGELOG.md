# Changelog

This page has what changes for people who use Aegisub - Sakiko Edition. What the regular Aegisub changed before is on [its website](https://aegisub.org/changelog/3.5.1/).

## 3.5.1 (2026-12-31)

<p align="center"><img src="docs/images/3.5.1/version.svg" width="830" alt="A stage with a red curtain and a violet moon, where the digits of 3.5.1 hang from threads."></p>

The first version of this edition. Claude and GPT can work in the open window, and Aegisub can follow what moves in the video. The number is the one of the Aegisub it is made from.

### AI assistants

- Claude Code, Claude Desktop, Codex and other programs which speak MCP can connect to Aegisub. Turn it on in **View > Options > AI assistants**, where you also find the command to run once.
- An assistant sees the video with its subtitles, zooms in on a part of it, and picks colors. It also sees the spectrum of the audio, to time lines.
- It edits lines, times, styles and tags, draws shapes, sets clips, and lays text on a surface in perspective.
- It has a guide to signs, which tells it how to cover the original, match it and check the result.
- It measures how long the subtitles take to draw, and can make signs lighter for xy-VSFilter.
- It opens the track you want from a file which has several, such as the English subtitles of an MKV.
- It runs the commands of the menus and the macros of your scripts.
- What it changes is marked *(AI)* in the undo history.

### Tracking

- Aegisub follows a part of the picture: its position, size, rotation or perspective. It also follows separate points, for what bends.
- Lines, drawings and clips then follow the result with `\move` and `\t`, and with one line per frame where these aren't enough.
- What can't be followed can be placed by hand: the assistant tells where it is in a few frames.
- Lines can go behind someone or something which passes in front of the sign. In animation, the outline can wait for the next drawing instead of sliding towards it.
- The tracking tool, next to the video, shows the outline and its path. Drag the outline where it is wrong to correct it.

An assistant has to start it. The [guide to tracking](docs/tracking.md) explains the rest.

### Fixed in Aegisub

- It starts on a Linux without a D-Bus session, and the color picker still works there.
- The audio display works on a computer without a sound card. The status bar says why nothing plays.
- Saving a copy somewhere else no longer loses the path of the open file when it fails.
- Replacing all matches of a regular expression leaves the override tags alone when it should skip them.
- Closing a question about the properties of a video without an answer no longer changes them.

### Good to know

- On Windows, the installer replaces the regular Aegisub. The portable version doesn't touch it.
- On Linux, the package takes the place of `aegisub`. It is made for Fedora 45, and for Ubuntu 24.04, Debian 13 and later.
- It doesn't look for updates by itself.

The [guide](docs/guide.md) covers the installation, and the [guide to AI assistants](docs/assistants.md) how to connect one.
