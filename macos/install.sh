#!/bin/bash
set -eu
cd "$(dirname "$0")"
./build.sh
app="$HOME/Applications/AnyMoon.app"
mkdir -p "$HOME/Applications"
if [[ -e "$app" ]] && [[ "$(defaults read "$app/Contents/Info" CFBundleIdentifier)" != com.reddawn.anymoon ]]; then
    echo "Another app occupies $app." >&2
    exit 1
fi
rsync -a --delete .build/AnyMoon.app/ "$app/"
codesign --verify --deep --strict "$app"

cli_target="$app/Contents/MacOS/AnyMoon"
if [[ -d /opt/homebrew/bin && -w /opt/homebrew/bin ]]; then
    ln -sf "$cli_target" /opt/homebrew/bin/anymoon
    printf 'Installed %s (CLI: /opt/homebrew/bin/anymoon)\n' "$app"
else
    mkdir -p "$HOME/.local/bin"
    ln -sf "$cli_target" "$HOME/.local/bin/anymoon"
    printf 'Installed %s (CLI: %s/.local/bin/anymoon)\n' "$app" "$HOME"
fi
