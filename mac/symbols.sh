#!/bin/sh
# mac/symbols.sh <address>...
#
# Names the function each address is in, for the return addresses the app's guard logs of a fault
# ("guard: called from 82012340 ...", src/guard_watch.c): .github/workflows/build.yml publishes where each of the
# app's functions starts on the release "latest" as symbols.txt, the toolchain's nm over the build's ELF. The
# addresses are only right for the build that logged them, so read a fault's lines before pushing another build.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help | "")
	sed -n '2,7s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
make_tmp

gh_api /releases/tags/latest >"$TMP/release.json" 2>"$TMP/api.err" ||
	die "$SLUG has no release 'latest' to fetch ($(cat "$TMP/api.err")): has a build passed yet? https://github.com/$SLUG/actions"
url=""
i=0
while name=$(json "$TMP/release.json" "assets.$i.name"); do
	if [ "$name" = "symbols.txt" ]; then
		url=$(json "$TMP/release.json" "assets.$i.url") || die "the release 'latest' gives no address for $name"
	fi
	i=$((i + 1))
done
[ -n "$url" ] || die "the release 'latest' holds no symbols.txt: https://github.com/$SLUG/releases/tag/latest"
gh_download "$url" "$TMP/symbols.txt" 2>"$TMP/download.err" || die "couldn't fetch symbols.txt ($(cat "$TMP/download.err"))"
if info=$(json "$TMP/release.json" body); then
	printf '%s\n' "$info" | sed -n 's/^- commit: \[`\([0-9a-f]*\)`\].*$/symbols of the build of commit \1/p'
fi

# nm -n lists "address type name" in the order of the addresses: an address is in the last function that starts at
# or before it. Eight hex digits compare as text, which the x keeps awk from reading as a number.
for address in "$@"; do
	wanted=$(printf '%s' "$address" | tr 'A-F' 'a-f' | sed 's/^0x//')
	case "$wanted" in
	*[!0-9a-f]* | "") warn "$address isn't an address"; continue ;;
	esac
	awk -v wanted="$wanted" '
		BEGIN { while (length(wanted) < 8) wanted = "0" wanted }
		length($1) == 8 { last = $1 }
		$2 ~ /^[tTwW]$/ && length($1) == 8 && ("x" $1) <= ("x" wanted) { start = $1; name = $3 }
		END {
			if (name == "" || ("x" wanted) > ("x" last)) print wanted ": outside the app"
			else print wanted ": " name " (starts at " start ")"
		}' "$TMP/symbols.txt"
done
