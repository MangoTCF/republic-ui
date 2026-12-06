#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
output=build/workshop/republic-ui
plugins="$output/content/tesmioloader/plugins"
mkdir -p "$plugins"
cp build/republic_ui.dll "$plugins/"
cp LICENSE "$output/content/LICENSE.txt"
cp README.md README.ru.md MODDING-API.md "$output/content/"
cp workshop/* "$output/"
git archive --format=zip --prefix=republic-ui/ -o "$output/content/source.zip" HEAD
printf 'Upload content from %s\n' "$output/content"
