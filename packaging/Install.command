#!/bin/bash
# Installs RefDeck for the current user and clears the macOS download quarantine.
set -e
cd "$(dirname "$0")"
NAME="RefDeck"
VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"; AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"
mkdir -p "$VST3_DIR" "$AU_DIR"
rm -rf "$VST3_DIR/$NAME.vst3" "$AU_DIR/$NAME.component"
cp -R "$NAME.vst3" "$VST3_DIR/"; cp -R "$NAME.component" "$AU_DIR/"
xattr -dr com.apple.quarantine "$VST3_DIR/$NAME.vst3" "$AU_DIR/$NAME.component" 2>/dev/null || true
killall -9 AudioComponentRegistrar 2>/dev/null || true
echo ""; echo "Installed RefDeck (VST3 + AU). Quit and reopen your DAW to rescan."
