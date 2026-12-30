# CI and releases

## What runs when

`.github/workflows/ci.yml` runs on the GitHub mirror. Forgejo, which hosts the repository, skips it.

| Push | What runs |
|---|---|
| A branch | Build and tests on Windows x64, Fedora 45 and Ubuntu 24.04 |
| A tag `v*` | The same, then the packages, then the release on GitHub |
| A commit and its tag together | Only the run of the tag. The one of the branch stops after its first job |

The packages are only built for a tag. A tag is refused if `meson.build`, the metainfo, the changelog or the buttons of the README are for another version.

## Making a release

1. Write what is new in `CHANGELOG.md`, in a new section at the top: `## 3.5.2`, without a date. It is for people who use Aegisub, and becomes the page of the release: a picture, an introduction, then sections which begin with `###`.
2. Run `tools/version-image.py 3.5.2` for the picture, which goes in `docs/images/3.5.2/version.svg`.
3. Run `tools/release.sh 3.5.2`, with the build directory as the second argument if it isn't `build`. It writes the version in `meson.build`, its date in the changelog and the metainfo, and the download buttons in the README. Then it runs the tests, commits all of it and puts the tag. It pushes nothing.
4. Push the branch and the tag together, with the command which it prints.

GitHub then builds and publishes:

- `Aegisub.Sakiko.Edition.v3.5.2.Win.x86_64.exe`
- `Aegisub.Sakiko.Edition.v3.5.2.Win.x86_64.zip`
- `Aegisub.Sakiko.Edition.v3.5.2.Linux.x86_64.rpm`
- `Aegisub.Sakiko.Edition.v3.5.2.Linux.x86_64.deb`

`tools/release-notes.sh` writes the page from the changelog, with the download buttons and the SHA-256 of the files. The buttons lead to files which only exist once GitHub has published the release, which takes about as long as a normal run.

A version has three numbers of one digit each, because the resources of Windows and the installer expect them.

These packages leave out the update checker, which would offer the regular Aegisub.

## macOS release signing

The CI of this edition doesn't build for macOS. The macOS jobs mentioned below
are those of the upstream `.github/workflows/ci.yml`, last present in commit
be5c5f670.

Tagged and manually dispatched builds upload an ad-hoc-signed
`-signing-input.zip`. This is an input to the release process, not a
distributable release artifact. Publish only the Developer ID-signed and
notarized DMG produced below.

Create a `notarytool` profile once. Add `--keychain PATH` if the profile
should be stored in a keychain other than the login keychain:

```bash
export AEGISUB_NOTARY_PROFILE=aegisub-release
xcrun notarytool store-credentials "${AEGISUB_NOTARY_PROFILE}"
```

Check out the exact commit which produced the CI artifact. Downloads from the
GitHub web UI are wrapper ZIPs containing the uploaded `-signing-input.zip`.
Extract that wrapper first:

```bash
mkdir -p signing-artifact
ditto -x -k /path/to/github-artifact-download.zip signing-artifact
```

Alternatively, GitHub CLI performs that outer extraction while downloading:

```bash
gh run download RUN_ID \
  --name 'macOS arm64 Release - local signing input' \
  --dir signing-artifact
```

Then extract the signing input into the staging directory. The resulting path
must be `build/Aegisub.app`:

```bash
mkdir -p build
ditto -x -k signing-artifact/Aegisub-*-signing-input.zip build
```

This release-manager step does not rebuild or resolve Aegisub's dependencies.
It requires the matching source checkout, Xcode command-line tools, the
Developer ID certificate, the stored notary profile, and the extracted app;
Meson, CMake, Ninja, Homebrew, and network access to the wrap sources are not
required. Export the release identity and notary profile, then run the three
scripts in order from the repository root:

```bash
export AEGISUB_BUNDLE_SIGNATURE='Developer ID Application: Example (TEAMID)'
export AEGISUB_NOTARY_PROFILE=aegisub-release

# Optional when using non-default keychains:
export AEGISUB_SIGNING_KEYCHAIN=/path/to/signing.keychain-db
export AEGISUB_NOTARY_KEYCHAIN=/path/to/notary.keychain-db

tools/osx-sign.sh "$PWD" "$PWD/build/Aegisub.app"
tools/osx-dmg.sh "$PWD" "$PWD/build"
tools/osx-notarize.sh "$PWD" "$PWD/build"
```

The final notarization submission requires internet access to Apple's notary
service.

The complete script interfaces are:

```text
tools/osx-sign.sh SOURCE_DIR AEGISUB_APP
tools/osx-dmg.sh SOURCE_DIR BUILD_DIR [VERSION_OVERRIDE]
tools/osx-notarize.sh SOURCE_DIR BUILD_DIR [VERSION_OVERRIDE]
```

An existing, fully configured Meson build offers equivalent `osx-sign`,
`osx-build-dmg`, and `osx-notarize` targets, but setting up a fresh build only
to obtain these wrappers unnecessarily resolves the full dependency tree.

`AEGISUB_BUNDLE_SIGNATURE` is mandatory. Set it to `-` only for an explicitly
ad-hoc CI or development build; such an image cannot be notarized.
`AEGISUB_BUNDLE_ENTITLEMENTS` optionally replaces the default entitlements
file, and `AEGISUB_NOTARY_TIMEOUT` optionally replaces the default `30m`
submission timeout.

The default entitlements disable hardened-runtime library validation so that
Automation scripts can load third-party native modules that are not signed with
Aegisub's Team ID. Those modules must still carry a valid signature (ad-hoc is
sufficient) to be loaded on Apple Silicon.

The DMG is the outermost distributed container, so it is the item submitted to
the notary service and stapled. This follows Apple's nested-container guidance;
the app and every nested Mach-O file are still Developer ID-signed before the
DMG is created.

## Intel macOS cross builds

The CI of this edition doesn't build for macOS. The macOS jobs mentioned below
are those of the upstream `.github/workflows/ci.yml`, last present in commit
be5c5f670.

The Intel Release CI lane uses an Apple Silicon runner with
`--cross-file tools/macos-release.ini --cross-file tools/macos-x86_64.ini`.
Compilation uses native Apple Silicon tools targeting x86_64; Rosetta runs
the resulting Intel test executables.
This checks the Intel code path, but does not replace testing a release on
real Intel hardware.

The Intel lane builds its target dependencies from source using the shared
macOS release dependency options in `.github/workflows/ci.yml`. Both Release
lanes use `tools/macos-release.ini` to restrict pkg-config and CMake dependency
discovery away from Homebrew; arm64 loads it with `--native-file`. Homebrew is
still used for build tools. The native arm64 Debug lane still uses
Homebrew libraries and is tested but not packaged. Intel coverage comes from
the Release lane, including tests under Rosetta.

For a local cross build, use the same dependency options and cross files as CI.
After Meson setup, run `tools/macos-build-fftw.sh BUILD_DIR`, then reconfigure
with `-Dpkg_config_path="$PWD/BUILD_DIR/fftw-prefix/lib/pkgconfig"`
and `-Dfftw3=enabled`. The bootstrap reads the target architecture from Meson
and only passes Autoconf's `--host` option when it differs from the build CPU.
Automation tests also need Intel builds of Busted's native Lua modules; the
workflow shows the LuaRocks compiler overrides. Use a separate LuaRocks tree
if native arm64 tests need to run on the same machine.
