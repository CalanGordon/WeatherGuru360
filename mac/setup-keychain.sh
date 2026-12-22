#!/bin/sh
# mac/setup-keychain.sh [ftp-user]
#
# Once: stores the password of the console's FTP server in your macOS login Keychain, where mac/deploy.sh and
# mac/log.sh read it with `security find-internet-password`. macOS's own `security` asks for it, so it never passes
# through this script, a file or your shell history. Run it again to change it.
#
# The user is xboxftp, Aurora's default, unless you give another here; then also put XBOX_FTP_USER=<user> in mac/.env.
# Without a Keychain item the scripts use Aurora's default password, so this is only needed once you have changed it,
# which is worth doing: FTP on the console can replace any file on it.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,10s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

user=${1:-${XBOX_FTP_USER:-$(env_value XBOX_FTP_USER)}}
user=${user:-xboxftp}

say "The password of the console's FTP user '$user' goes into your login Keychain, as the item '$KEYCHAIN_SERVER'."
say "Type it at macOS's prompt below; it isn't shown."
# -w last, without a value, has security itself ask for the password.
security add-internet-password -U -s "$KEYCHAIN_SERVER" -a "$user" -r "ftp " -l "Xbox 360 FTP ($user)" \
	-j "The console's FTP password, for mac/deploy.sh" -w
security find-internet-password -s "$KEYCHAIN_SERVER" -a "$user" -r "ftp " >/dev/null 2>&1 ||
	die "the Keychain item wasn't stored"
say "Stored. mac/deploy.sh reads it from now on."
