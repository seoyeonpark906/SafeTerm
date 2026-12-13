/* SafeTerm command submission checks. */
/*
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS.
 */

#include <sys/types.h>

#include <stdlib.h>
#include <string.h>

#include "tmux.h"

#define SAFETERM_MAX_INPUT 4096
#define SAFETERM_LOW_DISPLAY_TIME 5000
#define SAFETERM_APPROVAL_TIMEOUT 30

static enum cmd_retval	cmd_safeterm_check_exec(struct cmd *, struct cmdq_item *);

const struct cmd_entry cmd_safeterm_check_entry = {
	.name = "safeterm-check",
	.description = "Check a SafeTerm command read from standard input.",

	.args = { "t:", 0, 0, NULL },
	.usage = CMD_TARGET_PANE_USAGE,

	.target = { 't', CMD_FIND_PANE, 0 },

	.exec = cmd_safeterm_check_exec
};

struct safeterm_request {
	struct cmdq_item	*item;
	struct client		*requester;
	struct client		*approver;
	u_int			 pane_id;
	pid_t			 pane_pid;
	int			 too_long;
	int			 approved;
	struct event		 timeout;
	TAILQ_ENTRY(safeterm_request) entry;
};

static TAILQ_HEAD(, safeterm_request) safeterm_pending =
    TAILQ_HEAD_INITIALIZER(safeterm_pending);

enum safeterm_risk {
	SAFETERM_SAFE,
	SAFETERM_LOW,
	SAFETERM_MEDIUM,
	SAFETERM_HIGH
};

struct safeterm_result {
	enum safeterm_risk	 risk;
	const char		*reason;
};

static const struct {
	const char	*label;
	const char	*style;
} safeterm_display[] = {
	[SAFETERM_LOW] = { "LOW", "none,fg=black,bg=yellow,fill=yellow" },
	[SAFETERM_MEDIUM] = { "MEDIUM",
	    "none,fg=black,bg=colour208,fill=colour208" },
	[SAFETERM_HIGH] = { "HIGH", "none,fg=white,bg=red,fill=red,bold" }
};

/* Temporary analyzer. Only the listed harmless test inputs have warnings. */
static struct safeterm_result
safeterm_analyze(const char *line, size_t len)
{
	static const struct {
		const char		*line;
		struct safeterm_result	 result;
	} cases[] = {
		{ "echo SAFETERM_TEST_SAFE", { SAFETERM_SAFE, NULL } },
		{ "echo SAFETERM_TEST_LOW", { SAFETERM_LOW, "test caution" } },
		{ "echo SAFETERM_TEST_MEDIUM",
		    { SAFETERM_MEDIUM, "test input requires approval" } },
		{ "echo SAFETERM_TEST_HIGH",
		    { SAFETERM_HIGH, "high-impact test input" } },
		{ "echo SAFETERM_TEST_RISK",
		    { SAFETERM_MEDIUM, "test input requires approval" } }
	};
	u_int	i;

	for (i = 0; i < nitems(cases); i++) {
		if (len == strlen(cases[i].line) &&
		    memcmp(line, cases[i].line, len) == 0)
			return (cases[i].result);
	}
	return ((struct safeterm_result){ SAFETERM_SAFE, NULL });
}

static struct window_pane *
safeterm_target(struct safeterm_request *request)
{
	struct window_pane	*wp;

	wp = window_pane_find_by_id(request->pane_id);
	if (wp == NULL || wp->pid != request->pane_pid || window_pane_exited(wp))
		return (NULL);
	return (wp);
}

static int
safeterm_can_prompt(struct client *c, struct window_pane *wp)
{
	return ((c->flags & CLIENT_ATTACHED) && (c->tty.flags & TTY_OPENED) &&
	    !(c->flags & (CLIENT_DEAD|CLIENT_EXIT|CLIENT_SUSPENDED|
	    CLIENT_READONLY|CLIENT_CONTROL)) && c->session != NULL &&
	    c->session->curw != NULL &&
	    c->session->curw->window->active == wp && window_pane_is_visible(wp));
}

static void
safeterm_complete(struct safeterm_request *request, const char *error)
{
	if (error != NULL && (~request->requester->flags & CLIENT_DEAD))
		cmdq_error(request->item, "SafeTerm: %s", error);
	cmdq_continue(request->item);
	free(request);
}

static enum prompt_result
safeterm_prompt_callback(struct client *c, void *data, const char *s,
    __unused enum prompt_key_result key)
{
	struct safeterm_request	*request = data;
	struct window_pane	*wp = safeterm_target(request);

	if (s != NULL && strcasecmp(s, "y") == 0 && wp != NULL &&
	    safeterm_can_prompt(c, wp) &&
	    options_get_number(wp->options, "safe-term"))
		request->approved = 1;
	return (PROMPT_CLOSE);
}

static void
safeterm_prompt_free(void *data)
{
	struct safeterm_request	*request = data;

	evtimer_del(&request->timeout);
	TAILQ_REMOVE(&safeterm_pending, request, entry);
	safeterm_complete(request, request->approved ? NULL : "cancelled");
}

static void
safeterm_prompt_timeout(__unused int fd, __unused short events, void *data)
{
	struct safeterm_request	*request = data;

	status_prompt_clear(request->approver);
}

void
safeterm_client_lost(struct client *c)
{
	struct safeterm_request	*request, *next;

	TAILQ_FOREACH_SAFE(request, &safeterm_pending, entry, next) {
		if (request->approver == c || request->requester == c)
			status_prompt_clear(request->approver);
	}
}

void
safeterm_options_changed(void)
{
	struct safeterm_request	*request, *next;
	struct window_pane	*wp;

	TAILQ_FOREACH_SAFE(request, &safeterm_pending, entry, next) {
		wp = safeterm_target(request);
		if (wp == NULL || !options_get_number(wp->options, "safe-term"))
			status_prompt_clear(request->approver);
	}
}

static void
safeterm_read(__unused struct client *c, __unused const char *path, int error,
    int closed, struct evbuffer *buffer, void *data)
{
	struct safeterm_request	*request = data, *pending;
	struct window_pane	*wp;
	struct client		*loop, *approver = NULL;
	const char		*line;
	struct safeterm_result	 result;
	enum safeterm_risk	 risk;
	size_t			 len = EVBUFFER_LENGTH(buffer);
	struct timeval		 timeout = { SAFETERM_APPROVAL_TIMEOUT, 0 };
	char			*prompt;

	if (len > SAFETERM_MAX_INPUT)
		request->too_long = 1;
	if (!closed) {
		if (request->too_long)
			evbuffer_drain(buffer, len);
		return;
	}

	if (error != 0 || (request->requester->flags & CLIENT_DEAD)) {
		safeterm_complete(request, "could not read standard input");
		return;
	}
	if (request->too_long) {
		safeterm_complete(request, "input exceeds 4096 bytes");
		return;
	}

	wp = safeterm_target(request);
	if (wp == NULL || !options_get_number(wp->options, "safe-term")) {
		safeterm_complete(request, "target changed while reading input");
		return;
	}

	line = EVBUFFER_DATA(buffer);
	if (len != 0 && line[len - 1] == '\n')
		len--;
	if (len == 0 || memchr(line, '\0', len) != NULL ||
	    memchr(line, '\n', len) != NULL || memchr(line, '\r', len) != NULL) {
		safeterm_complete(request, "expected one nonempty command line");
		return;
	}
	result = safeterm_analyze(line, len);
	risk = result.risk;
	if (risk == SAFETERM_SAFE) {
		safeterm_complete(request, NULL);
		return;
	}

	TAILQ_FOREACH(pending, &safeterm_pending, entry) {
		if (pending->pane_id == request->pane_id) {
			safeterm_complete(request, risk == SAFETERM_LOW ?
			    NULL : "pane already awaiting approval");
			return;
		}
	}
	TAILQ_FOREACH(loop, &clients, entry) {
		if (!safeterm_can_prompt(loop, wp))
			continue;
		if (approver != NULL) {
			safeterm_complete(request, risk == SAFETERM_LOW ?
			    NULL : "multiple approval clients");
			return;
		}
		approver = loop;
	}
	if (approver == NULL || approver->prompt != NULL) {
		safeterm_complete(request, risk == SAFETERM_LOW ?
		    NULL : "no available approval client");
		return;
	}

	if (risk == SAFETERM_LOW) {
		status_message_set(approver, SAFETERM_LOW_DISPLAY_TIME,
		    STATUS_MESSAGE_FULLWIDTH, 0, 1, "#[%s]SafeTerm [%s]: %s",
		    safeterm_display[risk].style, safeterm_display[risk].label,
		    result.reason);
		safeterm_complete(request, NULL);
		return;
	}

	request->approver = approver;
	evtimer_set(&request->timeout, safeterm_prompt_timeout, request);
	if (evtimer_add(&request->timeout, &timeout) != 0) {
		safeterm_complete(request, "could not start approval timeout");
		return;
	}
	TAILQ_INSERT_TAIL(&safeterm_pending, request, entry);

	xasprintf(&prompt, "#[%s]SafeTerm [%s] y/n: %s",
	    safeterm_display[risk].style, safeterm_display[risk].label,
	    result.reason);
	status_prompt_set(approver, NULL, prompt, NULL, safeterm_prompt_callback,
	    safeterm_prompt_free, request,
	    PROMPT_SINGLE|PROMPT_NOFORMAT|PROMPT_NOFREEZE|PROMPT_FULLWIDTH,
	    PROMPT_TYPE_COMMAND);
	free(prompt);
}

static enum cmd_retval
cmd_safeterm_check_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct client		*c = cmdq_get_client(item);
	struct window_pane	*wp = cmdq_get_target(item)->wp;
	struct safeterm_request	*request;

	if (c == NULL || c->session != NULL ||
	    (c->flags & (CLIENT_ATTACHED|CLIENT_CONTROL))) {
		cmdq_error(item, "SafeTerm: use a separate command-line client");
		return (CMD_RETURN_ERROR);
	}
	if (!args_has(args, 't') || wp == NULL || window_pane_exited(wp)) {
		cmdq_error(item, "SafeTerm: specify a live target pane with -t");
		return (CMD_RETURN_ERROR);
	}
	if (!options_get_number(wp->options, "safe-term"))
		return (CMD_RETURN_NORMAL);

	request = xcalloc(1, sizeof *request);
	request->item = item;
	request->requester = c;
	request->pane_id = wp->id;
	request->pane_pid = wp->pid;
	file_read(c, "-", safeterm_read, request);
	return (CMD_RETURN_WAIT);
}
