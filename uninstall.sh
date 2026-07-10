#!/bin/sh
# Completely remove qunub-pen. Leaves nothing behind but the source you cloned.
set -e

LABEL="com.qunub-pen.driver"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
UID_="$(id -u)"

echo "stopping and unloading the service..."
launchctl bootout "gui/$UID_/$LABEL" 2>/dev/null || true
launchctl unload "$PLIST" 2>/dev/null || true
pkill -f qunub-pen 2>/dev/null || true

echo "removing files..."
rm -f "$PLIST"
rm -f /tmp/qunub-pen.log
rm -f "$HOME/.pendriver.cal"

cat <<EOF

Removed:
  - LaunchAgent:  $PLIST
  - log:          /tmp/qunub-pen.log
  - calibration:  ~/.pendriver.cal
  - any running qunub-pen process

The built binary is still in this folder (delete the folder to remove it).

Optional: revoke the permissions you granted, under
  System Settings > Privacy & Security > Input Monitoring  and  Accessibility
by removing "qunub-pen" from each list. (macOS keeps these entries until you
remove them; this tool cannot revoke them for you.)
EOF
