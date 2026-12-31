<p align="center">
  <picture>
    <source media="(prefers-reduced-motion: reduce)" srcset="docs/images/hero-still.svg">
    <img src="docs/images/hero.svg" width="830" alt="Aegisub - Sakiko Edition">
  </picture>
</p>

<h3 align="center">Aegisub, with a helping hand behind the curtain.</h3>

<p align="center">Claude and GPT can work in this edition of the subtitle editor. They see the video, follow signs, draw, edit and time lines, in the window you have open.<br>It runs on Windows and Linux, and still does all that Aegisub does without them.</p>

<!-- download -->
<p align="center">
  <a href="https://github.com/retouching/Aegisub/releases/download/v3.5.1/Aegisub.Sakiko.Edition.v3.5.1.Win.x86_64.exe"><img src="docs/images/download-windows.svg" height="48" alt="Download the installer for Windows"></a>
  <a href="https://github.com/retouching/Aegisub/releases/download/v3.5.1/Aegisub.Sakiko.Edition.v3.5.1.Win.x86_64.zip"><img src="docs/images/download-portable.svg" height="48" alt="Download the portable version for Windows"></a>
  <br>
  <a href="https://github.com/retouching/Aegisub/releases/download/v3.5.1/Aegisub.Sakiko.Edition.v3.5.1.Linux.x86_64.rpm"><img src="docs/images/download-fedora.svg" height="48" alt="Download the package for Fedora"></a>
  <a href="https://github.com/retouching/Aegisub/releases/download/v3.5.1/Aegisub.Sakiko.Edition.v3.5.1.Linux.x86_64.deb"><img src="docs/images/download-debian.svg" height="48" alt="Download the package for Debian and Ubuntu"></a>
</p>

<p align="center">On Windows, the first file installs Aegisub and the second one runs from its folder.<br>See <a href="docs/guide.md">how to install it</a> and <a href="CHANGELOG.md">what is new</a> in this version.</p>
<!-- /download -->

## Connect an assistant

1. Open **View > Options > AI assistants** and check **Let AI assistants on this computer control Aegisub**.
2. Copy the command of your assistant, Claude Code or Codex, and run it in a terminal. Do it once.
3. Start a new conversation and ask "What is open in Aegisub?".

<p align="center"><img src="docs/images/options.webp" width="740" alt="The page AI assistants of the options. The box is checked, and below it are a command for Claude Code and one for Codex."></p>

The [guide to AI assistants](docs/assistants.md) also covers Claude Desktop, and what to do when nothing answers.

## Ask for something

<p align="center"><img src="docs/images/window.webp" width="830" alt="The window of Aegisub. In the video, a green outline surrounds a sign in perspective, which says Moonlight Café. 1 marks the outline, 2 marks the lines of the sign, one for each frame, and 3 marks MCP: connected in the status bar."></p>

Here the assistant followed a sign through the shot (**1**), covered it, and made its translation follow with one line per frame (**2**). The status bar says when an assistant is connected (**3**).

- "Look at the sign at 3:12 and typeset its translation over it, with the same color and perspective."
- "Cover the text on the phone, and have the cover follow the phone."
- "Find the lines which start before anyone speaks, and fix their times from the audio."
- "List the lines which are over 20 characters per second, and suggest shorter ones."
- "Run the karaoke templater on the opening."

You see each change right away, marked *(AI)* in the undo history, and Ctrl+Z reverts it.

## Follow what moves

<p align="center"><img src="docs/images/sign.webp" width="830" alt="The same sign at the beginning and at the end of a shot, larger at the end. Above, it says 喫茶月光. Below, the subtitles replace it with Moonlight Café, in the same perspective."></p>

Aegisub follows the position, size, rotation and perspective of a part of the picture. In this shot of 216 frames, drawn for this page, the outline stays within 0.3 pixel of the sign.

If the outline goes wrong, drag it where it belongs, and Aegisub follows it again from there. What can't be followed can be placed by hand, and the text can go behind someone who walks past the sign. The [guide to tracking](docs/tracking.md) explains which shots work and which ones don't.

## You decide

- Assistants can't connect until you check the box, and only programs of your user account can.
- The assistant sends what it looks at to the company which runs it: subtitles, file names, pictures of the video and of the audio. Aegisub itself sends nothing.
- An assistant can't replace a file or drop unsaved changes by accident, because it has to say so explicitly. It can't load scripts either.

## Everything else

The rest works as in the regular Aegisub, whose [manual](https://aegisub.org/docs/latest/main_page) also applies here. The [guide](docs/guide.md) covers the installation, the settings and the usual problems, and the [changelog](CHANGELOG.md) what each version changes.

If something is wrong with this edition, [tell us](https://github.com/retouching/Aegisub/issues), not the developers of the regular Aegisub.

To work on the code, start with [AGENTS.md](AGENTS.md).

## Credits

This edition is made from [Aegisub](https://github.com/TypesettingTools/Aegisub), by Rodrigo Braz Monteiro, Niels Martin Hansen, Thomas Goyne and its many other authors. It has no other link to them.

The pictures of this page use Cinzel, by Natanael Gama, and Red Hat Display, both under the SIL Open Font License.

## License

All files are under BSD-style licenses which are compatible with the GPL: see [LICENCE](LICENCE) and the beginning of each file. The Windows packages are under the GPL 2, because they include libraries under the LGPL.
