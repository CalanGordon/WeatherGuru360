#!/bin/sh
# mac/build-log.sh [text]
#
# Prints the log of the newest build on GitHub, or only its lines that hold the text: what the build's own tools
# and tests said, such as "car:" for tools/car.c or "PASS" and "FAIL" for the checks, which a build that passes
# otherwise keeps to itself.
set -eu
. "$(dirname "$0")/lib.sh"

case "${1:-}" in
-h | --help)
	sed -n '2,6s/^# \{0,1\}//p' "$0"
	exit 0
	;;
esac

repo_init
make_tmp

run=$(newest_run build.yml) || die "$SLUG has no build to read: https://github.com/$SLUG/actions"
gh_api "/actions/runs/$run/jobs?per_page=30" >"$TMP/jobs.json" 2>"$TMP/api.err" ||
	die "couldn't read the jobs of run $run ($(cat "$TMP/api.err"))"
job=$(json "$TMP/jobs.json" jobs.0.id) || die "run $run has no job yet"
gh_api "/actions/jobs/$job/logs" >"$TMP/job.log" 2>"$TMP/api.err" ||
	die "couldn't read the log of run $run, which may still be going ($(cat "$TMP/api.err"))"
# Each line starts with the moment it was written.
if [ -n "${1:-}" ]; then
	sed 's/^[0-9-]*T[0-9:.]*Z //' "$TMP/job.log" | grep -F -- "$1" || say "No line of run $run's log holds \"$1\"."
else
	sed 's/^[0-9-]*T[0-9:.]*Z //' "$TMP/job.log"
fi
