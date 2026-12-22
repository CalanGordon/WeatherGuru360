#!/bin/sh
# mac/deploy.sh [xbox-ip]
#
# Fetches default.xex from this repository's "latest" release, which .github/workflows/build.yml publishes, and copies
# it to the console over FTP: Hdd1:\Apps\<repository name>\default.xex. The repository's name comes from the git
# remote, so this works unchanged in a copy of the template.
#
# The console's address is the argument, else XBOX_IP in the environment, else XBOX_IP in mac/.env, which git ignores.
# The FTP password comes from the macOS Keychain (mac/setup-keychain.sh), else it's Aurora's default.
# EXPECT_COMMIT, which mac/watch-build.sh sets, makes it refuse a build of any other commit.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,10s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
[ "${#REPO}" -le "$FATX_NAME_MAX" ] ||
	die "the console's folder would be named '$REPO', ${#REPO} characters, and FATX takes $FATX_NAME_MAX at most: rename the repository"
make_tmp
xbox_config "${1:-}"
ftp_check

# The API URL of the release asset named $1.
asset_url() {
	_i=0
	while _name=$(json "$TMP/release.json" "assets.$_i.name"); do
		if [ "$_name" = "$1" ]; then
			json "$TMP/release.json" "assets.$_i.url"
			return
		fi
		_i=$((_i + 1))
	done
	return 1
}

say "Fetching the latest build of $SLUG"
gh_api /releases/tags/latest >"$TMP/release.json" 2>"$TMP/api.err" ||
	die "$SLUG has no release 'latest' to fetch ($(cat "$TMP/api.err")): has a build passed yet? https://github.com/$SLUG/actions"
xex_url=$(asset_url "$XBOX_XEX") || die "the release 'latest' holds no $XBOX_XEX: https://github.com/$SLUG/releases/tag/latest"
info_url=$(asset_url build.txt) || die "the release 'latest' holds no build.txt: https://github.com/$SLUG/releases/tag/latest"
gh_download "$info_url" "$TMP/build.txt" || die "couldn't download build.txt"
gh_download "$xex_url" "$TMP/$XBOX_XEX" || die "couldn't download $XBOX_XEX"

# build.txt is the workflow's record of the build: the commit it built, and the .xex's SHA-256.
commit=$(sed -n 's/^commit=//p' "$TMP/build.txt")
want=$(sed -n 's/^sha256=//p' "$TMP/build.txt")
have=$(openssl dgst -sha256 -r "$TMP/$XBOX_XEX" | cut -d' ' -f1)
[ -n "$want" ] && [ "$have" = "$want" ] ||
	die "the downloaded $XBOX_XEX isn't the one build.txt describes (a build may be publishing right now: try again in a minute)"
short=$(printf '%s' "$commit" | cut -c1-7)
bytes=$(wc -c <"$TMP/$XBOX_XEX" | tr -d ' ')
if [ -n "${EXPECT_COMMIT:-}" ] && [ "$commit" != "$EXPECT_COMMIT" ]; then
	die "the latest build is of commit $short, not $(printf '%s' "$EXPECT_COMMIT" | cut -c1-7): another build published after it"
fi
head=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || true)
[ "$commit" = "$head" ] || warn "the latest build is of commit $short, which isn't your HEAD"
say "Got $XBOX_XEX: commit $short, $bytes bytes, built $(sed -n 's/^built=//p' "$TMP/build.txt")"

dest="ftp://$XBOX_IP/$XBOX_APPS_DIR/$REPO/$XBOX_XEX"
say "Copying it to $XBOX_IP, $XBOX_APPS_DIR/$REPO/$XBOX_XEX (password from $FTP_PASS_FROM)"
ftp_curl --ftp-create-dirs -T "$TMP/$XBOX_XEX" "$dest" 2>"$TMP/ftp.err" ||
	die "the upload failed: $(cat "$TMP/ftp.err"). If the app is running on the console, leave it first: an open .xex can't be replaced."

# Where the server gives sizes, see that all of it arrived.
remote=$(ftp_curl --max-time 30 -I "$dest" 2>/dev/null | sed -n 's/^[Cc]ontent-[Ll]ength: *//p' | tr -d '\r')
if [ -n "$remote" ] && [ "$remote" != "$bytes" ]; then
	die "the console holds $remote bytes of $XBOX_XEX, not $bytes: run mac/deploy.sh again"
fi

say "Deployed. In Aurora, launch it from Hdd1:\\Apps\\$REPO\\$XBOX_XEX and leave it with B or Back;"
say "then mac/log.sh prints the log it wrote beside itself."
