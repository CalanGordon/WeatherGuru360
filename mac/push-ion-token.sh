#!/bin/sh
# mac/push-ion-token.sh [--remove] [xbox-ip]
#
# Copies the Cesium ion access token from the Keychain (mac/setup-ion-token.sh) to the console, as
# Hdd1:\Apps\<repository name>\ion.token, beside the .xex. With it there the app draws the ground from Google's
# Photorealistic 3D Tiles; without it, from EOX's satellite tiles and OpenStreetMap's buildings. --remove takes it
# off the console again. The token is never printed, never an argument of a command, and never in the repository.
#
# Leave the app first: Aurora's FTP server only runs while Aurora is on screen.
set -eu
. "$(dirname "$0")/lib.sh"

ION_ITEM=weatherguru360-cesium-ion
ION_FILE=ion.token

remove=
case "${1:-}" in
-h | --help)
	sed -n '2,9s/^# \{0,1\}//p' "$0"
	exit 0
	;;
--remove)
	remove=1
	shift
	;;
esac

repo_init
make_tmp
xbox_config "${1:-}"
ftp_check

if [ -n "$remove" ]; then
	# The command goes after a listing of the app's folder, and so names the file within it.
	ftp_curl --max-time 30 -o /dev/null -Q "-DELE $ION_FILE" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/" 2>"$TMP/ftp.err" ||
		die "couldn't take $ION_FILE off the console ($(cat "$TMP/ftp.err")): is it there?"
	say "Removed $XBOX_APPS_DIR/$REPO/$ION_FILE: the app draws EOX's tiles and OpenStreetMap's buildings again."
	exit 0
fi

# The token goes from the Keychain into a file only this user can read, in this run's own folder, which is removed
# when the script ends; curl reads it from there, as its standard input carries the FTP login.
umask 077
security find-generic-password -s "$ION_ITEM" -a token -w >"$TMP/$ION_FILE" 2>/dev/null ||
	die "the Keychain holds no Cesium ion token: store one with mac/setup-ion-token.sh"
bytes=$(wc -c <"$TMP/$ION_FILE" | tr -d ' ')
[ "$bytes" -ge 16 ] || die "the Keychain's Cesium ion token is only $bytes bytes long: store it again with mac/setup-ion-token.sh"

say "Copying the Cesium ion token to $XBOX_IP, $XBOX_APPS_DIR/$REPO/$ION_FILE (FTP password from $FTP_PASS_FROM)"
ftp_curl --ftp-create-dirs -T "$TMP/$ION_FILE" "ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/$ION_FILE" 2>"$TMP/ftp.err" ||
	die "the upload failed: $(cat "$TMP/ftp.err"). If the app is running on the console, leave it first."
rm -f "$TMP/$ION_FILE"
say "Done. The app reads it when it starts; mac/push-ion-token.sh --remove takes it off the console again."
