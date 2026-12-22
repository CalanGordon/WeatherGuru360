#!/bin/sh
# mac/log.sh [xbox-ip]
#
# Prints the log the app wrote on the console: xsdk names it after the .xex and puts it beside it, so it is
# Hdd1:\Apps\<repository name>\default.log. The log is how anyone who can't see the screen knows what the app did:
# its PASS and FAIL lines, each failed call with its status, and "exit: status <n>" as the last line of a clean end.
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
	die "no $XBOX_APPS_DIR/$REPO/$log on the console ($(cat "$TMP/ftp.err")): launch the app from Aurora once, and leave it with B or Back"
# The console writes CR LF line ends.
tr -d '\r' <"$TMP/app.log"
