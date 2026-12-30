#!/bin/sh
# Make a Debian package of an already compiled build directory, configured with
# --prefix=/usr. The package is written to the build directory.
#
# Usage: build.sh build_directory source_directory
set -eu

builddir=$1
srcdir=$2
label=$(sed -n 's/^#define BUILD_LABEL "\(.*\)"$/\1/p' "$builddir/git_version.h")
output=$builddir/Aegisub.Sakiko.Edition.$label.Linux.$(uname -m).deb
work=$builddir/deb
root=$work/root

rm -rf "$work"
mkdir -p "$work/debian" "$root/DEBIAN"
DESTDIR=$root meson install -C "$builddir" --no-rebuild --skip-subprojects --strip
install -Dm644 "$srcdir/LICENCE" "$root/usr/share/doc/aegisub-sakiko/copyright"

# This finds which packages have the libraries, but only runs in a source package
printf 'Source: aegisub-sakiko\n\nPackage: aegisub-sakiko\nArchitecture: any\n' > "$work/debian/control"
depends=$(cd "$work" && dpkg-shlibdeps -O root/usr/bin/aegisub root/usr/bin/aegisub-mcp | sed -n 's/^shlibs:Depends=//p')

# The version string is <revision>-<branch>-<commit>, and a revision can't contain dashes
version=$(meson introspect --projectinfo "$builddir" | python3 -c 'import json, sys; print(json.load(sys.stdin)["version"])')
revision=$(sed -n 's/^#define BUILD_GIT_VERSION_STRING "\(.*\)"$/\1/p' "$builddir/git_version.h" | tr -- - .)

cat > "$root/DEBIAN/control" << END
Package: aegisub-sakiko
Version: $version-$revision
Architecture: $(dpkg --print-architecture)
Maintainer: Aegisub - Sakiko Edition
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $depends, hicolor-icon-theme
Provides: aegisub
Conflicts: aegisub, aegisub-l10n
Replaces: aegisub, aegisub-l10n
Section: video
Priority: optional
Homepage: https://aegisub.org/
Description: Subtitle editor, Sakiko Edition
 Aegisub is a tool for creating and modifying subtitles. This is a custom build
 that replaces the regular Aegisub package.
END
(cd "$root" && find usr -type f -exec md5sum {} + > DEBIAN/md5sums)

dpkg-deb --root-owner-group --build "$root" "$output"
