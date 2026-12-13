#!/bin/sh
# Capture the actual approval client's screen from a second tmux server.
set -eu
cd "$(dirname "$0")"
TEST_TMUX=${TEST_TMUX:-$(readlink -f ../tmux)}
tmp=$(mktemp -d)
inner() { "$TEST_TMUX" -S "$tmp/inner" -f /dev/null "$@"; }
outer() { "$TEST_TMUX" -S "$tmp/outer" -f /dev/null "$@"; }
cleanup() {
	inner kill-server 2>/dev/null || :
	outer kill-server 2>/dev/null || :
	rm -f "$tmp/input" "$tmp/error" "$tmp/inner" "$tmp/outer"
	rmdir "$tmp"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

inner new -d 'sleep 90'
inner set -p safe-term on
outer new -d -x 100 -y 30 "unset TMUX; exec '$TEST_TMUX' -S '$tmp/inner' attach"
wait_for() {
	n=0
	until outer capturep -p | grep -Fq "$1"; do
		n=$((n + 1))
		if [ "$n" -gt 50 ]; then
			outer capturep -p
			exit 1
		fi
		sleep 0.1
	done
}
n=0
until [ -n "$(inner list-clients)" ]; do
	n=$((n + 1))
	test "$n" -le 50 || exit 1
	sleep 0.1
done
check() {
	printf 'echo SAFETERM_TEST_%s\n' "$1" >"$tmp/input"
	inner safeterm-check -t %0 <"$tmp/input" 2>"$tmp/error" &
	pid=$!
	if [ "${4-}" = status ]; then
		wait_for "$1 Y/N"
	else
		wait_for "$1 RISK"
		wait_for 'Execute (Y)'
	fi
	case "$2" in
	close) inner display-popup -C ;;
	*) outer send-keys "$2" ;;
	esac
	rc=0
	wait "$pid" || rc=$?
	test "$rc" -eq "$3"
}
check MEDIUM y 0
check HIGH Y 0
check MEDIUM n 1
check HIGH N 1
check HIGH Enter 1
check HIGH Escape 1
check HIGH C-c 1
check HIGH close 1

# A short IDE terminal leaves nine rows after the status line.
outer resize-window -x 115 -y 10
n=0
until [ "$(inner display-message -p '#{window_height}')" = 9 ]; do
	n=$((n + 1))
	test "$n" -le 50 || exit 1
	sleep 0.1
done
check MEDIUM y 0
check HIGH N 1

# Leave only one or two content rows above the approval prompt.
for rows in 1 2; do
	outer resize-window -x 115 -y "$((rows + 1))"
	n=0
	until [ "$(inner display-message -p '#{window_height}')" = "$rows" ]; do
		n=$((n + 1))
		test "$n" -le 50 || exit 1
		sleep 0.1
	done
	check MEDIUM y 0 status
	check HIGH N 1 status
	check HIGH Y 0 status
	check MEDIUM Enter 1 status
done
