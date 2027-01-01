/* The editor in a terminal, through libtam-tui. */
#include "text.h"

#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "mouse.h"
#include "prompt.h"
#include "render.h"

#include <tam.h>
#include <tam_key.h>
#include <tam_tty.h>

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- Drawing -------------------------------------------------------------- */

static void put(void *ctx, int row, int col, int cells, const char *text,
                size_t len, tam_tui_style_t style)
{
    tam_tui_put_styled(ctx, (tam_tui_rect_t){row, col, 1, cells}, 0, 0, text, len, style);
}

static void fill(void *ctx, tam_tui_rect_t area, tam_tui_style_t style)
{
    tam_tui_fill_styled(ctx, area, style);
}

static void split(void *ctx, const pane_node_t *node, const view_t *focused)
{
    pane_split_areas(node, focused, ctx, NULL);
}

static void paint_title(editor_t *ed, tam_tui_t *ui)
{
    bool tabs = ed->config.tabbar == TABBAR_ON ||
                (ed->config.tabbar == TABBAR_AUTO && ed->tabs.count > 1);
    if (!tabs) {
        tam_tui_title(ui, "tam-edit", ed->path != NULL ? ed->path : "[No Name]");
        return;
    }
    tam_tui_rect_t where = tam_tui_title(ui, "tam-edit", NULL);
    struct tab_label { char text[160]; };
    struct tab_label *labels = calloc(ed->tabs.count, sizeof(*labels));
    const char **names = calloc(ed->tabs.count, sizeof(*names));
    if (labels != NULL && names != NULL) {
        for (size_t i = 0; i < ed->tabs.count; i++) {
            char base[128];
            tab_get_title(ed->tabs.tabs[i], base, sizeof(base));
            snprintf(labels[i].text, sizeof(labels[i].text), "%s%s", base,
                     tab_is_dirty(ed->tabs.tabs[i]) ? " [+]" : "");
            names[i] = labels[i].text;
        }
        tam_tui_tabs(ui, where, names, ed->tabs.count, ed->tabs.active);
    }
    free(names);
    free(labels);
}

static void paint_cursor(editor_t *ed, tam_tui_t *ui)
{
    int row, col;
    if (ed->prompt.active || tam_tui_modal(ui) != TAM_TUI_MODAL_NONE ||
        !render_cursor(ed, &row, &col)) return;
    const view_t *v = ed->active_view;
    tam_tui_cursor(ui, (tam_tui_rect_t){v->y, v->x, v->h, v->w}, row - v->y, col - v->x);
}

static void paint_footer(editor_t *ed, tam_tui_t *ui)
{
    char state[352];
    bool message = ed->message[0] != '\0';
    if (message) snprintf(state, sizeof(state), "%.351s", ed->message);
    else render_state(ed, state, sizeof(state));
    tam_tui_status(ui, &(tam_tui_status_t){
        .left = state,
        .left_role = message ? TAM_TUI_ROLE_WARNING : TAM_TUI_ROLE_STATUS,
        .hints = tam_tui_hints(ui),
        .name = "tam-edit", .version = TAM_EDIT_VERSION,
    });
}

int render_draw(editor_t *ed, tam_tui_t *ui)
{
    style_t status = colorscheme_get(&ed->colorscheme, "statusline");
    tam_tui_style_t st = render_style(status);
    for (int set = TAM_TUI_COLORS_256; set <= TAM_TUI_COLORS_NONE; set++)
        tam_tui_style(ui, (tam_tui_colors_t)set, TAM_TUI_ROLE_STATUS, st);
    if (ed->force_redraw) {
        tam_tui_invalidate(ui);
        ed->force_redraw = false;
    }
    tam_tui_truecolor(ui, ed->config.truecolor == TRUECOLOR_ON ||
                         (ed->config.truecolor == TRUECOLOR_AUTO && ed->tty != NULL &&
                          ed->tty->truecolor));
    tam_tui_frame_begin(ui);
    if (!tam_tui_too_small(ui)) {
        paint_title(ed, ui);
        render_body(ed, &(render_to_t){put, fill, split, ui});
        paint_footer(ed, ui);
        paint_cursor(ed, ui);
    }
    return tam_tui_frame_end(ui);
}

/* ---- Prompts -------------------------------------------------------------- */

static bool complete_line(void *ctx, const char *text, int direction,
                          char *out, size_t cap)
{
    return prompt_complete_line(ctx, text, direction, out, cap);
}

static bool sync_prompt(editor_t *ed)
{
    prompt_t *p = &ed->prompt;
    if (!p->active || p->ui_open) return true;
    const prompt_history_t *history = prompt_history(ed);
    tam_tui_prompt_options_t options = {
        .label = p->label, .initial = p->buf, .ctx = ed,
        .max_bytes = sizeof(p->buf) - 1,
        .history = history != NULL ? (const char *const *)history->items : NULL,
        .nhistory = history != NULL ? (size_t)history->count : 0,
    };
    int rc;
    switch (p->kind) {
    case PROMPT_SHOW_KEY:
        tam_tui_capture_key(ed->ui);
        editor_set_message(ed, "%s", p->label);
        rc = 0;
        break;
    case PROMPT_PALETTE:
        options.complete_step = complete_line;
        rc = tam_tui_command_menu(ed->ui, prompt_takes_line, &options);
        break;
    case PROMPT_REPLACE_CONFIRM:
        rc = tam_tui_confirm_all(ed->ui, p->label);
        break;
    case PROMPT_QUIT_CONFIRM:
    case PROMPT_DISCARD_QUIT:
    case PROMPT_CONFIRM_CLOSE:
    case PROMPT_CONFIRM_RELOAD:
        rc = tam_tui_confirm(ed->ui, p->label, false);
        break;
    case PROMPT_COMMAND:
    case PROMPT_SAVE_AS:
        options.complete_step = complete_line;
        rc = tam_tui_prompt(ed->ui, &options);
        break;
    default:
        rc = tam_tui_prompt(ed->ui, &options);
        break;
    }
    if (rc < 0) {
        if (p->kind == PROMPT_REPLACE_CONFIRM) search_replace_step(ed, 27);
        else if (p->kind == PROMPT_FIND || p->kind == PROMPT_FIND_LITERAL)
            search_inc_cancel(ed);
        prompt_close(ed);
        editor_set_message(ed, "Cannot open prompt");
        return false;
    }
    p->ui_open = true;
    return true;
}

static bool prompt_event(editor_t *ed, const tam_tui_event_t *event)
{
    prompt_t *p = &ed->prompt;
    if (!p->active) return false;
    switch (event->type) {
    case TAM_TUI_EVENT_KEY:
        return prompt_handle_key(ed, &event->key);
    case TAM_TUI_EVENT_CHANGE:
        prompt_use_line(ed, event->text);
        tam_tui_prompt_note(ed->ui, ed->message);
        return true;
    case TAM_TUI_EVENT_SUBMIT:
        prompt_submit(ed, event->text);
        return true;
    case TAM_TUI_EVENT_ACTION:
        if (p->kind != PROMPT_PALETTE) return false;
        prompt_close(ed);
        return false;
    case TAM_TUI_EVENT_ANSWER:
        p->ui_open = false;
        return prompt_handle_key(ed, &(tam_key_event_t){
            .type = TAM_KEY_CHAR,
            .codepoint = event->action != NULL ? 'a' : event->yes ? 'y' : 'n',
        });
    case TAM_TUI_EVENT_CANCEL:
        p->ui_open = false;
        return prompt_handle_key(ed, &(tam_key_event_t){.type = TAM_KEY_ESC});
    default:
        return false;
    }
}

/* ---- Input ---------------------------------------------------------------- */

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_suspend;

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void on_tstp(int sig)
{
    (void)sig;
    g_suspend = 1;
}

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sigemptyset(&sa.sa_mask);

    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    sa.sa_handler = on_tstp;
    sigaction(SIGTSTP, &sa, NULL);
}

static char *prompt_clipboard_get(void *ctx, size_t *len)
{
    (void)ctx;
    return clipboard_get(len);
}

static void prompt_clipboard_set(void *ctx, const char *text, size_t len)
{
    editor_t *ed = ctx;
    if (text != NULL) (void)clipboard_set(text, len, ed->tty_out_fd);
}

static bool dispatch(editor_t *ed, const tam_tui_event_t *ev, tam_str_t *paste)
{
    if (prompt_event(ed, ev)) return true;
    switch (ev->type) {
    case TAM_TUI_EVENT_PASTE_BEGIN:
        tam_str_free(*paste);
        *paste = ed->prompt.active ? NULL : tam_str_new("");
        return false;
    case TAM_TUI_EVENT_PASTE:
        if (*paste != NULL) {
            tam_str_t next = tam_str_cat_len(*paste, ev->text, ev->len);
            if (next == NULL) tam_str_free(*paste);
            *paste = next;
        }
        return false;
    case TAM_TUI_EVENT_PASTE_END:
        if (*paste == NULL) return false;
        editor_insert_text(ed, *paste, tam_str_len(*paste));
        ed->mark = false;
        tam_str_free(*paste);
        *paste = NULL;
        return true;
    case TAM_TUI_EVENT_MOUSE:
        if (ed->prompt.active || tam_tui_too_small(ed->ui)) return false;
        return mouse_handle_event(ed, &ev->key);
    case TAM_TUI_EVENT_TAB:
        ed->drag_view = 0;
        actions_select_tab(ed, ev->index);
        return true;
    case TAM_TUI_EVENT_ACTION:
        if (ev->clicked) ed->drag_view = 0;
        return actions_handle_event(ed, ev);
    case TAM_TUI_EVENT_TEXT:
        return actions_handle_event(ed, ev);
    case TAM_TUI_EVENT_REDRAW:
        return true;
    default:
        return false;
    }
}

bool text_input(editor_t *ed, tam_str_t *paste,
                const unsigned char *bytes, size_t len)
{
    bool draw = false;
    while (len > 0 && ed->running && !g_stop) {
        int took = tam_tui_feed(ed->ui, bytes, len);
        if (took < 0) break;
        bytes += took;
        len -= (size_t)took;
        tam_tui_event_t ev;
        bool received = false;
        while (ed->running && !g_stop && tam_tui_next(ed->ui, &ev) == 1) {
            received = true;
            bool changed = dispatch(ed, &ev, paste);
            sync_prompt(ed);
            draw |= changed;
        }
        if (took == 0 && !received) break;
    }
    return draw;
}

bool text_timeout(editor_t *ed, tam_str_t *paste)
{
    bool draw = false;
    tam_tui_event_t ev;
    if (!tam_tui_waiting(ed->ui) || tam_tui_timeout(ed->ui, &ev) != 1) return false;
    do {
        draw |= dispatch(ed, &ev, paste);
        sync_prompt(ed);
    } while (ed->running && !g_stop && tam_tui_next(ed->ui, &ev) == 1);
    return draw;
}

int text_run(editor_t *ed)
{
    tam_tty_t tty = {0};
    if (tam_tty_open(&tty, STDIN_FILENO, STDOUT_FILENO) < 0 ||
        !tty.interactive) {
        fprintf(stderr,
                "tam-edit: standard input and output must be a terminal\n");
        return 1;
    }

    ed->tty = &tty;
    ed->tty_out_fd = tty.out_fd;

    const char *term = getenv("TERM");
    bool console = term != NULL && strcmp(term, "linux") == 0;
    tam_tui_colors_t colors = TAM_TUI_COLORS_AUTO;
    if (getenv("NO_COLOR") != NULL) colors = TAM_TUI_COLORS_NONE;
    else if (console) colors = TAM_TUI_COLORS_8;
    else if (ed->config.truecolor == TRUECOLOR_ON) colors = TAM_TUI_COLORS_256;
    const tam_tui_options_t options = {
        .tty = &tty, .editor_input = true, .colors = colors,
        .ctrl_backspace = term && !console &&
                          (strcmp(term, "tam-last") == 0 ||
                           (tty.saved_termios && tty.saved.c_cc[VERASE] == 0x7f)),
    };
    ed->ui = tam_tui_open(&options);
    tam_tui_guide_context(ed->ui, "Editing text",
        "Type to edit. Select text to copy it. Save to keep changes.");
    if (ed->ui == NULL || !actions_ui_init(ed)) {
        if (ed->ui != NULL) tam_tui_close(ed->ui);
        else tam_tty_close(&tty);
        fprintf(stderr, "tam-edit: %s\n",
                ed->message[0] != '\0' ? ed->message : "cannot start the terminal interface");
        ed->ui = NULL;
        ed->tty = NULL;
        return 1;
    }

    tam_tui_clipboard(ed->ui, prompt_clipboard_get, prompt_clipboard_set, ed);
    install_signals();
    int winch_fd = tam_tty_watch_resize(&tty);
    int keys_fd = actions_keys_watch(ed);
    bool need_draw = true;
    bool io_error = false;
    tam_str_t paste_buf = NULL;
    unsigned char buf[512];

    while (ed->running && !g_stop) {
        if (g_suspend) {
            /* SIGTSTP from outside (raw mode turns Ctrl+Z into a key):
             * leave the terminal as the shell expects, stop, and come back
             * with exactly the modes we had. */
            g_suspend = 0;
            tam_tty_job_stop(&tty);
            tam_tui_invalidate(ed->ui);
            need_draw = true;
        }

        need_draw |= editor_check_disk(ed);

        if (need_draw) {
            sync_prompt(ed);
            tam_tui_rect_t screen = tam_tui_screen(ed->ui);
            if ((screen.rows != tty.rows || screen.cols != tty.cols) &&
                tam_tui_resize(ed->ui, tty.rows, tty.cols) == 0)
                screen = tam_tui_screen(ed->ui);
            editor_layout(ed, screen.rows, screen.cols);
            if (render_draw(ed, ed->ui) < 0) {
                io_error = true;
                break;
            }
            need_draw = false;
        }

        int timeout_ms = -1;
        if (ed->bg_job.active) {
            if (shell_bg_check_timeout(&ed->bg_job, &timeout_ms)) {
                editor_set_message(ed, "Command timed out: %s", ed->bg_job.cmd_desc);
                need_draw = true;
                continue;
            }
        }
        if (tam_tui_waiting(ed->ui)) {
            if (timeout_ms < 0 || timeout_ms > 50) timeout_ms = 50;
        }

        struct pollfd fds[] = {
            {STDIN_FILENO, POLLIN, 0}, {winch_fd, POLLIN, 0},
            {ed->bg_job.active ? ed->bg_job.pipe_fd : -1, POLLIN, 0},
            {keys_fd, POLLIN, 0},
            {tty.guide_fd, POLLIN, 0},
        };

        int prc = poll(fds, sizeof(fds) / sizeof(fds[0]), timeout_ms);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prc == 0) {
            need_draw |= text_timeout(ed, &paste_buf);
            continue;
        }

        if ((fds[4].revents & POLLIN) && tam_tty_guide_take(&tty)) {
            need_draw |= text_input(ed, &paste_buf, (const unsigned char *)"\x07", 1);
            need_draw = true;
        }
        if (fds[1].revents != 0 && tam_tty_resized(&tty)) {
            ed->drag_view = 0;
            need_draw = true;
        }
        if ((fds[3].revents & POLLIN) && actions_keys_signaled(ed, keys_fd)) {
            actions_reload_files(ed);
            need_draw = true;
        }
        if (fds[2].revents & (POLLIN | POLLHUP | POLLERR)) {
            if (!shell_bg_poll_read(&ed->bg_job)) {
                editor_show_job(ed);
                need_draw = true;
            }
        }

        if (!(fds[0].revents & POLLIN)) {
            /* The terminal hung up or the descriptor is gone: stop, instead
             * of polling the dead descriptor forever. */
            if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) break;
            continue;
        }

        ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }

        need_draw |= text_input(ed, &paste_buf, buf, (size_t)n);
    }

    tam_str_free(paste_buf);
    if (keys_fd >= 0) close(keys_fd);
    tam_tui_close(ed->ui);
    ed->ui = NULL;
    ed->tty = NULL;
    actions_ui_free(ed);

    if (g_stop) {
        static const char note[] = "tam-edit: terminated\n";
        ssize_t ignored = write(STDOUT_FILENO, note, sizeof(note) - 1);
        (void)ignored;
    }

    return io_error ? 1 : 0;
}
