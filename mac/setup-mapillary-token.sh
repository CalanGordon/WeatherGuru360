#!/bin/sh
# mac/setup-mapillary-token.sh
#
# Once: stores a Mapillary access token in your macOS login Keychain, as the item 'weatherguru360-mapillary'.
# Mapillary's street-level photographs are what the app's view from the street is to be made of. A free
# account gives a token: sign in at https://www.mapillary.com/dashboard/developers, register an application
# there, and copy its client token. macOS's own `security` asks for it, so it never passes through this
# script, a file, your shell history or a chat. Run it again to change it.
#
# The token is yours alone and is never committed.
set -eu
. "$(dirname "$0")/lib.sh"

MAPILLARY_ITEM=weatherguru360-mapillary

case "${1:-}" in
-h | --help)
	sed -n '2,10s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

say "The Mapillary access token goes into your login Keychain, as the item '$MAPILLARY_ITEM'."
say "Paste it at macOS's prompt below and press Return; it isn't shown."
# -w last, without a value, has security itself ask for the token.
security add-generic-password -U -s "$MAPILLARY_ITEM" -a token -l "Mapillary token (WeatherGuru360)" \
	-j "A Mapillary access token, for the street photographs in WeatherGuru360" -w
security find-generic-password -s "$MAPILLARY_ITEM" -a token >/dev/null 2>&1 || die "the Keychain item wasn't stored"
say "Stored."
