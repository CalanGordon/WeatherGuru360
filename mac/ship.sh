#!/bin/sh
# mac/ship.sh [--rebuild] [--no-deploy] [xbox-ip]
#
# The whole loop in one command: pushes the branch you are on, follows its build on GitHub Actions, and copies the new
# default.xex to the console (mac/watch-build.sh, then mac/deploy.sh). Commit first: only commits ship.
# --rebuild builds the commit again even though nothing new was pushed; --no-deploy stops after the build.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,6s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
branch=$(git -C "$ROOT" symbolic-ref --short -q HEAD) || die "you are on no branch (a detached HEAD): check one out first"
if [ -n "$(git -C "$ROOT" status --porcelain)" ]; then
	warn "there are uncommitted changes, which this doesn't ship"
fi

say "Pushing $branch to $SLUG"
git -C "$ROOT" push -u origin "$branch"
exec "$MAC_DIR/watch-build.sh" "$@"
