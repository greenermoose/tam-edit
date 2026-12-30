#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "cursor.h"
#include "editor.h"
#include "mouse.h"
#include "prompt.h"
#include "render.h"
#include "syntax.h"

#include <tam.h>
#include <tam_uni.h>
#include <tam_key.h>
#include <tam_tty.h>

#include <errno.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TAM_EDIT_VERSION
#define TAM_EDIT_VERSION "0.4.0"
#endif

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

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: tam-edit [OPTIONS] [FILE...]\n"
        "\n"
        "A small, fast terminal text editor built on libtam.\n"
        "\n"
        "Keybindings:\n"
        "  Ctrl+E command palette   Ctrl+G keybinding guidance\n"
        "  Ctrl+N new   Ctrl+O open   Ctrl+S save   Ctrl+D close   Ctrl+Q quit\n"
        "  Ctrl+F find   Ctrl+R replace   Ctrl+U reload   Ctrl+L redraw\n"
        "  Ctrl+A select all   Ctrl+K delete line   Ctrl+Z undo   Ctrl+Y redo\n"
        "  Ctrl+C copy   Ctrl+X cut   Ctrl+V paste\n"
        "  Ctrl+Left / Ctrl+Right or Alt+, / Alt+. move by word\n"
        "  Shift+Navigation, Alt+M and movement, or a mouse drag select text\n"
        "\n"
        "Options:\n"
        "  +LINE[:COL]                 jump to line (and optional column) on open\n"
        "  -h, --help                  show this help\n"
        "  -v, --version               show the version\n"
        "  --binds                     print the keys in effect, tab-separated\n"
        "  --check-config              validate ~/.config/tam-edit/settings.ini\n"
        "  --import-micro-config [DIR] import settings & bindings from micro\n"
        "  --dump-syntax FILE          print per-line syntax highlight spans\n");
}

static int dump_syntax_file(const char *path)
{
    tam_locale_init();
    buffer_t *b = buffer_open(path);
    if (b == NULL) {
        fprintf(stderr, "tam-edit: cannot open '%s'\n", path);
        syntax_registry_free();
        return 1;
    }
    b->syntax_enabled = true;
    buffer_syntax_update_to(b, b->doc.count);

    printf("filetype:%s\n", b->filetype);
    for (size_t l = 0; l < b->doc.count; l++) {
        size_t nrunes = 0;
        const uint16_t *groups = buffer_syntax_get_line_groups(b, l, &nrunes);
        printf("%zu:", l);
        if (groups != NULL && nrunes > 0) {
            size_t run_start = 0;
            uint16_t cur = groups[0];
            for (size_t r = 1; r <= nrunes; r++) {
                bool boundary = (r == nrunes) || (groups[r] != cur);
                if (boundary) {
                    const char *gname = (cur == 0) ? "default" : syntax_group_name(cur);
                    if (gname == NULL) gname = "default";
                    printf(" %zu-%zu=%s", run_start, r, gname);
                    if (r < nrunes) {
                        run_start = r;
                        cur = groups[r];
                    }
                }
            }
        }
        putchar('\n');
    }

    buffer_unref(b);
    syntax_registry_free();
    return 0;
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
    if (prompt_handle_event(ed, ev)) return true;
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

static bool handle_input(editor_t *ed, tam_str_t *paste,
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
            prompt_sync_ui(ed);
            draw |= changed;
        }
        if (took == 0 && !received) break;
    }
    return draw;
}

int main(int argc, char **argv)
{
    const char *files[64];
    size_t file_count = 0;
    long init_line = 0;
    long init_col = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
            printf("tam-edit %s (libtam %s)\n", TAM_EDIT_VERSION, tam_version());
            return 0;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            return 0;
        }
        if (strcmp(argv[i], "--binds") == 0) {
            config_t cfg;
            custom_keybind_t *custom = NULL;
            config_init_defaults(&cfg);
            config_load(&cfg, &custom);
            int rc = actions_print_binds(custom, stdout);
            keybinds_free(custom);
            return rc == 0 && fflush(stdout) == 0 ? 0 : 1;
        }
        if (strcmp(argv[i], "--check-config") == 0) {
            const char *cfg_path = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[++i] : NULL;
            bool ok = config_check(cfg_path, stdout);
            return ok ? 0 : 1;
        }
        if (strcmp(argv[i], "--import-micro-config") == 0) {
            const char *m_dir = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[++i] : NULL;
            bool ok = config_import_micro(m_dir, NULL, stdout);
            return ok ? 0 : 1;
        }
        if (strcmp(argv[i], "--dump-syntax") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "tam-edit: --dump-syntax requires a file path\n");
                return 2;
            }
            return dump_syntax_file(argv[++i]);
        }
        if (argv[i][0] == '+' && argv[i][1] >= '0' && argv[i][1] <= '9') {
            /* +LINE or +LINE:COL: decimal digits, read with tam_parse. */
            const char *ls = argv[i] + 1;
            size_t llen = strspn(ls, "0123456789");
            int64_t ln = 0, cl = 0;
            if (tam_parse_i64(ls, llen, 10, 0, &ln) == 0 && ln > 0 && ln <= LONG_MAX)
                init_line = (long)ln;
            const char *colon = ls + llen;
            if (*colon == ':' &&
                tam_parse_i64(colon + 1, strspn(colon + 1, "0123456789"), 10, 0, &cl) == 0 &&
                cl > 0 && cl <= LONG_MAX)
                init_col = (long)cl;
            continue;
        }
        if (argv[i][0] == '-') {
            fprintf(stderr, "tam-edit: unknown option '%s'\n", argv[i]);
            usage(stderr);
            return 2;
        }
        if (file_count < 64) {
            files[file_count++] = argv[i];
        }
    }

    tam_locale_init();

    editor_t ed;
    editor_init(&ed);
    clipboard_init();

    if (file_count > 0) {
        if (!editor_load(&ed, files[0])) {
            fprintf(stderr, "tam-edit: %s\n", ed.message);
            editor_free(&ed);
            syntax_registry_free();
            return 1;
        }
        for (size_t f = 1; f < file_count; f++) {
            editor_add_tab(&ed, files[f]);
        }
        ed.tabs.active = 0;
        editor_set_active_view(&ed, ed.tabs.tabs[0]->active_view);
        if (init_line > 0) {
            size_t ln = (size_t)(init_line - 1);
            if (ln >= ed.doc.count) ln = ed.doc.count > 0 ? ed.doc.count - 1 : 0;
            ed.cx_line = ln;
            size_t max_col = edit_line_runes(ed.doc.lines[ln], ed.doc.lens[ln]);
            size_t cl = (init_col > 0) ? (size_t)(init_col - 1) : 0;
            if (cl > max_col) cl = max_col;
            ed.cx_col = cl;
            ed.goal_col = cl;
            editor_sync_to_active(&ed);
        }
    }

    tam_tty_t tty = {0};
    if (tam_tty_open(&tty, STDIN_FILENO, STDOUT_FILENO) < 0 ||
        !tty.interactive) {
        fprintf(stderr,
                "tam-edit: standard input and output must be a terminal\n");
        editor_free(&ed);
        syntax_registry_free();
        return 1;
    }

    ed.tty = &tty;
    ed.tty_out_fd = tty.out_fd;

    const char *term = getenv("TERM");
    bool console = term != NULL && strcmp(term, "linux") == 0;
    tam_tui_colors_t colors = TAM_TUI_COLORS_AUTO;
    if (getenv("NO_COLOR") != NULL) colors = TAM_TUI_COLORS_NONE;
    else if (console) colors = TAM_TUI_COLORS_8;
    else if (ed.config.truecolor == TRUECOLOR_ON) colors = TAM_TUI_COLORS_256;
    const tam_tui_options_t options = {
        .tty = &tty, .editor_input = true, .colors = colors,
        .ctrl_backspace = term && !console &&
                          (strcmp(term, "tam-last") == 0 ||
                           (tty.saved_termios && tty.saved.c_cc[VERASE] == 0x7f)),
    };
    ed.ui = tam_tui_open(&options);
    if (ed.ui == NULL || !actions_ui_init(&ed)) {
        if (ed.ui != NULL) tam_tui_close(ed.ui);
        else tam_tty_close(&tty);
        fprintf(stderr, "tam-edit: %s\n",
                ed.message[0] != '\0' ? ed.message : "cannot start the terminal interface");
        editor_free(&ed);
        clipboard_free();
        syntax_registry_free();
        return 1;
    }

    tam_tui_clipboard(ed.ui, prompt_clipboard_get, prompt_clipboard_set, &ed);
    install_signals();
    int winch_fd = tam_tty_watch_resize(&tty);
    int keys_fd = actions_keys_watch(&ed);
    bool need_draw = true;
    bool io_error = false;
    tam_str_t paste_buf = NULL;
    unsigned char buf[512];

    while (ed.running && !g_stop) {
        if (g_suspend) {
            /* SIGTSTP from outside (raw mode turns Ctrl+Z into a key):
             * leave the terminal as the shell expects, stop, and come back
             * with exactly the modes we had. */
            g_suspend = 0;
            tam_tty_job_stop(&tty);
            tam_tui_invalidate(ed.ui);
            need_draw = true;
        }

        if (!ed.prompt.active && ed.active_view && ed.active_view->buf &&
            strcmp(ed.config.reload, "disabled") != 0 &&
            buffer_check_external_change(ed.active_view->buf)) {
            if (strcmp(ed.config.reload, "auto") == 0 && !ed.dirty) {
                editor_reopen(&ed, NULL);
                need_draw = true;
            } else if (strcmp(ed.config.reload, "prompt") == 0) {
                prompt_open_confirm_reload(&ed, ed.path, false);
                need_draw = true;
            }
        }

        if (need_draw) {
            prompt_sync_ui(&ed);
            tam_tui_rect_t screen = tam_tui_screen(ed.ui);
            if ((screen.rows != tty.rows || screen.cols != tty.cols) &&
                tam_tui_resize(ed.ui, tty.rows, tty.cols) == 0)
                screen = tam_tui_screen(ed.ui);
            editor_layout(&ed, screen.rows, screen.cols);
            if (render_draw(&ed, ed.ui) < 0) {
                io_error = true;
                break;
            }
            need_draw = false;
        }

        int timeout_ms = -1;
        if (ed.bg_job.active) {
            if (shell_bg_check_timeout(&ed.bg_job, &timeout_ms)) {
                editor_set_message(&ed, "Command timed out: %s", ed.bg_job.cmd_desc);
                need_draw = true;
                continue;
            }
        }
        if (tam_tui_waiting(ed.ui)) {
            if (timeout_ms < 0 || timeout_ms > 50) timeout_ms = 50;
        }

        struct pollfd fds[] = {
            {STDIN_FILENO, POLLIN, 0}, {winch_fd, POLLIN, 0},
            {ed.bg_job.active ? ed.bg_job.pipe_fd : -1, POLLIN, 0},
            {keys_fd, POLLIN, 0},
        };

        int prc = poll(fds, sizeof(fds) / sizeof(fds[0]), timeout_ms);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prc == 0) {
            tam_tui_event_t ev;
            if (tam_tui_waiting(ed.ui) && tam_tui_timeout(ed.ui, &ev) == 1) {
                do {
                    need_draw |= dispatch(&ed, &ev, &paste_buf);
                    prompt_sync_ui(&ed);
                } while (ed.running && !g_stop && tam_tui_next(ed.ui, &ev) == 1);
            }
            continue;
        }

        if (fds[1].revents != 0 && tam_tty_resized(&tty)) {
            ed.drag_view = 0;
            need_draw = true;
        }
        if ((fds[3].revents & POLLIN) && actions_keys_signaled(&ed, keys_fd)) {
            actions_reload_files(&ed);
            need_draw = true;
        }
        if (fds[2].revents & (POLLIN | POLLHUP | POLLERR)) {
            if (!shell_bg_poll_read(&ed.bg_job)) {
                if (ed.bg_job.timed_out) {
                    editor_set_message(&ed, "Command timed out: %s", ed.bg_job.cmd_desc);
                } else if (ed.bg_job.out_len > 0) {
                    bool multiline = memchr(ed.bg_job.output, '\n', ed.bg_job.out_len) != NULL;
                    if (multiline || ed.bg_job.out_len > 120) {
                        editor_open_scratch(&ed, "[run]", ed.bg_job.output, true);
                        editor_set_message(&ed, "Finished (%d): %s",
                                           ed.bg_job.exit_code, ed.bg_job.cmd_desc);
                    } else {
                        size_t mlen = ed.bg_job.out_len;
                        while (mlen > 0 && (ed.bg_job.output[mlen - 1] == '\n' ||
                                            ed.bg_job.output[mlen - 1] == '\r')) {
                            mlen--;
                        }
                        ed.bg_job.output[mlen] = '\0';
                        editor_set_message(&ed, "(%d) %s",
                                           ed.bg_job.exit_code, ed.bg_job.output);
                    }
                } else {
                    editor_set_message(&ed, "Command exited (%d)", ed.bg_job.exit_code);
                }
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

        need_draw |= handle_input(&ed, &paste_buf, buf, (size_t)n);
    }

    tam_str_free(paste_buf);
    if (keys_fd >= 0) close(keys_fd);
    tam_tui_close(ed.ui);
    actions_ui_free(&ed);
    editor_free(&ed);
    clipboard_free();
    syntax_registry_free();

    if (g_stop) {
        static const char note[] = "tam-edit: terminated\n";
        ssize_t ignored = write(STDOUT_FILENO, note, sizeof(note) - 1);
        (void)ignored;
    }

    return io_error ? 1 : 0;
}
