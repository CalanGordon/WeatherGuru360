#!/bin/sh
# mac/setup-ion-token.sh
#
# Once: stores a Cesium ion access token in your macOS login Keychain, as the item 'weatherguru360-cesium-ion'.
# Cesium ion's free Community account streams Google's Photorealistic 3D Tiles, the photographed 3D cities and
# terrain of Google Earth, with no Google account and no card: sign up at https://ion.cesium.com/signup, open
# "Access Tokens" and copy the default token. macOS's own `security` asks for it, so it never passes through this
# script, a file, your shell history or a chat. Run it again to change it.
#
# The token is yours alone: Cesium's terms give the free account to one person, for personal use, and it is never
# committed. Cesium counts 1,000 starts of the 3D tiles a month on that account.
set -eu
. "$(dirname "$0")/lib.sh"

ION_ITEM=weatherguru360-cesium-ion

case "${1:-}" in
-h | --help)
	sed -n '2,11s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

say "The Cesium ion access token goes into your login Keychain, as the item '$ION_ITEM'."
say "Paste it at macOS's prompt below and press Return; it isn't shown."
# -w last, without a value, has security itself ask for the token.
security add-generic-password -U -s "$ION_ITEM" -a token -l "Cesium ion token (WeatherGuru360)" \
	-j "A Cesium ion access token, for Google's 3D tiles in WeatherGuru360" -w
security find-generic-password -s "$ION_ITEM" -a token >/dev/null 2>&1 || die "the Keychain item wasn't stored"
say "Stored."
