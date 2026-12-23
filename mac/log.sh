#!/bin/sh
# mac/log.sh [xbox-ip]
#
# Prints the log the app wrote on the console: xsdk names it after the .xex and puts it beside it, so it is
# Hdd1:\Apps\<repository name>\default.log. The log is how anyone who can't see the screen knows what the app did:
# its PASS and FAIL lines, each failed call with its status, and "exit: status <n>" as the last line of a clean end.
# After it come the last lines of guard.log, if there is one: what the app kept of the runs that stopped or were left
# without a word, as each new run overwrites the log.
#
# Leave the app first: Aurora's FTP server only runs while Aurora is on screen.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,10s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
make_tmp
xbox_config "${1:-}"
ftp_check

log="${XBOX_XEX%.xex}.log"
ftp_curl --max-time 60 -o "$TMP/app.log" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/$log" 2>"$TMP/ftp.err" ||
	die "no $XBOX_APPS_DIR/$REPO/$log on the console ($(cat "$TMP/ftp.err")): launch the app from Aurora once, and leave it with B or Back"
# The console writes CR LF line ends.
tr -d '\r' <"$TMP/app.log"

# What the guard kept of the runs that didn't end by themselves (src/guard_watch.c): a new run overwrites the log,
# and not this.
if ftp_curl --max-time 30 -o "$TMP/guard.log" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/guard.log" 2>/dev/null &&
	[ -s "$TMP/guard.log" ]; then
	echo
	echo "guard.log, of the runs that stopped or were left without a word, the newest last:"
	tr -d '\r' <"$TMP/guard.log" | tail -n 12
fi
