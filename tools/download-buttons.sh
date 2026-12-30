#!/bin/sh
# Print the download buttons of a version, for README.md and the page of the
# release. With --files, print the names of the files they download instead.
#
# Usage: tools/download-buttons.sh vX.Y.Z [--files]
set -eu

tag=$1
project="https://github.com/${GITHUB_REPOSITORY:-retouching/Aegisub}"

button() {
  file="Aegisub.Sakiko.Edition.$tag.$1"
  if [ "$format" = --files ]; then
    echo "$file"
  else
    echo "  <a href=\"$project/releases/download/$tag/$file\"><img src=\"docs/images/download-$2.svg\" height=\"48\" alt=\"$3\"></a>"
  fi
}

format=${2:-}
[ "$format" = --files ] || echo '<p align="center">'
button Win.x86_64.exe windows "Download the installer for Windows"
button Win.x86_64.zip portable "Download the portable version for Windows"
[ "$format" = --files ] || echo '  <br>'
button Linux.x86_64.rpm fedora "Download the package for Fedora"
button Linux.x86_64.deb debian "Download the package for Debian and Ubuntu"
[ "$format" = --files ] || echo '</p>'
