# Guide

What is specific to this edition of Aegisub: installing it, keeping it next to the regular one, and the usual problems. For subtitles themselves, read the [manual of Aegisub](https://aegisub.org/docs/latest/main_page).

## Which file to download

They are on the [releases page](https://github.com/retouching/Aegisub/releases/latest). `vX.Y.Z` stands for the version.

| File | For |
|---|---|
| `Aegisub.Sakiko.Edition.vX.Y.Z.Win.x86_64.exe` | Windows 10 (version 1809) and later. Installs Aegisub |
| `Aegisub.Sakiko.Edition.vX.Y.Z.Win.x86_64.zip` | The same Windows versions. Runs from its folder |
| `Aegisub.Sakiko.Edition.vX.Y.Z.Linux.x86_64.rpm` | Fedora 45 |
| `Aegisub.Sakiko.Edition.vX.Y.Z.Linux.x86_64.deb` | Ubuntu 24.04, Debian 13, and later ones |

For another Linux, or for a Mac, you have to [build it](development/building.md). Nobody has tried this edition on a Mac.

## Installing it on Windows

Run the `.exe`. If Aegisub is already installed, this edition replaces it, in the same folder and with the same settings.

For the portable version, extract the whole `.zip` and run `aegisub.exe` in the folder `aegisub-portable`. If Windows says that `VCRUNTIME140.dll` or a similar file is missing, run `VC_redist.x64.exe`, which is in `Microsoft.CRT` in the same folder.

The files aren't signed, so Windows may show **Windows protected your PC**. Check that you took the file from the releases page, then click **More info** and **Run anyway**.

## Installing it on Linux

Open a terminal in the folder of the file, then:

```sh
sudo dnf install ./Aegisub.Sakiko.Edition.*.rpm    # Fedora
sudo apt install ./Aegisub.Sakiko.Edition.*.deb    # Debian and Ubuntu
```

The package is named `aegisub-sakiko`. It can't be installed next to `aegisub`, and dnf refuses to install it until you add `--allowerasing`, which removes the other one.

## Keeping the regular Aegisub

On Windows, use the portable version. It keeps its settings in its own folder, and doesn't change file associations.

On Linux, both use the same command and the same files, so you have to choose one.

## Settings

The settings, the styles and your scripts are where the regular Aegisub has them, so you find them again when you switch from one to the other:

| System | Folder |
|---|---|
| Windows, installed | `%APPDATA%\Aegisub` |
| Windows, portable | The folder of `aegisub.exe` |
| Linux | `~/.config/aegisub`, or `~/.aegisub` if it was there before |

## Updating

This edition doesn't look for new versions. Watch the [releases page](https://github.com/retouching/Aegisub/releases), then install the new file over the old one. For the portable version, extract the new `.zip` over the old folder: this resets its settings if you replace `config.json`, so keep yours.

## Which version you have

The title of the window says it: `Aegisub - Sakiko Edition v3.5.1` for a release. A build made from something else shows its commit instead, like `[c0c16ed1a]`.

## When something goes wrong

| Problem | What to do |
|---|---|
| **Can't play sound: no audio device could be opened** in the status bar | Connect a sound card or headphones, then open the audio again. Without one, you can still see the audio and time lines. |
| The assistant doesn't find Aegisub | See the [guide to AI assistants](assistants.md#when-it-doesnt-work). |
| The outline doesn't stay on the sign | See the [guide to tracking](tracking.md#when-it-loses-its-way). |
| Something else | **Help > Log window** may tell why. [Report it](https://github.com/retouching/Aegisub/issues/new/choose) with the version and what the log says. |
