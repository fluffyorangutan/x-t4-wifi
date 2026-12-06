#!/bin/sh
# install.sh · put x-t4-wifi in its fixed place and start the user launch agent (D-008).
# No sudo. User domain only. Run from the repo: tools/install.sh
# Only this script replaces ~/.local/x-t4-wifi/x-t4-wifi. A rebuild in build/ does not.
set -eu

label=x-t4-wifi.collect
root=$(cd "$(dirname "$0")/.." && pwd)
src="$root/build/x-t4-wifi"
dest_dir="$HOME/.local/x-t4-wifi"
dest="$dest_dir/x-t4-wifi"
plist="$HOME/Library/LaunchAgents/$label.plist"
log="$HOME/Library/Logs/x-t4-wifi.log"
uid=$(id -u)

[ "$uid" -ne 0 ] || { echo "no root" >&2; exit 1; }
[ -x "$src" ] || { echo "build first: cmake -S . -B build && cmake --build build" >&2; exit 1; }

mkdir -p "$dest_dir" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"

# copy and sign only when the build changed. the same binary keeps the same
# signature, so the firewall entry stays good (risk 2).
new_sum=$(shasum -a 256 "$src" | cut -c1-64)
old_sum=$(cat "$dest_dir/source.sha256" 2>/dev/null || true)
if [ "$new_sum" != "$old_sum" ] || [ ! -x "$dest" ]; then
	tmp="$dest_dir/.x-t4-wifi.new"
	cp "$src" "$tmp"
	codesign --force --sign - --identifier x-t4-wifi "$tmp"
	mv -f "$tmp" "$dest"
	echo "$new_sum" > "$dest_dir/source.sha256"
	echo "binary   new · $dest"
else
	echo "binary   same · $dest"
fi

# send-on places (D-017). written once; an existing file is never changed.
# the tool never creates a root: a root that is missing counts as away.
# edit the file after install: the ssd line is a placeholder for your own disk.
conf="$dest_dir/send-on.conf"
if [ ! -e "$conf" ]; then
	# both lines always. a root that is missing now is `away` until it exists.
	proton=$(ls -d "$HOME"/Library/CloudStorage/ProtonDrive-*-folder 2>/dev/null | head -n 1)
	[ -n "$proton" ] || proton="$HOME/Library/CloudStorage/ProtonDrive-ADDRESS-folder"
	{
		echo "# place <tab> root · one per line · the photos folder of each place"
		printf 'proton\t%s/photos\n' "$proton"
		printf 'ssd\t/Volumes/ssd/photos\n'
	} > "$conf"
	echo "send-on  new · $conf"
else
	echo "send-on  kept · $conf"
fi

# tether (P1, D-020). both written once; an existing file is never changed.
# home: the gateway mac of this network. the daemon announces only when it sees this mac.
home_file="$dest_dir/home"
if [ ! -e "$home_file" ]; then
	gw=$(route -n get default 2>/dev/null | awk '/gateway:/{print $2}')
	mac=$([ -n "$gw" ] && /usr/sbin/arp -n "$gw" 2>/dev/null | awk '{for (i = 1; i < NF; i++) if ($i == "at") print $(i + 1)}' | head -n 1)
	case "$mac" in
	*:*:*:*:*:*) echo "$mac" > "$home_file"; echo "home     new · $mac · $home_file" ;;
	*) echo "home     none · no gateway mac found · the daemon stays silent" >&2 ;;
	esac
else
	echo "home     kept · $home_file"
fi
# the card number offset from the P0 live run (D-020): valid for that card and day only.
# every card read checks it and writes a new one when the card says so.
off_file="$dest_dir/tether-offset"
if [ ! -e "$off_file" ]; then
	echo 533 > "$off_file"
	echo "offset   new · 533 · $off_file"
else
	echo "offset   kept · $(cat "$off_file") · $off_file"
fi

cat > "$plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key>
	<string>$label</string>
	<key>ProgramArguments</key>
	<array>
		<string>$dest</string>
		<string>--daemon</string>
	</array>
	<key>EnvironmentVariables</key>
	<dict>
		<key>HOME</key>
		<string>$HOME</string>
	</dict>
	<key>RunAtLoad</key>
	<true/>
	<key>KeepAlive</key>
	<true/>
	<key>ThrottleInterval</key>
	<integer>30</integer>
	<key>StandardOutPath</key>
	<string>$log</string>
	<key>StandardErrorPath</key>
	<string>$log</string>
</dict>
</plist>
EOF
plutil -lint "$plist" >/dev/null

launchctl bootout "gui/$uid/$label" 2>/dev/null || true
# wait until the old agent is really gone (up to 15 s), else bootstrap can fail
i=0
while launchctl print "gui/$uid/$label" >/dev/null 2>&1; do
	i=$((i + 1))
	[ "$i" -le 15 ] || { echo "old agent still loaded after 15 s" >&2; exit 1; }
	sleep 1
done
launchctl bootstrap "gui/$uid" "$plist"
echo "agent    $label · gui/$uid"
launchctl print "gui/$uid/$label" | grep -E '^\s*(state|path|program) =' || true
