# Building

The packages of a release come from [GitHub](releasing.md). This is how to build Aegisub on your own computer.

## Linux

On Fedora:

```sh
sudo dnf install gcc-c++ git meson ninja-build cmake gettext-devel intltool \
  alsa-lib-devel boost-devel ffms2-devel fftw-devel fontconfig-devel gmock-devel gtest-devel \
  hunspell-devel libass-devel libicu-devel libportal-gtk3-devel mesa-libGL-devel \
  openal-soft-devel pulseaudio-libs-devel uchardet-devel wxGTK-devel zlib-ng-compat-devel
```

On Debian 13, Ubuntu 24.04 and later:

```sh
sudo apt install build-essential git pkg-config meson ninja-build cmake gettext intltool \
  libasound2-dev libass-dev libboost-chrono-dev libboost-locale-dev libboost-regex-dev \
  libboost-system-dev libboost-thread-dev libffms2-dev libfftw3-dev libfontconfig1-dev \
  libgl1-mesa-dev libgmock-dev libgtest-dev libhunspell-dev libicu-dev libopenal-dev \
  libportal-gtk3-dev libpulse-dev libuchardet-dev libwxgtk3.2-dev zlib1g-dev
```

Then:

```sh
git clone https://github.com/retouching/Aegisub.git
cd Aegisub
meson setup build --prefix=/usr -Dbuildtype=release -Denable_update_checker=false
meson compile -C build
```

Meson downloads LuaJIT, and the other libraries which it doesn't find. To try Aegisub without installing it, tell it where its files are:

```sh
AEGISUB_DATA_DIR=. AEGISUB_USER_DIR=/path/to/a/test/profile build/aegisub
```

`meson compile -C build linux-rpm` makes an RPM, and needs `rpm-build`. `meson compile -C build linux-deb` makes a Debian package, and needs `dpkg-dev`. Both write it to the build directory. A package needs the versions of the libraries it was built with, so build it on the distribution it is for.

The Debian package of the releases also has ICU and Boost inside, because their versions change with each release of Debian and Ubuntu. `.github/workflows/ci.yml` shows how.

## Windows

You need Windows 10 version 1809 or later, and:

- Visual Studio with the C++ tools and the Windows SDK
- Python 3, Meson, Ninja and CMake
- `msgfmt` for the translations, for example from [gettext-iconv-windows](https://mlocati.github.io/articles/gettext-iconv-windows.html)
- NASM, without which libass renders more slowly
- Inno Setup, for the installer

In the **x64 Native Tools Command Prompt** of Visual Studio:

```bat
git clone https://github.com/retouching/Aegisub.git
cd Aegisub
meson setup build -Dbuildtype=release -Ddefault_library=static -Denable_update_checker=false
meson compile -C build
```

`meson compile -C build win-installer` and `meson compile -C build win-portable` make the packages. They download the spelling dictionaries and other files which go in them.

The workflow gives Meson more options, to build zlib, HarfBuzz, FreeType and FriBidi with Aegisub. Use them too if Meson finds other versions of these on your computer.

## macOS

Nobody has tried this edition on macOS, and it has no package for it. These are the instructions of the regular Aegisub.

A vaguely recent version of Xcode and the corresponding command-line tools are required.

For personal usage, you can use pip and homebrew to install almost all of Aegisub's dependencies:

    pip3 install meson      # or brew install meson if you installed Python via brew
    brew install cmake ninja pkg-config  libass boost zlib ffms2 fftw hunspell uchardet
    export LDFLAGS="-L/usr/local/opt/icu4c/lib"
    export CPPFLAGS="-I/usr/local/opt/icu4c/include"
    export PKG_CONFIG_PATH="/usr/local/opt/icu4c/lib/pkgconfig"

When compiling on Apple Silicon, replace `/usr/local` with `/opt/homebrew`.

Once the dependencies are installed, build Aegisub with `meson build && meson compile -C build`.

### A local DMG

Homebrew bottles target the macOS release they were built for, which may be
newer than Aegisub's default deployment target. For a local package, target
the current macOS major release and explicitly request an ad-hoc signature.
The resulting DMG is for development and personal use on that macOS release;
release packages use CI's source-built dependencies and the
[macOS release-signing process](releasing.md#macos-release-signing).

```bash
deployment_target="$(sw_vers -productVersion)"
meson setup build_static \
  -Ddefault_library=static \
  -Dbuildtype=debugoptimized \
  -Dbuild_osx_bundle=true \
  -Dmacos_deployment_target="${deployment_target}" \
  --force-fallback-for=boost
meson compile -C build_static
meson test -C build_static --verbose
export AEGISUB_BUNDLE_SIGNATURE=-
meson compile osx-bundle -C build_static
meson compile osx-build-dmg -C build_static
```

## Names and versions

`tools/version.sh`, and `tools/version.ps1` on Windows, write `git_version.h` for each build. On the commit of a version tag, Aegisub is named `Aegisub - Sakiko Edition v3.5.1`. Everywhere else, the commit takes the place of the version: `Aegisub - Sakiko Edition [c0c16ed1a]`. The names of the packages follow, as in `Aegisub.Sakiko.Edition.c0c16ed1a.Win.x86_64.zip`.

## Packaging it for a distribution

A few things to know:

- Aegisub depends on LuaJIT and *requires* LuaJIT to be build with Lua 5.2 compatibility enabled.
  We are aware that most distributions do not compile LuaJIT with this flag, and that this complicates packaging for them, see https://github.com/TypesettingTools/Aegisub/issues/239 for a detailed discussion of the situation.

  Like for its other dependencies, Aegisub includes a meson subproject for LuaJIT that can be used to statically link a version of LuaJIT with 5.2 compatibility.
  For distributions that do not allow downloading additional sources at build time, the downloaded LuaJIT subproject is included in the source tarballs distributed with releases.
- When linked against libstdc++, Aegisub needs libstdc++ 6.0.32 or later due to https://gcc.gnu.org/bugzilla/show_bug.cgi?id=95048.
  Aegisub's tests will detect this bug, but if you're not running tests on packaging you'll need to make sure the libstdc++ version is recent enough.
- Aegisub uses OpenGL through wxWidgets. For Aegisub to work directly on Wayland (as opposed to Xwayland), wxWidgets needs to be built with EGL enabled.
  Aegisub will automatically fall back to X11 when it detects missing EGL support.

The following commands are an example for how to build Aegisub with the goal of creating a distribution package:

```bash
meson subprojects download luajit              # Or use the tarball
meson subprojects packagefiles --apply luajit

meson setup builddir --wrap-mode=nodownload --prefix=/usr --buildtype=release -Dsystem_luajit=false -Ddefault_library=static -Dtests=false

meson compile -C builddir
meson install -C builddir --skip-subprojects luajit
```
