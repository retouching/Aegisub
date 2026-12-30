#!/bin/sh
# Prepare a release: write the version and the date everywhere, put the download
# buttons in README.md, run the tests, then commit and tag. Nothing is pushed.
# Write the section "## X.Y.Z" of CHANGELOG.md first.
#
# Usage: tools/release.sh X.Y.Z [BUILD_DIRECTORY]
set -eu
cd "$(dirname "$0")/.."

stop() {
  echo "$1" >&2
  exit 1
}

version=${1:-}
builddir=${2:-build}
metainfo=packages/desktop/aegisub.metainfo.xml.in.in
project=https://github.com/retouching/Aegisub
today=$(date +%F)

# tools/version.sh and the Windows resources take one digit for each number
echo "$version" | grep -qE '^[0-9]\.[0-9]\.[0-9]$' || stop "Give a version, for example 3.5.1"
[ -z "$(git tag --list "v$version")" ] || stop "The tag v$version is already there"
[ -z "$(git status --porcelain | grep -vE '^...?(CHANGELOG\.md|docs/images/)')" ] || stop "Commit your other changes first"
grep -qE "^## $version( |\$)" CHANGELOG.md || stop "Say what is new under \"## $version\" in CHANGELOG.md first"
[ -f "$builddir/build.ninja" ] || stop "$builddir is not a build directory, and the tests need one"

sed -i "s/^\( *version: '\)[^']*'/\1$version'/" meson.build
sed -i "s/^## $version\( .*\)\{0,1\}\$/## $version ($today)/" CHANGELOG.md

# The entry of this version comes first, and replaces the one it may have already
release="    <release version=\"$version\" date=\"$today\">
      <url>$project/releases/tag/v$version</url>
    </release>" version=$version awk '
  index($0, "<release version=\"" ENVIRON["version"] "\"") { skipped = 1 }
  /<release version=/ && !done { print ENVIRON["release"]; done = 1 }
  !skipped { print }
  /<\/release>/ { skipped = 0 }
' $metainfo > $metainfo.new
mv $metainfo.new $metainfo

buttons="$(tools/download-buttons.sh "v$version")

<p align=\"center\">On Windows, the first file installs Aegisub and the second one runs from its folder.<br>See <a href=\"docs/guide.md\">how to install it</a> and <a href=\"CHANGELOG.md\">what is new</a> in this version.</p>" awk '
  /^<!-- \/download -->$/ { print ENVIRON["buttons"]; hidden = 0 }
  !hidden { print }
  /^<!-- download -->$/ { hidden = 1 }
' README.md > README.md.new
mv README.md.new README.md

tools/check-release-version.sh "v$version"
meson compile -C "$builddir"
meson test -C "$builddir" --suite Aegisub --print-errorlogs

git add meson.build CHANGELOG.md README.md $metainfo docs/images
git commit --quiet --message "chore: release $version"
git tag "v$version"
echo "v$version is ready. To publish it: git push origin HEAD v$version"
