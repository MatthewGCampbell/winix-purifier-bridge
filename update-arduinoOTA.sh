#!/bin/zsh
# Replace the crashing Intel-only arduinoOTA 1.3.0 (bundled with the AVR core)
# with the official arduinoOTA 1.4.1 Apple-silicon build, keeping a backup.
set -e
URL="https://github.com/arduino/arduinoOTA/releases/download/1.4.1/arduinoOTA_1.4.1_macOS_ARM64.tar.gz"
DEST="$HOME/Library/Arduino15/packages/arduino/tools/arduinoOTA/1.3.0/bin"
WORK="$(mktemp -d)"

echo "Downloading arduinoOTA 1.4.1 (Apple silicon)..."
curl -fL -o "$WORK/ota.tgz" "$URL"
tar xzf "$WORK/ota.tgz" -C "$WORK"
NEW="$(find "$WORK" -name arduinoOTA -type f | head -1)"
[ -n "$NEW" ] || { echo "arduinoOTA binary not found in archive"; exit 1; }
file "$NEW"

[ -f "$DEST/arduinoOTA.bak" ] || cp "$DEST/arduinoOTA" "$DEST/arduinoOTA.bak"
cp "$NEW" "$DEST/arduinoOTA"
chmod +x "$DEST/arduinoOTA"
echo "Installed. Version check:"
"$DEST/arduinoOTA" -version
rm -rf "$WORK"
