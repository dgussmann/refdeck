#!/bin/bash
# Installs RefDeck and RefDeck Send (VST3 + AU) for the current user, the RefDeck Setup script for Ableton Live,
# and clears the macOS download quarantine. Quit your DAW first.
set -e
cd "$(dirname "$0")"
VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"; AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"
mkdir -p "$VST3_DIR" "$AU_DIR"
for NAME in "RefDeck" "RefDeck Send"; do
  # delete first: overwriting a signed plug-in in place can stop macOS from loading it
  rm -rf "$VST3_DIR/$NAME.vst3" "$AU_DIR/$NAME.component"
  cp -R "$NAME.vst3" "$VST3_DIR/"; cp -R "$NAME.component" "$AU_DIR/"
  xattr -dr com.apple.quarantine "$VST3_DIR/$NAME.vst3" "$AU_DIR/$NAME.component" 2>/dev/null || true
done
# Ableton Live: the RefDeck Setup control surface script (places / removes RefDeck Send for you)
SCRIPTS="$HOME/Music/Ableton/User Library/Remote Scripts"
mkdir -p "$SCRIPTS"
rm -rf "$SCRIPTS/RefDeckSetup"
cp -R RefDeckSetup "$SCRIPTS/"
xattr -dr com.apple.quarantine "$SCRIPTS/RefDeckSetup" 2>/dev/null || true
killall -9 AudioComponentRegistrar 2>/dev/null || true
echo ""
echo "Installed RefDeck and RefDeck Send (VST3 + AU), and the RefDeck Setup script for Live."
echo "Reopen your DAW and rescan plug-ins."
echo "In Live: Settings > Link, Tempo & MIDI > Control Surface: RefDeckSetup (Input: None, Output: None)."
