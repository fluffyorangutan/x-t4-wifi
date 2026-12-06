#!/bin/sh
# test_home.sh · home mode gate H4 (send-on), H5 (kill during a copy), H6 (card check),
# and the fix round items 1 to 6.
# usage: tests/test_home.sh SCRATCH_DIR [BINARY]   (BINARY default build/x-t4-wifi)
# Scratch folders only. Never the real inbox, Proton or ssd. No camera.
# --state keeps the real lock and ledger out of it. --no-notify: no alerts, the
# exact notification body is printed as a `mark` line and the tests assert on it.
# H6 mounts a small exFAT disk image in the scratch folder as a second device.
set -u
T=${1:?scratch dir}
B=${2:-$(cd "$(dirname "$0")/.." && pwd)/build/x-t4-wifi}
[ -x "$B" ] || { echo "no binary $B"; exit 2; }
rm -rf "$T/h"; mkdir -p "$T/h"; T="$T/h"
S=$T/state; IN=$T/inbox; P=$T/proton/photos; D=$T/ssd/photos
mkdir -p "$S" "$IN/SAMPLE-PRESET" "$P" "$D"
fails=0
ok()   { echo "pass  $1"; }
bad()  { echo "FAIL  $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
sha()  { shasum -a 256 "$1" | cut -c1-64; }
run()  { "$B" --state "$S" --out "$IN" --no-notify "$@"; }
lines() { grep -vc '^#' "$1" 2>/dev/null || echo 0; }
mark() { grep '^mark     ' "$1" | sed 's/^mark     //'; }        # the exact notification body
nomark() { ! grep -q '^mark' "$1"; }

# a camera file in the inbox, its date as the file date, and its `saved` ledger line
mk() { # name subdir bytes YYYYMMDDhhmm.ss [ledger name]
	f="$IN/$2/$1"; [ "$2" = . ] && f="$IN/$1"
	head -c "$3" /dev/urandom > "$f"; touch -t "$4" "$f"
	d=$(echo "$4" | sed 's/^\(........\)\(....\)\.\(..\)$/\1T\2\3/')
	printf '%s\t%s\t%s\tsaved\t20261119T160000\n' "${5:-$1}" "$3" "$d" >> "$S/ledger.tsv"
}
printf '#floor\t20261119T000000\n' > "$S/ledger.tsv"
printf 'proton\t%s\nssd\t%s\n' "$P" "$D" > "$S/send-on.conf"
mk DSCF0001.JPG SAMPLE-PRESET 3000000 202611191506.51
mk DSCF0002.JPG . 2500000 202611191510.42
printf 'DSCF0009.JPG\t100\t20261119T090000\tseeded\t20261119T160000\n' >> "$S/ledger.tsv"

echo "H4 · send-on"
run --send-on > "$T/h4a.log"; cat "$T/h4a.log"
check "mark is exactly: send-on · sent 4" "[ \"\$(mark $T/h4a.log)\" = 'send-on · sent 4' ]"
check "proton DSCF0001 hash equal" "[ \"\$(sha $P/2026/2026-11-19/DSCF0001.JPG)\" = \"\$(sha $IN/SAMPLE-PRESET/DSCF0001.JPG)\" ]"
check "ssd DSCF0002 hash equal" "[ \"\$(sha $D/2026/2026-11-19/DSCF0002.JPG)\" = \"\$(sha $IN/DSCF0002.JPG)\" ]"
check "copy keeps the camera date" "[ \"\$(stat -f %m $D/2026/2026-11-19/DSCF0002.JPG)\" = \"\$(stat -f %m $IN/DSCF0002.JPG)\" ]"
check "sent.tsv has 4 lines" "[ \$(lines $S/sent.tsv) -eq 4 ]"
check "seeded line not sent" "[ ! -e $P/2026/2026-11-19/DSCF0009.JPG ]"
check "inbox untouched (2 files)" "[ \$(find $IN -type f | wc -l) -eq 2 ]"
run --send-on > "$T/h4b.log"; cat "$T/h4b.log"
check "second run: no mark" "nomark $T/h4b.log"
check "second run adds 0 lines" "[ \$(lines $S/sent.tsv) -eq 4 ]"

mk DSCF0003.JPG SAMPLE-PRESET 2000000 202611191520.00
mkdir -p "$P/2026/2026-11-19"; head -c 2000000 /dev/urandom > "$P/2026/2026-11-19/DSCF0003.JPG"
before=$(sha "$P/2026/2026-11-19/DSCF0003.JPG")
run --send-on > "$T/h4c.log"; cat "$T/h4c.log"
check "clash: mark is exactly: send-on · sent 1 · clash 1" "[ \"\$(mark $T/h4c.log)\" = 'send-on · sent 1 · clash 1' ]"
check "clash file not written" "[ \"\$(sha $P/2026/2026-11-19/DSCF0003.JPG)\" = '$before' ]"
check "fix 6: the clash is one clash line in sent.tsv" "[ \$(grep -c 'clash\$' $S/sent.tsv) -eq 1 ] && grep -q \"^DSCF0003.JPG.*proton.*clash\$\" $S/sent.tsv"
run --send-on > "$T/h4c2.log"; cat "$T/h4c2.log"
check "fix 6: the clash is told once, not again" "nomark $T/h4c2.log && ! grep -q '^clash' $T/h4c2.log"

# fix 6: an inbox NAME-1.EXT goes on under NAME-1.EXT
head -c 1200000 /dev/urandom > "$IN/DSCF0006.JPG"; touch -t 202611191530.00 "$IN/DSCF0006.JPG"
mk DSCF0006-1.JPG . 1300000 202611191531.00 DSCF0006.JPG
run --send-on > "$T/h4h.log"; cat "$T/h4h.log"
check "fix 6: NAME-1.JPG sent as NAME-1.JPG on both" "[ \"\$(sha $P/2026/2026-11-19/DSCF0006-1.JPG)\" = \"\$(sha $IN/DSCF0006-1.JPG)\" ] && [ -f $D/2026/2026-11-19/DSCF0006-1.JPG ]"
check "fix 6: no DSCF0006.JPG made in a place" "[ ! -e $P/2026/2026-11-19/DSCF0006.JPG ] && [ ! -e $D/2026/2026-11-19/DSCF0006.JPG ]"
check "fix 6: mark is exactly: send-on · sent 2" "[ \"\$(mark $T/h4h.log)\" = 'send-on · sent 2' ]"

# fix 4: another time zone. found by name and size, the date is logged, no missing
mk DSCF0007.JPG SAMPLE-PRESET 900000 202611191540.00
TZ=America/New_York run --send-on > "$T/h4i.log"; cat "$T/h4i.log"
check "fix 4: other TZ: the file is sent" "[ -f $P/2026/2026-11-19/DSCF0007.JPG ] && grep -q 'sent 2 ' $T/h4i.log"
check "fix 4: other TZ: a date line is logged" "grep -q '^date     .*DSCF0007.JPG' $T/h4i.log"
check "fix 4: other TZ: nothing missing" "grep -q 'missing 0' $T/h4i.log"
printf 'DSCF0008.JPG\t777\t20261119T150000\tsaved\t20261119T160000\n' >> "$S/ledger.tsv"
run --send-on > "$T/h4j.log"; cat "$T/h4j.log"
check "fix 4: a file not in the inbox: mark is exactly: send-on · missing 1" "[ \"\$(mark $T/h4j.log)\" = 'send-on · missing 1' ]"
sed -i '' '/^DSCF0008.JPG/d' "$S/ledger.tsv"

# SSD away: a root that is missing, and one under /Volumes that is not mounted
printf 'proton\t%s\nssd\t%s\n' "$P" "$T/gone/photos" > "$S/send-on.conf"
mk DSCF0004.JPG . 1000000 202611201030.00
run --send-on > "$T/h4e.log"; cat "$T/h4e.log"
check "missing SSD root: mark is exactly: send-on · sent 1 · ssd 1 waiting" "[ \"\$(mark $T/h4e.log)\" = 'send-on · sent 1 · ssd 1 waiting' ]"
check "missing root not created" "[ ! -e $T/gone ]"
check "proton still sent" "[ -f $P/2026/2026-11-20/DSCF0004.JPG ]"
printf 'ssd\t/Volumes/x-t4-wifi-no-such-disk/photos\n' > "$S/send-on.conf"
run --send-on > "$T/h4f.log"; cat "$T/h4f.log"
check "unmounted /Volumes root: waiting 1, nothing to tell" "grep -q 'ssd 1 waiting' '$T/h4f.log' && nomark $T/h4f.log"
check "/Volumes root not created" "[ ! -e /Volumes/x-t4-wifi-no-such-disk ]"
mkdir -p "$T/gone/photos"
printf 'proton\t%s\nssd\t%s\n' "$P" "$T/gone/photos" > "$S/send-on.conf"
run --send-on > "$T/h4g.log"; cat "$T/h4g.log"
check "SSD back: mark is exactly: send-on · sent 1" "[ \"\$(mark $T/h4g.log)\" = 'send-on · sent 1' ] && [ -f $T/gone/photos/2026/2026-11-20/DSCF0004.JPG ]"

# fix 9: a place name outside [a-z0-9-]{1,16} refuses the file
printf 'proton\t%s\nS\"sd\t%s\n' "$P" "$D" > "$S/send-on.conf"
run --send-on > "$T/h4k.log"; cat "$T/h4k.log"
check "fix 9: bad name: refused, send-on off, nothing sent" "grep -q '^refused .*line 2 · send-on off' $T/h4k.log && ! grep -q '^sent' $T/h4k.log"

echo "H5 · kill during a send-on copy"
printf 'proton\t%s\nssd\t%s\n' "$P" "$D" > "$S/send-on.conf"
mk DSCF0005.JPG . 1500000000 202611201100.00
"$B" --state "$S" --out "$IN" --no-notify --send-on > "$T/h5a.log" 2>&1 &
pid=$!
# wait for the temp file to appear in the first place, then kill mid copy
i=0; while [ $i -lt 400 ] && ! ls -a "$P/2026/2026-11-20" 2>/dev/null | grep -q 'part$'; do sleep 0.05; i=$((i + 1)); done
sleep 0.2; kill -9 "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
cat "$T/h5a.log"
ls -la "$P/2026/2026-11-20" | grep -E 'DSCF0005|part' || true
check "no file under the real name after the kill" "[ ! -e $P/2026/2026-11-20/DSCF0005.JPG ] && [ ! -e $D/2026/2026-11-20/DSCF0005.JPG ]"
check "no sent line for it" "! grep -q '^DSCF0005' $S/sent.tsv"
check "a half temp file was left (the kill landed mid copy)" "ls -a $P/2026/2026-11-20 | grep -q '^\.x-t4-wifi-.*\.part$'"
run --send-on > "$T/h5b.log"; cat "$T/h5b.log"
check "next run: stale temp removed" "grep -q '^stale    removed' '$T/h5b.log'"
check "next run: both copies done, hash equal" "[ \"\$(sha $P/2026/2026-11-20/DSCF0005.JPG)\" = \"\$(sha $IN/DSCF0005.JPG)\" ] && [ \"\$(sha $D/2026/2026-11-20/DSCF0005.JPG)\" = \"\$(sha $IN/DSCF0005.JPG)\" ]"
check "no temp left" "! ls -a $P/2026/2026-11-20 $D/2026/2026-11-20 | grep -q part"
rm -f "$IN/DSCF0005.JPG" "$P/2026/2026-11-20/DSCF0005.JPG" "$D/2026/2026-11-20/DSCF0005.JPG"

echo "H6 · card check"
# ssd on its own device: a scratch exFAT image (fix 2 needs two devices)
IMG=$T/ssd.dmg; M=$T/img
mkdir -p "$M"
hdiutil create -size 600m -fs ExFAT -volname xt4h6 -o "$IMG" >/dev/null 2>&1
hdiutil attach "$IMG" -mountpoint "$M" -nobrowse >/dev/null 2>&1 || { bad "exFAT image attach"; exit 1; }
trap 'hdiutil detach "$M" >/dev/null 2>&1' EXIT
DB=$M/photos; mkdir -p "$DB/2026/2026-11-19"
conf_ok() { printf 'proton\t%s\nssd\t%s\n' "$P" "$DB" > "$S/send-on.conf"; }
conf_ok
C=$T/card; F=$C/DCIM/100_FUJI; mkdir -p "$F" "$P/_card/100_FUJI"
head -c 400000 /dev/urandom > "$F/DSCF2900.JPG"
head -c 900000 /dev/urandom > "$F/DSCF2900.RAF"
head -c 700000 /dev/urandom > "$F/DSCF2901.MOV"
head -c 4096 /dev/urandom > "$F/._DSCF2900.JPG"
touch -t 202611191200.00 "$F"/*
cp -p "$F/DSCF2900.JPG" "$F/DSCF2900.RAF" "$F/DSCF2901.MOV" "$P/_card/100_FUJI/"
cp -p "$F/DSCF2900.JPG" "$F/DSCF2900.RAF" "$DB/2026/2026-11-19/"
cp -p "$F/DSCF2901.MOV" "$DB/2026/2026-11-19/renamed.MOV"
snap() { find "$C" -print0 | xargs -0 stat -f '%N %z %m %p' | sort; }
s0=$(snap)
run --card-check "$C" > "$T/h6a.log"; rc=$?; cat "$T/h6a.log"
check "all present: mark is exactly: card · safe, exit 0" "[ $rc -eq 0 ] && [ \"\$(mark $T/h6a.log)\" = 'card · safe' ]"
check "3 card files checked (._ file skipped)" "grep -q 'files 3 · safe 3' '$T/h6a.log'"
s1=$(snap)
check "scratch card identical before and after a check (names, sizes, mtimes, modes)" "[ \"\$s0\" = \"\$s1\" ]"
mv "$DB/2026/2026-11-19/DSCF2900.RAF" "$T/raf.keep"
run --card-check "$C" > "$T/h6b.log"; rc=$?; cat "$T/h6b.log"
check "one missing on ssd: mark is exactly: card · 1 not safe, exit 1" "[ $rc -eq 1 ] && [ \"\$(mark $T/h6b.log)\" = 'card · 1 not safe' ]"
check "the file is named in the log" "grep -q '^notsafe  DCIM/100_FUJI/DSCF2900.RAF · ssd no' '$T/h6b.log'"
mv "$T/raf.keep" "$DB/2026/2026-11-19/DSCF2900.RAF"

echo "fix 3 · card files are never served from the cache"
run --card-check "$C" > "$T/f3a.log"; tail -2 "$T/f3a.log"
check "fix 3: card file paths are not in the hash cache" "! grep -q \"^$C/\" $S/hash-cache.tsv"
cp -p "$F/DSCF2900.JPG" "$T/jpg.keep"
printf 'XXXX' | dd of="$F/DSCF2900.JPG" bs=1 seek=1000 conv=notrunc 2>/dev/null; touch -t 202611191200.00 "$F/DSCF2900.JPG"
run --card-check "$C" > "$T/f3b.log"; rc=$?; cat "$T/f3b.log"
check "fix 3: card content changed, same size and mtime: card · 1 not safe" "[ $rc -eq 1 ] && [ \"\$(mark $T/f3b.log)\" = 'card · 1 not safe' ]"
cp -p "$T/jpg.keep" "$F/DSCF2900.JPG"
cp -p "$DB/2026/2026-11-19/DSCF2900.RAF" "$T/braf.keep"
printf 'XXXX' | dd of="$DB/2026/2026-11-19/DSCF2900.RAF" bs=1 seek=1000 conv=notrunc 2>/dev/null; touch -t 202611191200.00 "$DB/2026/2026-11-19/DSCF2900.RAF"
run --card-check "$C" --full > "$T/f3c.log"; rc=$?; cat "$T/f3c.log"
check "fix 3: --full: a changed place file is caught (not safe)" "[ $rc -eq 1 ] && grep -q 'DSCF2900.RAF · ssd no' $T/f3c.log"
cp -p "$T/braf.keep" "$DB/2026/2026-11-19/DSCF2900.RAF"

echo "fix 1 · read errors and an empty card never give safe"
mkdir -p "$C/DCIM/101_FUJI"; head -c 50000 /dev/urandom > "$C/DCIM/101_FUJI/DSCF3000.RAF"; chmod 000 "$C/DCIM/101_FUJI"
run --card-check "$C" > "$T/f1a.log"; rc=$?; cat "$T/f1a.log"
check "fix 1: unreadable folder: card · read failed, exit 2" "[ $rc -eq 2 ] && [ \"\$(mark $T/f1a.log)\" = 'card · read failed' ]"
chmod 755 "$C/DCIM/101_FUJI"; rm -rf "$C/DCIM/101_FUJI"
chmod 000 "$F/DSCF2901.MOV"
run --card-check "$C" > "$T/f1b.log"; rc=$?; cat "$T/f1b.log"
check "fix 1: unreadable file: card · read failed, exit 2" "[ $rc -eq 2 ] && [ \"\$(mark $T/f1b.log)\" = 'card · read failed' ]"
chmod 644 "$F/DSCF2901.MOV"
E=$T/emptycard; mkdir -p "$E/DCIM/100_FUJI"; touch "$E/DCIM/100_FUJI/._DSCF0001.JPG"
run --card-check "$E" > "$T/f1c.log"; rc=$?; cat "$T/f1c.log"
check "fix 1: no photo files: card · empty, exit 2" "[ $rc -eq 2 ] && [ \"\$(mark $T/f1c.log)\" = 'card · empty' ]"

echo "fix 2 · the verdict needs proton and ssd, two devices, apart"
printf 'proton\t%s\n' "$P" > "$S/send-on.conf"
run --card-check "$C" > "$T/f2a.log"; rc=$?; cat "$T/f2a.log"
check "fix 2: only proton named: card · config, exit 2" "[ $rc -eq 2 ] && [ \"\$(mark $T/f2a.log)\" = 'card · config' ]"
printf 'proton\t%s\nbackup\t%s\n' "$P" "$DB" > "$S/send-on.conf"
run --card-check "$C" > "$T/f2b.log"; rc=$?
check "fix 2: ssd not named: card · config" "[ $rc -eq 2 ] && [ \"\$(mark $T/f2b.log)\" = 'card · config' ]"
printf 'proton\t%s\nssd\t%s\n' "$P" "$D" > "$S/send-on.conf"
run --card-check "$C" > "$T/f2c.log"; rc=$?; cat "$T/f2c.log"
check "fix 2: both roots on one device: card · config" "[ $rc -eq 2 ] && [ \"\$(mark $T/f2c.log)\" = 'card · config' ]"
printf 'proton\t%s\nssd\t%s\n' "$T" "$DB" > "$S/send-on.conf"
run --card-check "$C" > "$T/f2d.log"; rc=$?; cat "$T/f2d.log"
check "fix 2: ssd root inside the proton root: card · config" "[ $rc -eq 2 ] && [ \"\$(mark $T/f2d.log)\" = 'card · config' ] && grep -q 'inside' $T/f2d.log"
printf 'proton\t%s\nSSD\t%s\n' "$P" "$DB" > "$S/send-on.conf"
run --card-check "$C" > "$T/f2e.log"; rc=$?; cat "$T/f2e.log"
check "fix 9: a bad name: card · config" "[ $rc -eq 2 ] && [ \"\$(mark $T/f2e.log)\" = 'card · config' ]"
printf 'proton\t%s\nssd\t/Volumes/x-t4-wifi-no-such-disk/photos\n' "$P" > "$S/send-on.conf"
run --card-check "$C" > "$T/h6c.log"; rc=$?; cat "$T/h6c.log"
check "ssd away: mark is exactly: card · ssd away, exit 4" "[ $rc -eq 4 ] && [ \"\$(mark $T/h6c.log)\" = 'card · ssd away' ]"
conf_ok

echo "fix 5 · a card that changes during the check is never safe"
head -c 300000000 /dev/urandom > "$F/DSCF2902.MOV"; touch -t 202611191200.00 "$F/DSCF2902.MOV"
cp -p "$F/DSCF2902.MOV" "$P/_card/100_FUJI/"; cp -p "$F/DSCF2902.MOV" "$DB/2026/2026-11-19/"
run --card-check "$C" --full > "$T/f5.log" 2>&1 &
pid=$!
i=0; while [ $i -lt 400 ] && ! grep -q 'entries before' "$T/f5.log" 2>/dev/null; do sleep 0.02; i=$((i + 1)); done
head -c 10 /dev/urandom > "$C/new-during-check.txt"
wait "$pid"; rc=$?; cat "$T/f5.log"
check "fix 5: changed during the check: card · changed, exit 2" "[ $rc -eq 2 ] && [ \"\$(mark $T/f5.log)\" = 'card · changed' ]"
rm -f "$C/new-during-check.txt"

check "card file count (5)" "[ \$(find $F -type f | wc -l) -eq 5 ]"
check "the tool said unchanged on a quiet card" "grep -q 'unchanged' '$T/h6a.log' && grep -q 'unchanged' '$T/h6b.log'"
check "hash cache written (place files)" "[ -s $S/hash-cache.tsv ]"

echo
[ "$fails" -eq 0 ] && echo "pass · 0 failed" || echo "FAIL · $fails failed"
exit "$fails"
