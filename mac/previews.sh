#!/bin/sh
# mac/previews.sh
#
# Fetches the frames the latest build drew with the app's own pixel shaders into previews/, which git ignores:
# .github/workflows/build.yml compiles the shaders as C++ (tests/preview.cc), draws a few views of the globe with
# them on GitHub's machine, and publishes them on the release "latest" as preview_<n>.jpg. They show how a change to
# the clouds, the ground or the air looks before the console does; they are not the console's picture.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,7s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
make_tmp

gh_api /releases/tags/latest >"$TMP/release.json" 2>"$TMP/api.err" ||
	die "$SLUG has no release 'latest' to fetch ($(cat "$TMP/api.err")): has a build passed yet? https://github.com/$SLUG/actions"

mkdir -p "$ROOT/previews"
rm -f "$ROOT"/previews/preview_*.jpg
count=0
i=0
while name=$(json "$TMP/release.json" "assets.$i.name"); do
	case "$name" in
	preview_*.jpg)
		url=$(json "$TMP/release.json" "assets.$i.url") || die "the release 'latest' gives no address for $name"
		if gh_download "$url" "$ROOT/previews/$name" 2>"$TMP/download.err"; then
			say "previews/$name"
			count=$((count + 1))
		else
			warn "couldn't fetch $name ($(cat "$TMP/download.err"))"
		fi
		;;
	esac
	i=$((i + 1))
done
[ "$count" -gt 0 ] || die "the release 'latest' holds no previews: https://github.com/$SLUG/releases/tag/latest"
if info=$(json "$TMP/release.json" body); then
	printf '%s\n' "$info" | sed -n 's/^- commit: \[`\([0-9a-f]*\)`\].*$/drawn by the build of commit \1/p'
fi
