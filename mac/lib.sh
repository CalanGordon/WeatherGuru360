# Shared by the scripts in mac/: sourced, never run. POSIX sh, and only what macOS itself ships: git, curl, plutil,
# security, osascript, openssl, awk, sed. No Homebrew, no Python, no gh. (CLAUDE.md, "The split".)

# Never trace from here on: a trace would print the GitHub token and the FTP password.
{ set +x; } 2>/dev/null

MAC_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$MAC_DIR/.." && pwd)

BUILD_WORKFLOW=build.yml
TOOLCHAIN_WORKFLOW=toolchain.yml
# Where apps go on the console, as its FTP server names the hard disk: Hdd1:\Apps\<name>\.
XBOX_APPS_DIR=Hdd1/Apps
XBOX_XEX=default.xex
# The Keychain item mac/setup-keychain.sh makes for the FTP password. Not the console's address, so the item outlives
# a change of address.
KEYCHAIN_SERVER=xbox360
# FATX, the console's file system, takes names of 42 characters at most.
FATX_NAME_MAX=42

say() { printf '%s\n' "$*"; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die() {
	printf 'error: %s\n' "$*" >&2
	exit 1
}

# A folder for this run's downloads, removed when the script ends.
make_tmp() {
	TMP=$(mktemp -d "${TMPDIR:-/tmp}/x360.XXXXXX") || die "couldn't make a temporary folder"
	trap 'rm -rf "$TMP"' EXIT
	trap 'exit 130' INT TERM
}

# SLUG (owner/name), OWNER and REPO, read from the git remote, so the scripts work unchanged in a copy of the template.
repo_init() {
	git -C "$ROOT" rev-parse --git-dir >/dev/null 2>&1 ||
		die "git doesn't work in $ROOT: run 'git status' there to see why"
	_url=$(git -C "$ROOT" remote get-url origin 2>/dev/null) || die "this checkout has no git remote named origin"
	case "$_url" in
	*github.com[:/]*) ;;
	*) die "the remote origin isn't a GitHub repository" ;;
	esac
	# https://github.com/owner/name.git, git@github.com:owner/name.git and ssh://git@github.com/owner/name alike.
	SLUG=$(printf '%s\n' "$_url" | sed -E -e 's#^.*github\.com[:/]+##' -e 's#/+$##' -e 's#\.git$##')
	OWNER=${SLUG%%/*}
	REPO=${SLUG#*/}
	case "$REPO" in
	'' | */*) die "couldn't read owner/name from the remote origin" ;;
	esac
	unset _url
}

# One value out of a JSON file, by plutil's key path (workflow_runs.0.id); fails when it isn't there or is null.
json() { plutil -extract "$2" raw -o - "$1" 2>/dev/null; }

# --- GitHub ---------------------------------------------------------------------------------------------------------

# The GitHub token, from git's credential helper: the first push stored it in the macOS Keychain (README.md, "GitHub
# token"). Empty when there is none; public repositories then still work, at GitHub's 60 requests an hour. The token
# only ever sits in this shell variable and in curl's standard input: never print it, export it, or pass it as an
# argument, where ps would show it.
_GH_TOKEN=
_GH_TOKEN_READ=
github_token() {
	[ -z "$_GH_TOKEN_READ" ] || return 0
	_GH_TOKEN_READ=1
	_GH_TOKEN=$(printf 'protocol=https\nhost=github.com\n\n' |
		GIT_TERMINAL_PROMPT=0 GIT_ASKPASS=/usr/bin/false SSH_ASKPASS=/usr/bin/false \
			git -C "$ROOT" credential fill 2>/dev/null |
		sed -n 's/^password=//p')
}

have_github_token() {
	github_token
	[ -n "$_GH_TOKEN" ]
}

# The request headers, for curl -H @-. Call github_token first: this runs in a pipeline's subshell.
_gh_headers() {
	if [ -n "$_GH_TOKEN" ]; then
		printf 'Authorization: Bearer %s\n' "$_GH_TOKEN"
	fi
	printf 'Accept: %s\n' "$1"
}

# gh_api <path under /repos/owner/name, or a full api.github.com URL> [curl options]: the response's body on stdout.
# Fails on an HTTP error. The token goes to api.github.com alone.
gh_api() {
	_gh_path=$1
	shift
	case "$_gh_path" in
	https://api.github.com/*) _gh_url=$_gh_path ;;
	/*) _gh_url="https://api.github.com/repos/$SLUG$_gh_path" ;;
	*) die "gh_api: not a GitHub API path: $_gh_path" ;;
	esac
	github_token
	_gh_headers application/vnd.github+json |
		curl -sS -f -L --connect-timeout 15 --max-time 120 -H @- "$@" "$_gh_url"
}

# gh_download <a release asset's API URL> <file>. curl doesn't pass the token on to the host GitHub redirects to.
gh_download() {
	case "$1" in
	https://api.github.com/*) ;;
	*) die "gh_download: not a GitHub API URL" ;;
	esac
	github_token
	_gh_headers application/octet-stream |
		curl -sS -f -L --connect-timeout 15 --retry 2 -H @- -o "$2" "$1"
}

# --- GitHub Actions runs --------------------------------------------------------------------------------------------

# With a token, 5,000 requests an hour; without, 60, which a run's status alone every 75 s stays under.
poll_seconds() {
	if have_github_token; then
		say 10
	else
		say 75
	fi
}

# newest_run <workflow file> [query]: the id of the workflow's newest run, or nothing.
newest_run() {
	gh_api "/actions/workflows/$1/runs?per_page=1${2:+&$2}" >"$TMP/runs.json" 2>/dev/null || return 1
	json "$TMP/runs.json" workflow_runs.0.id
}

# start_workflow <workflow file> <branch> [inputs, a JSON object]: starts the workflow on the branch as it is on GitHub,
# as its Run workflow button does, and sets RUN_ID to the new run.
start_workflow() {
	have_github_token ||
		die "starting a workflow needs your GitHub token, which git stores in the Keychain at the first push (README.md, \"GitHub token\")"
	case "$2" in
	*[\"\\]*) die "can't start a workflow on a branch with a quote or a backslash in its name" ;;
	esac
	[ -n "$(git -C "$ROOT" branch -r --list "origin/$2")" ] || die "the branch $2 isn't on GitHub yet: push it first"
	_inputs=${3:-}
	[ -n "$_inputs" ] || _inputs='{}'
	_before=$(newest_run "$1" "event=workflow_dispatch" || true)
	gh_api "/actions/workflows/$1/dispatches" -X POST -H "Content-Type: application/json" \
		-d "{\"ref\":\"$2\",\"inputs\":$_inputs}" >/dev/null 2>"$TMP/api.err" ||
		die "GitHub didn't start $1 ($(cat "$TMP/api.err")): the token needs Actions: read and write, and $2 on GitHub must hold .github/workflows/$1"
	_waited=0
	until RUN_ID=$(newest_run "$1" "event=workflow_dispatch") && [ -n "$RUN_ID" ] && [ "$RUN_ID" != "$_before" ]; do
		[ "$_waited" -lt 120 ] || die "the run didn't appear within 2 minutes: see https://github.com/$SLUG/actions"
		sleep 4
		_waited=$((_waited + 4))
	done
}

# The job and step a run is in, as "job / step", from the jobs of run $1.
current_step() {
	gh_api "/actions/runs/$1/jobs?per_page=30" >"$TMP/jobs.json" 2>/dev/null || return 0
	_j=0
	while _js=$(json "$TMP/jobs.json" "jobs.$_j.status"); do
		if [ "$_js" = in_progress ]; then
			_jn=$(json "$TMP/jobs.json" "jobs.$_j.name" || true)
			_s=0
			while _ss=$(json "$TMP/jobs.json" "jobs.$_j.steps.$_s.status"); do
				if [ "$_ss" = in_progress ]; then
					printf '%s / %s' "$_jn" "$(json "$TMP/jobs.json" "jobs.$_j.steps.$_s.name" || true)"
					return 0
				fi
				_s=$((_s + 1))
			done
			printf '%s' "$_jn"
			return 0
		fi
		_j=$((_j + 1))
	done
}

# Each failed job of run $1: its name, the step that failed, and its log up to the first error.
show_failure() {
	gh_api "/actions/runs/$1/jobs?per_page=30" >"$TMP/jobs.json" 2>/dev/null || return 0
	_j=0
	while json "$TMP/jobs.json" "jobs.$_j.status" >/dev/null; do
		if [ "$(json "$TMP/jobs.json" "jobs.$_j.conclusion" || true)" = failure ]; then
			_jn=$(json "$TMP/jobs.json" "jobs.$_j.name" || true)
			_jid=$(json "$TMP/jobs.json" "jobs.$_j.id" || true)
			_sn=
			_s=0
			while json "$TMP/jobs.json" "jobs.$_j.steps.$_s.status" >/dev/null; do
				if [ "$(json "$TMP/jobs.json" "jobs.$_j.steps.$_s.conclusion" || true)" = failure ]; then
					_sn=$(json "$TMP/jobs.json" "jobs.$_j.steps.$_s.name" || true)
					break
				fi
				_s=$((_s + 1))
			done
			say "Failed: $_jn${_sn:+ / $_sn}"
			if [ -n "$_jid" ] && gh_api "/actions/jobs/$_jid/logs" >"$TMP/job.log" 2>/dev/null; then
				say "---- its log, up to the first error:"
				awk '{ sub(/^[0-9-]+T[0-9:.]+Z /, ""); line[NR] = $0 }
					/##\[error\]/ && !hit { hit = NR }
					END {
						if (!hit) hit = NR
						first = hit > 60 ? hit - 60 : 1
						for (i = first; i <= hit; i++) print line[i]
					}' "$TMP/job.log"
				say "----"
			else
				say "(the job's log needs a token with Actions: read; see README.md, \"GitHub token\")"
			fi
		fi
		_j=$((_j + 1))
	done
}

# watch_run <run id>: prints where the run is until it completes, then sets RUN_URL and RUN_CONCLUSION. Succeeds if the
# run did; a failed run's log goes to the terminal.
watch_run() {
	_poll=$(poll_seconds)
	_start=$(date +%s)
	_last=
	_last_at=0
	RUN_URL="https://github.com/$SLUG/actions/runs/$1"
	RUN_CONCLUSION=unknown
	say "Watching $RUN_URL"
	while :; do
		if gh_api "/actions/runs/$1" >"$TMP/run.json" 2>/dev/null; then
			_status=$(json "$TMP/run.json" status || true)
			if [ "$_status" = completed ]; then
				RUN_CONCLUSION=$(json "$TMP/run.json" conclusion || say unknown)
				break
			fi
			_where=
			if [ "$_poll" -le 30 ]; then
				_where=$(current_step "$1")
			fi
			_line="${_status:-waiting}${_where:+: $_where}"
			_now=$(date +%s)
			# A line when the step changes, and one every five minutes while it doesn't.
			if [ "$_line" != "$_last" ] || [ $((_now - _last_at)) -ge 300 ]; then
				printf '[%s] %s (%s min)\n' "$(date +%H:%M:%S)" "$_line" $(((_now - _start) / 60))
				_last=$_line
				_last_at=$_now
			fi
		fi
		sleep "$_poll"
	done
	_took=$(($(date +%s) - _start))
	say "Run $RUN_CONCLUSION after $((_took / 60)) min $((_took % 60)) s"
	if [ "$RUN_CONCLUSION" = success ]; then
		return 0
	fi
	show_failure "$1"
	return 1
}

# --- macOS ----------------------------------------------------------------------------------------------------------

# notify <title> <message>: a notification in the corner of the screen and in Notification Centre.
notify() {
	osascript - "$1" "$2" <<'EOF' >/dev/null 2>&1 || true
on run argv
	display notification (item 2 of argv) with title (item 1 of argv) sound name "Glass"
end run
EOF
}

# --- The console ----------------------------------------------------------------------------------------------------

# One setting out of mac/.env, which is read, never run.
env_value() {
	[ -f "$MAC_DIR/.env" ] || return 0
	sed -n -E "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$MAC_DIR/.env" | tail -n 1 | tr -d "\"' \t\r"
}

# xbox_config [address]: XBOX_IP from the argument, else the environment, else mac/.env; FTP_USER; and FTP_PASS from
# the Keychain, else Aurora's default.
xbox_config() {
	XBOX_IP=${1:-${XBOX_IP:-$(env_value XBOX_IP)}}
	[ -n "$XBOX_IP" ] ||
		die "no Xbox address: pass it as an argument, or put XBOX_IP=... in mac/.env (cp mac/.env.example mac/.env)"
	printf '%s\n' "$XBOX_IP" | grep -Eq '^[0-9]{1,3}(\.[0-9]{1,3}){3}$' ||
		die "'$XBOX_IP' isn't an IPv4 address such as 192.168.1.50: Aurora shows the console's on its home screen"
	FTP_USER=${XBOX_FTP_USER:-$(env_value XBOX_FTP_USER)}
	FTP_USER=${FTP_USER:-xboxftp}
	if FTP_PASS=$(security find-internet-password -s "$KEYCHAIN_SERVER" -a "$FTP_USER" -r "ftp " -w 2>/dev/null) &&
		[ -n "$FTP_PASS" ]; then
		FTP_PASS_FROM="the Keychain"
	else
		FTP_PASS=xboxftp
		FTP_PASS_FROM="Aurora's default, as the Keychain holds none (mac/setup-keychain.sh)"
	fi
}

# A value quoted for a curl config file.
_curl_quote() { printf '%s' "$1" | sed 's/[\\"]/\\&/g'; }

# ftp_curl <curl options and an ftp:// URL>: curl on the console's FTP server. The login goes in on standard input, so
# ps never shows it. Aurora's server takes passive transfers through PASV.
ftp_curl() {
	printf 'user = "%s:%s"\n' "$(_curl_quote "$FTP_USER")" "$(_curl_quote "$FTP_PASS")" |
		curl -K - -sS --connect-timeout 10 --disable-epsv "$@"
}

# Fails with what to do when the console's FTP server can't be reached or refuses the login.
ftp_check() {
	_rc=0
	ftp_curl --max-time 30 -o /dev/null "ftp://$XBOX_IP/" 2>"$TMP/ftp.err" || _rc=$?
	case "$_rc" in
	0) return 0 ;;
	67) die "the console's FTP server refused the login for '$FTP_USER' (password from $FTP_PASS_FROM): store the right one with mac/setup-keychain.sh" ;;
	7 | 28) die "no FTP server answers at $XBOX_IP: is the console on, showing Aurora, and at that address? (Aurora's FTP server only runs while Aurora is on screen.)" ;;
	*) die "FTP to $XBOX_IP failed (curl $_rc): $(cat "$TMP/ftp.err")" ;;
	esac
}
