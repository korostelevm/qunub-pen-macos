#!/bin/sh
# Build, sign, and install qunub-pen as a login service (LaunchAgent).
set -e

DIR="$(cd "$(dirname "$0")" && pwd)"
BIN="$DIR/qunub-pen"
LABEL="com.qunub-pen.driver"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"

echo "building..."
make -C "$DIR"

echo "ad-hoc signing (stable identity for permission grants)..."
codesign -s - -f "$BIN"

echo "installing LaunchAgent -> $PLIST"
mkdir -p "$HOME/Library/LaunchAgents"
cat > "$PLIST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key><string>$LABEL</string>
    <key>ProgramArguments</key>
    <array>
        <string>$BIN</string>
        <string>--tablet</string>
    </array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><true/>
    <key>StandardOutPath</key><string>/tmp/qunub-pen.log</string>
    <key>StandardErrorPath</key><string>/tmp/qunub-pen.log</string>
</dict>
</plist>
EOF

launchctl unload "$PLIST" 2>/dev/null || true
launchctl load "$PLIST"

cat <<EOF

Installed and started.

One-time step: grant permissions to the binary
  $BIN
in  System Settings > Privacy & Security  under BOTH:
  - Input Monitoring   (to read the pen's HID reports)
  - Accessibility      (to post the corrected pen/cursor events)
(Use the + button; in the file picker press Cmd-Shift-G and paste the path above.
 macOS may also prompt you automatically on first run.)

Then restart the service:
  launchctl kickstart -k gui/\$(id -u)/$LABEL

Logs:      /tmp/qunub-pen.log
Uninstall: ./uninstall.sh
EOF
