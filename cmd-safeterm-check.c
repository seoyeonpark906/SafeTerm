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
#include "safeterm-analyzer.h"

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
	struct window		*window;
	u_int			 pane_id;
	pid_t			 pane_pid;
	int			 too_long;
	int			 approved;
	int			 pasting;
	struct event		 timeout;
	int			 status_prompt;
	struct safeterm_result	 result;
	struct screen		*details;
	u_int			 top;
	u_int			 rows;
	TAILQ_ENTRY(safeterm_request) entry;
};

static TAILQ_HEAD(, safeterm_request) safeterm_pending =
    TAILQ_HEAD_INITIALIZER(safeterm_pending);

static const struct {
	const char	*label;
	int		 colour;
	const char	*question;
} safeterm_display[] = {
	[SAFETERM_MEDIUM] = { "MEDIUM", 208, "Execute this command?" },
	[SAFETERM_HIGH] = { "HIGH", 196, "CAUTION! Execute this command anyway?" }
};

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

/* A client panning over a larger window may see only part of the dialog. */
static int
safeterm_window_fits(struct client *c, struct window *w)
{
	return (w->sx + status_side_size(c) <= c->tty.sx &&
	    w->sy + status_line_size(c) <= c->tty.sy);
}

/* Copy only the visible rows. The command is never a tmux format. */
static void
safeterm_draw_page(struct safeterm_request *request)
{
	struct screen		*s = menu_screen(request->window->menu);
	struct screen_write_ctx	 ctx;
	struct grid_cell	 accent = grid_default_cell, gc;
	u_int			 sx = screen_size_x(s), sy = screen_size_y(s);
	u_int			 x, y, end = request->top + request->rows;
	u_int			 total = screen_size_y(request->details);
	enum safeterm_risk	 risk = request->result.risk;

	accent.fg = COLOUR_FLAG_256 | safeterm_display[risk].colour;
	accent.attr |= GRID_ATTR_BRIGHT;
	screen_write_start(&ctx, s);
	screen_write_clearscreen(&ctx, 8);
	screen_write_box(&ctx, sx, sy, BOX_LINES_SINGLE, &accent, " SafeTerm ");
	screen_write_cursormove(&ctx, 3, 1, 0);
	screen_write_puts(&ctx, &accent, "[!] %s RISK", safeterm_display[risk].label);
	for (y = 0; y < request->rows; y++) {
		for (x = 3; x < sx - 3; x++) {
			grid_view_get_cell(request->details->grid, x, request->top + y, &gc);
			grid_view_set_cell(s->grid, x, y + 2, &gc);
		}
	}
	screen_write_cursormove(&ctx, 2, sy - 3, 0);
	screen_write_puts(&ctx, &grid_default_cell, "Up/Down %u-%u/%u  %ds",
	    request->top + 1, end, total, SAFETERM_APPROVAL_TIMEOUT);
	screen_write_cursormove(&ctx, 2, sy - 2, 0);
	screen_write_puts(&ctx, &accent, "Cancel (N)  %s",
	    end == total ? "Execute (Y)" : "Scroll for more");
	screen_write_stop(&ctx);
	redraw_invalidate_scene(request->window);
	server_redraw_window(request->window);
}

/* Only the original client may approve, and only for the original pane. */
static int
safeterm_dialog_key(struct client *c, key_code key, void *data)
{
	struct safeterm_request	*request = data;
	struct window_pane	*wp = safeterm_target(request);

	if (c != request->approver)
		return (0);
	key &= ~KEYC_MASK_FLAGS;
	if (KEYC_IS_PASTE(key)) {
		request->pasting = (key == KEYC_PASTE_START);
		return (0);
	}
	if (request->pasting)
		return (0);
	if (request->details != NULL) {
		u_int last = screen_size_y(request->details) - request->rows;
		u_int step = (key == KEYC_NPAGE || key == KEYC_PPAGE) ?
		    request->rows : 1;

		switch (key) {
		case KEYC_UP:
		case KEYC_PPAGE:
			request->top = request->top > step ? request->top - step : 0;
			safeterm_draw_page(request);
			return (0);
		case KEYC_DOWN:
		case KEYC_NPAGE:
			request->top += step;
			if (request->top > last)
				request->top = last;
			safeterm_draw_page(request);
			return (0);
		case 'y':
		case 'Y':
			if (request->top != last)
				return (0);
		}
	}
	switch (key) {
	case 'y':
	case 'Y':
		if (wp != NULL && wp->window == request->window &&
		    safeterm_can_prompt(c, wp) && c->prompt == NULL &&
		    safeterm_window_fits(c, wp->window) && wp->window->modal == NULL &&
		    options_get_number(wp->options, "safe-term"))
			request->approved = 1;
		return (1);
	case 'n':
	case 'N':
	case '\r':
	case '\n':
	case KEYC_KP_ENTER:
	case '\033':
	case '['|KEYC_CTRL:
	case 'c'|KEYC_CTRL:
	case 3:
		return (1);
	}
	return (0);
}

/* Complete only when the dialog releases the request. */
static void
safeterm_approval_free(void *data)
{
	struct safeterm_request	*request = data;

	if (request->details != NULL) {
		screen_free(request->details);
		free(request->details);
	}
	evtimer_del(&request->timeout);
	TAILQ_REMOVE(&safeterm_pending, request, entry);
	safeterm_complete(request, request->approved ? NULL : "cancelled");
}

/* Measure and draw the same wrapped cells. Never parse input as a format. */
static u_int
safeterm_text(struct screen_write_ctx *ctx, u_int width, u_int y,
    u_int indent, const char *text, size_t len)
{
	struct utf8_data	*chars, *ch;
	struct grid_cell	 gc = grid_default_cell;
	char			*safe;
	u_int			 x = indent;

	utf8_stravisx(&safe, text, len, VIS_TAB|VIS_NL|VIS_NOSLASH);
	chars = utf8_fromcstr(safe);
	free(safe);
	for (ch = chars; ch->size != 0; ch++) {
		if (x + ch->width > width) {
			x = 0;
			y++;
		}
		if (ctx != NULL) {
			if (ch == chars || x == 0)
				screen_write_cursormove(ctx, 3 + x, y, 0);
			utf8_copy(&gc.data, ch);
			screen_write_cell(ctx, &gc);
		}
		x += ch->width;
	}
	free(chars);
	return (y + 1);
}

static int
safeterm_dialog(struct safeterm_request *request, const char *line, size_t len,
    const struct safeterm_result *result)
{
	struct window		*w = request->window;
	struct screen		*s;
	struct screen_write_ctx	 ctx;
	struct grid_cell	 accent = grid_default_cell, label = grid_default_cell;
	struct grid_cell	 button;
	const char		*labels[] = { "Command", "Reason", "Potential impact" };
	const char		*fields[] = { line, result->reason, result->impact };
	size_t			 lengths[] = { len, strlen(result->reason),
				     strlen(result->impact) };
	enum safeterm_risk	 risk = result->risk;
	u_int			 sx = w->sx < 76 ? w->sx : 76, sy, y, i;
	u_int			 indent[] = { 0, 0, 0 };
	int			 compact, inline_question;
	u_int			 body = 0;

	if (w->menu != NULL || w->modal != NULL)
		return (0);
	if (request->approver->tty.sy <= 7 || sx < 32 || w->sy < 6 ||
	    !safeterm_window_fits(request->approver, w))
		return (-1);
	/* Allow a 16-row terminal with one status line to fit a full dialog. */
	sy = 12;
	for (i = 0; i < nitems(fields); i++)
		sy = safeterm_text(NULL, sx - 6, sy, 0, fields[i], lengths[i]);

	/* Short terminals: keep all fields, but share rows with their labels. */
	compact = (request->approver->tty.sy < 16 || sy > w->sy || sx < 44);
	if (!compact && sy < w->sy)
		sy++;
	inline_question = (compact && sx >= 62);
	if (compact) {
		sy = inline_question ? 5 : 6;
		for (i = 0; i < nitems(fields); i++) {
			indent[i] = strlen(labels[i]) + 2;
			sy = safeterm_text(NULL, sx - 6, sy, indent[i],
			    fields[i], lengths[i]);
		}
	}
	if (sy > w->sy || sx < 44) {
		body = sy - (inline_question ? 5 : 6);
		request->rows = body < w->sy - 5 ? body : w->sy - 5;
		sy = request->rows + 5;
	}
	s = menu_dialog(w, sx, sy, safeterm_dialog_key, safeterm_approval_free,
	    request);
	if (s == NULL)
		return (0);

	s->mode |= MODE_BRACKETPASTE;
	accent.fg = COLOUR_FLAG_256 | safeterm_display[risk].colour;
	accent.attr |= GRID_ATTR_BRIGHT;
	label.attr |= GRID_ATTR_BRIGHT;
	button = accent;
	button.bg = accent.fg;
	button.fg = 0;

	if (request->rows != 0) {
		request->details = xmalloc(sizeof *request->details);
		screen_init(request->details, sx, body, 0);
		screen_write_start(&ctx, request->details);
		y = 0;
	} else {
		screen_write_start(&ctx, s);
		screen_write_box(&ctx, sx, sy, BOX_LINES_SINGLE, &accent,
		    " SafeTerm Security Warning ");
		screen_write_cursormove(&ctx, 3, 1, 0);
		screen_write_puts(&ctx, &accent, "[!] %s RISK",
		    safeterm_display[risk].label);
		y = compact ? 2 : 3;
	}
	for (i = 0; i < nitems(fields); i++) {
		screen_write_cursormove(&ctx, 3, y, 0);
		screen_write_puts(&ctx, &label, "%s%s", labels[i],
		    compact ? ":" : "");
		if (!compact)
			y++;
		y = safeterm_text(&ctx, sx - 6, y, indent[i], fields[i],
		    lengths[i]);
	}
	if (request->details != NULL) {
		screen_write_stop(&ctx);
		safeterm_draw_page(request);
		return (1);
	}
	if (inline_question)
		screen_write_cursormove(&ctx, 23, 1, 0);
	else
		screen_write_cursormove(&ctx, 3, sy - (compact ? 4 : 6), 0);
	screen_write_puts(&ctx, risk == SAFETERM_HIGH ? &accent : &label,
	    "%s", safeterm_display[risk].question);
	screen_write_cursormove(&ctx, (sx - 31) / 2, sy - (compact ? 3 : 4), 0);
	screen_write_puts(&ctx, &label, "[ Cancel (N) ]    ");
	screen_write_puts(&ctx, &button, " Execute (Y) ");
	screen_write_cursormove(&ctx, 3, sy - 2, 0);
	screen_write_puts(&ctx, &grid_default_cell, "Auto-cancel after %d seconds.",
	    SAFETERM_APPROVAL_TIMEOUT);
	screen_write_stop(&ctx);
	return (1);
}

static void
safeterm_cancel(struct safeterm_request *request)
{
	if (request->status_prompt)
		status_prompt_clear(request->approver);
	else
		menu_close_dialog(request->window);
}

/* The risk and both choices must still fit when the user approves. */
static int
safeterm_status_fits(struct client *c, enum safeterm_risk risk)
{
	return (c->tty.sy != 0 &&
	    c->tty.sx >= strlen(safeterm_display[risk].label) + sizeof " Y/N" - 1);
}

static enum prompt_result
safeterm_status_key(struct client *c, void *data, const char *s,
    __unused enum prompt_key_result key)
{
	struct safeterm_request *request = data;
	struct window_pane	*wp = safeterm_target(request);

	if (s != NULL && strcasecmp(s, "y") == 0 && c == request->approver &&
	    wp != NULL && wp->window == request->window &&
	    safeterm_can_prompt(c, wp) && safeterm_status_fits(c, request->result.risk) &&
	    wp->window->menu == NULL && wp->window->modal == NULL &&
	    options_get_number(wp->options, "safe-term"))
		request->approved = 1;
	return (PROMPT_CLOSE);
}

static int
safeterm_status(struct safeterm_request *request)
{
	struct client		*c = request->approver;
	enum safeterm_risk	 risk = request->result.risk;
	int			 colour = safeterm_display[risk].colour;
	const char		*label = safeterm_display[risk].label;
	const char		*reason = request->result.reason;
	char			*prompt;

	if (!safeterm_status_fits(c, risk))
		return (0);
	/* Keep Y/N visible even if the terminal narrows during the prompt. */
	xasprintf(&prompt, "#[none,bold,fg=black,bg=colour%d,fill=colour%d]"
	    "%s Y/N%s%s%s%s", colour, colour, label,
	    c->tty.sx >= 16 ? "  30s" : "",
	    c->tty.sx >= 28 ? "  SafeTerm" : "",
	    c->tty.sx >= 28 + strlen(reason) ? "  " : "",
	    c->tty.sx >= 28 + strlen(reason) ? reason : "");
	request->status_prompt = 1;
	status_prompt_set(c, NULL, prompt, NULL, safeterm_status_key,
	    safeterm_approval_free, request,
	    PROMPT_SINGLE|PROMPT_NOFORMAT|PROMPT_NOFREEZE|PROMPT_FULLWIDTH,
	    PROMPT_TYPE_COMMAND);
	free(prompt);
	return (1);
}

static void
safeterm_prompt_timeout(__unused int fd, __unused short events, void *data)
{
	struct safeterm_request	*request = data;

	safeterm_cancel(request);
}

void
safeterm_client_lost(struct client *c)
{
	struct safeterm_request	*request, *next;

	TAILQ_FOREACH_SAFE(request, &safeterm_pending, entry, next) {
		if (request->approver == c || request->requester == c)
			safeterm_cancel(request);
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
			safeterm_cancel(request);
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
	int			 shown;
	size_t			 len = EVBUFFER_LENGTH(buffer);
	struct timeval		 timeout = { SAFETERM_APPROVAL_TIMEOUT, 0 };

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

	/* Validate before using the display table or measuring strings. */
	if ((risk != SAFETERM_LOW && risk != SAFETERM_MEDIUM &&
	    risk != SAFETERM_HIGH) || result.reason == NULL ||
	    *result.reason == '\0' || result.impact == NULL ||
	    *result.impact == '\0') {
		safeterm_complete(request, "invalid command or analysis result");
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
		    STATUS_MESSAGE_FULLWIDTH, 0, 1,
		    "#[none,fg=black,bg=yellow,fill=yellow]SafeTerm [LOW]: %s",
		    result.reason);
		safeterm_complete(request, NULL);
		return;
	}

	request->approver = approver;
	request->window = wp->window;
	evtimer_set(&request->timeout, safeterm_prompt_timeout, request);
	if (evtimer_add(&request->timeout, &timeout) != 0) {
		safeterm_complete(request, "could not start approval timeout");
		return;
	}
	request->result = result;
	shown = safeterm_dialog(request, line, len, &result);
	if (shown < 0)
		shown = safeterm_status(request);
	if (!shown) {
		evtimer_del(&request->timeout);
		safeterm_complete(request, "cannot display risk and Y/N");
		return;
	}
	TAILQ_INSERT_TAIL(&safeterm_pending, request, entry);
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
