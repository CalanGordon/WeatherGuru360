#!/bin/sh
# mac/watch-build.sh [--rebuild] [--no-deploy] [xbox-ip]
#
# After a push: finds the GitHub Actions build of the commit you are on, prints where it is until it finishes, and, if
# it passed, runs mac/deploy.sh to copy the new default.xex to the console. A notification says how it ended, with the
# run's address; a failed build's log, up to its first error, goes to the terminal.
#
# --rebuild starts a new build of the commit first, for when its last one failed for a reason outside the code, such
# as the toolchain release not being there yet. --no-deploy stops after the build.
# The GitHub token comes from the macOS Keychain, through git's credential helper.
set -eu
. "$(dirname "$0")/lib.sh"

deploy=1
rebuild=0
ip=
for arg in "$@"; do
	case "$arg" in
	--no-deploy) deploy=0 ;;
	--rebuild) rebuild=1 ;;
	-h | --help)
		sed -n '2,10s/^# \{0,1\}//p' "$0"
		exit 0
		;;
	-*) die "unknown option $arg" ;;
	*) ip=$arg ;;
	esac
done

repo_init
make_tmp
commit=$(git -C "$ROOT" rev-parse HEAD)
short=$(printf '%s' "$commit" | cut -c1-7)
[ -n "$(git -C "$ROOT" branch -r --contains "$commit" 2>/dev/null)" ] ||
	die "commit $short isn't on GitHub yet: push it, or run mac/ship.sh, which pushes first"

if [ "$rebuild" = 1 ]; then
	branch=$(git -C "$ROOT" symbolic-ref --short -q HEAD) || die "you are on no branch (a detached HEAD): check one out first"
	[ "$(git -C "$ROOT" rev-parse -q --verify "origin/$branch" 2>/dev/null)" = "$commit" ] ||
		die "$branch on GitHub isn't at $short: push first, or run mac/ship.sh --rebuild"
	say "Starting a new build of $short in $SLUG"
	start_workflow "$BUILD_WORKFLOW" "$branch"
else
	say "Looking for the build of $short in $SLUG"
	waited=0
	until RUN_ID=$(newest_run "$BUILD_WORKFLOW" "head_sha=$commit") && [ -n "$RUN_ID" ]; do
		[ "$waited" -lt 180 ] ||
			die "no build of $short started within 3 minutes: see https://github.com/$SLUG/actions (are Actions enabled for the repository?)"
		sleep 5
		waited=$((waited + 5))
	done
fi

if ! watch_run "$RUN_ID"; then
	notify "$REPO: build failed" "The build of $short ended as $RUN_CONCLUSION. $RUN_URL"
	die "the build of $short ended as $RUN_CONCLUSION: $RUN_URL (once its cause is fixed outside the code, mac/ship.sh --rebuild builds the same commit again)"
fi

if [ "$deploy" = 0 ]; then
	notify "$REPO: build passed" "default.xex of $short is on the release 'latest'. $RUN_URL"
	exit 0
fi

if EXPECT_COMMIT=$commit "$MAC_DIR/deploy.sh" ${ip:+"$ip"}; then
	notify "$REPO: built and on the Xbox" "default.xex of $short is deployed: launch it from Aurora. $RUN_URL"
else
	notify "$REPO: built, but not deployed" "The build of $short passed; copying it to the Xbox failed. $RUN_URL"
	die "the build passed, but the deploy failed: fix what it says above, then run mac/deploy.sh"
fi
