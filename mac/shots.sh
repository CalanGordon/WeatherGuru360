#!/bin/sh
# mac/shots.sh [xbox-ip]
#
# Fetches the screenshots the app took on its last run into shots/, which git ignores: the app writes each frame it
# is asked for, with Y, or takes by itself a few seconds in, as shot_<n>.jpg beside the .xex, and names it in its log.
# They are how anyone who can't see the television sees what the console drew.
#
# Leave the app first: Aurora's FTP server only runs while Aurora is on screen.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,8s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
make_tmp
xbox_config "${1:-}"
ftp_check

log="${XBOX_XEX%.xex}.log"
ftp_curl --max-time 60 -o "$TMP/app.log" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/$log" 2>"$TMP/ftp.err" ||
	die "no $XBOX_APPS_DIR/$REPO/$log on the console ($(cat "$TMP/ftp.err")): launch the app from Aurora once, and leave it with Back"
# The log names each file as "shot: wrote shot_03.jpg, 1280x720, <why>". The console writes CR LF line ends.
tr -d '\r' <"$TMP/app.log" | sed -n 's/^.*shot: wrote \(shot_[0-9][0-9]*\.jpg\), \(.*\)$/\1 \2/p' >"$TMP/shots.txt"
[ -s "$TMP/shots.txt" ] || die "the last run's log names no screenshots: in the app, press Y, or stay a few seconds"

mkdir -p "$ROOT/shots"
rm -f "$ROOT"/shots/shot_*.jpg
count=0
while read -r name what; do
	if ftp_curl --max-time 60 -o "$ROOT/shots/$name" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/$name" 2>"$TMP/ftp.err"; then
		say "shots/$name: $what"
		count=$((count + 1))
	else
		warn "couldn't fetch $name ($(cat "$TMP/ftp.err"))"
	fi
done <"$TMP/shots.txt"
[ "$count" -gt 0 ] || die "no screenshot could be fetched"
