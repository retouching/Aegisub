#!/bin/sh
# Make an RPM package of an already compiled build directory, configured with
# --prefix=/usr. The package is written to the build directory.
#
# Usage: build.sh build_directory source_directory
set -eu

label=$(sed -n 's/^#define BUILD_LABEL "\(.*\)"$/\1/p' "$1/git_version.h")

rpmbuild -bb "$2/packages/rpm/aegisub-sakiko.spec" \
  --define "builddir_meson $1" \
  --define "_topdir $1/rpmbuild" \
  --define "_sourcedir $2" \
  --define "_rpmdir $1" \
  --define "_rpmfilename Aegisub.Sakiko.Edition.$label.Linux.$(uname -m).rpm"
