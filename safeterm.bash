# Source from an interactive Bash inside a SafeTerm tmux pane.
[[ $- == *i* && -n ${TMUX-} && -n ${TMUX_PANE-} ]] || return 1
if ! shopt -qo emacs; then
    printf '%s\n' 'SafeTerm requires Readline emacs mode.' >&2
    return 1
fi

# Resolve once so that cd does not change which client handles the check.
__safeterm_tmux=$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)/tmux || return 1

__safeterm_check() {
    [[ -n $READLINE_LINE ]] || return 0

    # The server strips one terminating LF and handles the pane's OFF state.
    # Keep the original buffer only on success. Readline will submit an
    # empty line on cancellation, client failure or server error.
    if ! "$__safeterm_tmux" safeterm-check -t "${TMUX_PANE-}" <<< "$READLINE_LINE"; then
        READLINE_LINE=
        READLINE_POINT=0
        READLINE_MARK=0
    fi
    return 0
}

# Run the synchronous hook before returning to Readline for native submission.
bind -m emacs-standard -x '"\C-x\C-]":__safeterm_check' || return 1
bind -m emacs-standard '"\C-x\C-^":accept-line' || return 1
bind -m emacs-standard '"\C-x\C-_":operate-and-get-next' || return 1
bind -m emacs-standard '"\C-m":"\C-x\C-]\C-x\C-^"' || return 1
bind -m emacs-standard '"\C-j":"\C-x\C-]\C-x\C-^"' || return 1
bind -m emacs-standard '"\C-o":"\C-x\C-]\C-x\C-_"'
