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
	rm -f "$tmp/duplicate" "$tmp/input" "$tmp/error" "$tmp/inner" "$tmp/outer"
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
sample() {
	case "$1" in
	MEDIUM) printf '%s\n' 'pwd | cat' ;;
	HIGH) printf '%s\n' 'reboot' ;;
	esac
}
check() {
	printf '%s\n' "${4:-$(sample "$1")}" >"$tmp/input"
	inner safeterm-check -t %0 <"$tmp/input" 2>"$tmp/error" &
	pid=$!
	wait_for "$1 RISK"
	wait_for 'Execute (Y)'
	if [ "$#" -ge 6 ]; then
		wait_for "$4"
		wait_for "$5"
		wait_for "$6"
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

# These strings go only to safeterm-check. The target pane runs sleep.
printf 'pwd\n' | inner safeterm-check -t %0
printf 'rm sample\n' | inner safeterm-check -t %0
wait_for 'SafeTerm [LOW]: File deletion'
check MEDIUM y 0 'chmod 777 sample' 'Broad permission change' 'Multiple files may become accessible'
check HIGH n 1 'reboot' 'System power operation' 'Running tasks may stop'
check HIGH n 1 'echo ok | reboot' 'System power operation' 'Running tasks may stop'
check HIGH n 1 'rm "/etc/a b"' 'Deletion of a system path' 'Removing system files'
check MEDIUM n 1 'echo "$HOME"' 'Complex shell syntax' 'Shell expansion'
for input in 'echo "unfinished' '   ' 'a\nb' 'a\000b'; do
	if printf '%b\n' "$input" | inner safeterm-check -t %0 2>"$tmp/error"; then
		exit 1
	fi
	grep -q 'SafeTerm:' "$tmp/error"
done

# Keep the original request pending while a duplicate is rejected.
sample MEDIUM >"$tmp/input"
inner safeterm-check -t %0 <"$tmp/input" 2>"$tmp/error" &
pid=$!
wait_for 'MEDIUM RISK'
if sample HIGH | inner safeterm-check -t %0 2>"$tmp/duplicate"; then
	exit 1
fi
grep -q 'pane already awaiting approval' "$tmp/duplicate"
wait_for 'MEDIUM RISK'
inner set -p safe-term off
rc=0
wait "$pid" || rc=$?
test "$rc" -eq 1
grep -q cancelled "$tmp/error"
inner set -p safe-term on

# Lose the requesting CLI itself, then verify the pane accepts new checks.
"$TEST_TMUX" -S "$tmp/inner" -f /dev/null safeterm-check -t %0 \
    <"$tmp/input" 2>"$tmp/error" &
pid=$!
wait_for 'MEDIUM RISK'
kill -KILL "$pid"
wait "$pid" 2>/dev/null || :
n=0
while outer capturep -p | grep -Fq 'MEDIUM RISK'; do
	n=$((n + 1))
	test "$n" -le 50 || exit 1
	sleep 0.1
done
check HIGH n 1

# Only harmless commands are submitted to a real Bash Readline session.
inner new-window -n readline 'exec bash --noprofile --norc -i'
inner set -p safe-term on
outer send-keys "source '$PWD/../safeterm.bash' && echo READY_TO_''CHECK" Enter
wait_for READY_TO_CHECK
outer send-keys 'echo "quoted "words' Enter
wait_for 'quoted words'
outer send-keys 'echo APPROVED_""LINE | cat' Enter
wait_for 'MEDIUM RISK'
if inner capturep -p | grep -qx APPROVED_LINE; then exit 1; fi
outer send-keys y
wait_for APPROVED_LINE
outer send-keys 'echo CANCELLED_""LINE | cat' Enter
wait_for 'MEDIUM RISK'
outer send-keys n
outer send-keys 'echo FINISHED_""CHECK' Enter
wait_for FINISHED_CHECK
if inner capturep -p | grep -qx CANCELLED_LINE; then exit 1; fi
inner select-window -t :0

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

resize_to() {
	outer resize-window -x "$1" -y "$2"
	n=0
	until [ "$(inner display-message -p '#{window_width}x#{window_height}')" = "${1}x$(($2 - 1))" ]; do
		n=$((n + 1))
		test "$n" -le 50 || exit 1
		sleep 0.1
	done
}
start_check() {
	printf '%s\n' "$1" >"$tmp/input"
	inner safeterm-check -t %0 <"$tmp/input" 2>"$tmp/error" &
	pid=$!
}
expect_cancel() {
	rc=0
	wait "$pid" || rc=$?
	test "$rc" -eq 1
	grep -q cancelled "$tmp/error"
}

# A 7-row window can show two detail rows at a time.
resize_to 80 8
start_check 'pwd | cat'
wait_for 'Up/Down 1-2/'
wait_for 'Command: pwd | cat'
outer send-keys y Down
wait_for 'Up/Down 2-3/'
outer send-keys Up
wait_for 'Up/Down 1-2/'
outer send-keys PageDown
wait_for 'Execute (Y)'
wait_for 'Potential impact'
outer send-keys PageUp
wait_for 'Scroll for more'
outer send-keys PageDown
wait_for 'Execute (Y)'
outer send-keys y
wait "$pid"

# Long input at the short IDE size must remain fully reviewable.
resize_to 115 10
start_check "echo $(printf '%0140d' 0) | cat"
wait_for 'Scroll for more'
outer send-keys PageDown
wait_for 'Execute (Y)'
wait_for 'Potential impact'
outer send-keys n
expect_cancel

# Full and compact layouts on either side of the height boundary.
resize_to 100 16
start_check 'pwd | cat'
wait_for 'Execute (Y)'
if outer capturep -p | grep -Fq 'Command:'; then exit 1; fi
outer send-keys n
expect_cancel
resize_to 100 15
start_check 'pwd | cat'
wait_for 'Command: pwd | cat'
outer send-keys n
expect_cancel

# At most seven terminal rows, or too narrow for a dialog.
resize_to 32 7
start_check 'reboot'
wait_for 'HIGH Y/N'
outer send-keys Y
wait "$pid"
resize_to 115 3
start_check 'reboot'
wait_for 'HIGH Y/N'
wait_for 'System power operation'
outer send-keys N
expect_cancel
resize_to 115 2
start_check 'pwd | cat'
wait_for 'MEDIUM Y/N'
outer send-keys y
wait "$pid"
for key in Enter Escape C-c; do
	start_check 'pwd | cat'
	wait_for 'MEDIUM Y/N'
	outer send-keys "$key"
	expect_cancel
done

# Minimum widths include both choices. Never approve a truncated prompt.
resize_to 10 4
start_check 'pwd | cat'
wait_for 'MEDIUM Y/N'
outer send-keys y
wait "$pid"
resize_to 8 12
start_check 'reboot'
wait_for 'HIGH Y/N'
outer send-keys n
expect_cancel
resize_to 7 4
if sample HIGH | inner safeterm-check -t %0 2>"$tmp/error"; then
	exit 1
fi
grep -q 'cannot display risk and Y/N' "$tmp/error"

# Disconnect the attached approval client while the requester waits.
resize_to 100 30
sample HIGH >"$tmp/input"
inner safeterm-check -t %0 <"$tmp/input" 2>"$tmp/error" &
pid=$!
wait_for 'HIGH RISK'
outer kill-server
rc=0
wait "$pid" || rc=$?
test "$rc" -eq 1
grep -q cancelled "$tmp/error"
inner has-session
