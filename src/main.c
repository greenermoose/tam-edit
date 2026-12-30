#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "editor.h"
#include "syntax.h"
#include "text.h"
#include "window.h"

#include <tam.h>
#include <tam_ui.h>
#include <tam_uni.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TAM_EDIT_VERSION
#define TAM_EDIT_VERSION "0.4.0"
#endif

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: tam-edit [OPTIONS] [FILE...]\n"
        "\n"
        "A small, fast text editor, in the terminal or in a window of its own.\n"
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
        "  --gui, --tui                edit in a window, or in the terminal\n"
        "  --                          only files follow\n"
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

int main(int argc, char **argv)
{
    const char *files[64];
    size_t file_count = 0;
    long init_line = 0;
    long init_col = 0;
    tam_ui_t ask = TAM_UI_AUTO;
    bool only_files = false;

    for (int i = 1; i < argc; i++) {
        if (only_files) {
            if (file_count < 64) files[file_count++] = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--") == 0) {
            only_files = true;
            continue;
        }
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
        if (tam_ui_option(argv[i], &ask)) continue;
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

    char problem[256] = "";
    const tam_ui_where_t where = {
        .program = "tam-edit",
        .ask = ask,
        .in_tty = isatty(STDIN_FILENO) != 0,
        .out_tty = isatty(STDOUT_FILENO) != 0,
    };
    int status = WINDOW_NONE;
    if (tam_ui_choose(&where, NULL, problem, sizeof(problem)) == TAM_UI_GUI) {
        char why[256] = "";
        status = window_run(&ed, why, sizeof(why));
        /* Text will do when there is a terminal for it. */
        if (status == WINDOW_NONE) {
            if (where.in_tty && where.out_tty) {
                editor_set_message(&ed, "No window: %s", why);
            } else {
                fprintf(stderr, "tam-edit: cannot open a window: %s\n", why);
                status = 1;
            }
        }
    }
    if (problem[0] != '\0') fprintf(stderr, "tam-edit: %s\n", problem);
    if (status == WINDOW_NONE) status = text_run(&ed);
    editor_free(&ed);
    clipboard_free();
    syntax_registry_free();
    return status;
}
