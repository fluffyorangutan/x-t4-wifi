#!/bin/sh
# uninstall.sh · stop the user launch agent and remove its plist.
# Leaves the ledger, the log, the installed binary and the inbox as they are.
set -eu

label=x-t4-wifi.collect
plist="$HOME/Library/LaunchAgents/$label.plist"
uid=$(id -u)

launchctl bootout "gui/$uid/$label" 2>/dev/null && echo "agent    stopped" || echo "agent    was not loaded"
if [ -f "$plist" ]; then
	rm "$plist"
	echo "plist    removed · $plist"
fi
