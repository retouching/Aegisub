#!/bin/sh
# Print the page of a release: its section of CHANGELOG.md, with the download
# buttons after the introduction and the SHA-256 of the files at the end.
#
# Usage: tools/release-notes.sh vX.Y.Z DIRECTORY_OF_THE_FILES
set -eu

srcdir=$(cd "$(dirname "$0")/.." && pwd)
tag=$1
files=$2
project="https://github.com/${GITHUB_REPOSITORY:-retouching/Aegisub}"

notes=$(awk -v version="${tag#v}" '/^## / { ours = $2 == version; next } ours' "$srcdir/CHANGELOG.md")
if [ -z "$notes" ]; then
  echo "CHANGELOG.md says nothing about ${tag#v}" >&2
  exit 1
fi

for package in $("$srcdir/tools/download-buttons.sh" "$tag" --files); do
  if [ ! -f "$files/$package" ]; then
    echo "$package is missing" >&2
    exit 1
  fi
done

{
  echo "$notes" | awk '/^### / { exit } { print }'
  "$srcdir/tools/download-buttons.sh" "$tag"
  echo
  echo "$notes" | awk '/^### / { on = 1 } on'
  echo
  echo '<details><summary>SHA-256</summary>'
  echo
  echo '```'
  (cd "$files" && sha256sum Aegisub.*)
  echo '```'
  echo
  echo '</details>'
} | sed -E \
  -e "s#(src|srcset)=\"(docs/[^\"]*)\"#\1=\"$project/raw/$tag/\2\"#g" \
  -e "s#\]\(((docs/|README|LICENCE)[^)]*)\)#]($project/blob/$tag/\1)#g"
