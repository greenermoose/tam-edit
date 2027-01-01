/* The editor in a window, drawn into memory: no display is needed. First the
 * same keys go to both faces, as bytes to the one and as key codes to the
 * other, and both must hold the same text and paint the same cells. Then what
 * only a window has. */
#include "private_home.h"

#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "syntax.h"
#include "text.h"
#include "window.h"

#include <tam_loop.h>
#include <tam_uni.h>

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* tam-atom's hooks for tests: what the compositor sends. */
void atom__test_pointer(atom_widget *root, double x, double y);
void atom__test_button(atom_widget *root, bool pressed);
void atom__test_button_n(atom_widget *root, uint32_t button, bool pressed);
void atom__test_key(atom_widget *root, uint32_t code, bool pressed);
void atom__test_axis(atom_widget *root, uint32_t axis, double value, int32_t v120);

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; \
    fprintf(stderr, "test_window.c:%d: %s\n", __LINE__, #c); } } while (0)

static editor_t text, gui; /* the two editors */
static tam_str_t text_paste;
static struct window win;

static void put(const char *name, const char *content)
{
    FILE *f = fopen(name, "w");
    if (f == NULL || fputs(content, f) < 0 || fclose(f) != 0) exit(2);
}

/* ---- Showing ---- */

static void settle(void)
{
    for (int i = 0; i < 4; i++) {
        if (!win.over) atom_win_render(win.win);
        tam_loop_iterate(atom_main_loop(), 0);
    }
}

/* The terminal is as large as the window's grid, with its own two rows. */
static void text_show(void)
{
    int rows, cols;
    atom_grid_size_get(win.grid, &rows, &cols);
    tam_tui_rect_t screen = tam_tui_screen(text.ui);
    if (screen.rows != rows + 2 || screen.cols != cols)
        CHECK(tam_tui_resize(text.ui, rows + 2, cols) == 0);
    editor_layout(&text, rows + 2, cols);
    CHECK(render_draw(&text, text.ui) == 0);
}

static void open_window(const char *path, int w, int h, unsigned scale)
{
    editor_init(&gui);
    if (path != NULL && !editor_load(&gui, path)) exit(2);
    atom_widget *to = atom_win_offscreen(w, h, scale);
    if (to == NULL || !window_open(&win, to, &gui)) {
        fprintf(stderr, "no window: %s %s\n", atom_error(), gui.message);
        exit(2);
    }
    settle();
}

static void close_window(void)
{
    window_close(&win);
    editor_free(&gui);
    tam_loop_iterate(atom_main_loop(), 0);
}

static void open_both(const char *path, int w, int h, unsigned scale)
{
    open_window(path, w, h, scale);
    editor_init(&text);
    if (path != NULL && !editor_load(&text, path)) exit(2);
    text.ui = tam_tui_open(&(tam_tui_options_t){
        .rows = 24, .cols = 80, .editor_input = true, .colors = TAM_TUI_COLORS_256});
    if (text.ui == NULL || !actions_ui_init(&text)) exit(2);
    text_show();
}

static void close_both(void)
{
    tam_str_free(text_paste);
    text_paste = NULL;
    tam_tui_close(text.ui);
    text.ui = NULL;
    actions_ui_free(&text);
    editor_free(&text);
    close_window();
}

static tam_str_t whole(const editor_t *ed)
{
    tam_str_t all = tam_str_new("");
    for (size_t i = 0; i < ed->doc.count; i++) {
        all = tam_str_cat_len(all, ed->doc.lines[i], ed->doc.lens[i]);
        all = tam_str_cat(all, "\n");
    }
    return all;
}

static bool same_cells(int *row, int *col)
{
    int rows, cols;
    atom_grid_size_get(win.grid, &rows, &cols);
    /* A splitter is drawn differently, so only what is in a view counts. */
    const view_t *v = gui.active_view;
    for (*row = v->y; *row < v->y + v->h; (*row)++)
        for (*col = v->x; *col < v->x + v->w; (*col)++) {
            tam_tui_cell_t a;
            const char *b;
            if (!tam_tui_cell(text.ui, *row + 1, *col, &a) ||
                !atom_grid_cell_get(win.grid, *row, *col, &b, NULL) ||
                strcmp(a.text[0] ? a.text : " ", b[0] ? b : " ") != 0) return false;
        }
    return true;
}

/* The Commands menu is tam-atom's in the window and leaves nothing in the
 * core, so closing it says nothing either. */
static bool same_prompt(void)
{
    if (text.prompt.active && text.prompt.kind == PROMPT_PALETTE) return !gui.prompt.active;
    return text.prompt.active == gui.prompt.active &&
           (!text.prompt.active || text.prompt.kind == gui.prompt.kind);
}

static bool same_message(void)
{
    static bool menu;
    bool was = menu;
    menu = text.prompt.active && text.prompt.kind == PROMPT_PALETTE;
    return menu || strcmp(text.message, gui.message) == 0 ||
           (was && strcmp(text.message, "Cancelled") == 0 && gui.message[0] == '\0');
}

static void agree(const char *what)
{
    bool message = same_message();
    tam_str_t a = whole(&text), b = whole(&gui);
    int row = -1, col = -1;
    const char *wrong =
        strcmp(a, b) != 0 ? "the text" :
        text.cx_line != gui.cx_line || text.cx_col != gui.cx_col ? "the cursor" :
        text.sel.active != gui.sel.active ||
            (text.sel.active && memcmp(&text.sel.anchor, &gui.sel.anchor, sizeof(loc_t)) != 0)
            ? "the selection" :
        text.dirty != gui.dirty ? "whether it changed" :
        text.tabs.count != gui.tabs.count || text.tabs.active != gui.tabs.active ? "the tabs" :
        text.running != gui.running ? "whether it is over" :
        !same_prompt() ? "the prompt" :
        !message ? "the message" :
        !text.prompt.active && gui.running && !same_cells(&row, &col) ? "the cells" : NULL;
    checks++;
    if (wrong != NULL) {
        failed++;
        fprintf(stderr, "after %s, %s differs:\n"
                "  text   %zu:%zu top %zu prompt %d \"%s\" %.20s\n"
                "  window %zu:%zu top %zu prompt %d \"%s\" %.20s\n  at cell %d:%d\n",
                what, wrong, text.cx_line, text.cx_col, text.active_view->top_line,
                (int)text.prompt.kind, text.message, a,
                gui.cx_line, gui.cx_col, gui.active_view->top_line,
                (int)gui.prompt.kind, gui.message, b, row, col);
    }
    tam_str_free(a);
    tam_str_free(b);
}

/* ---- Keys ---- */

static const struct { char name[10]; uint32_t code; char csi; int number; } named[] = {
    {"Up", 103, 'A', 1}, {"Down", 108, 'B', 1}, {"Right", 106, 'C', 1},
    {"Left", 105, 'D', 1}, {"Home", 102, 'H', 1}, {"End", 107, 'F', 1},
    {"PageUp", 104, '~', 5}, {"PageDown", 109, '~', 6}, {"Delete", 111, '~', 3},
    {"Insert", 110, '~', 2}, {"Enter", 28, 0, '\r'}, {"Tab", 15, 0, '\t'},
    {"Escape", 1, 0, 27}, {"Backspace", 14, 0, 127}, {"F3", 61, 'R', 1},
};

/* The key of a character on a US keyboard. */
static uint32_t code_of(char c, bool *shift)
{
    static const struct { uint32_t first; const char *plain, *shifted; } rows[] = {
        {2, "1234567890-=", "!@#$%^&*()_+"}, {16, "qwertyuiop[]", "QWERTYUIOP{}"},
        {30, "asdfghjkl;'`", "ASDFGHJKL:\"~"}, {43, "\\zxcvbnm,./", "|ZXCVBNM<>?"},
        {57, " ", ""},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        const char *at = strchr(rows[i].plain, c);
        *shift = at == NULL;
        if (at != NULL) return rows[i].first + (uint32_t)(at - rows[i].plain);
        at = strchr(rows[i].shifted, c);
        if (at != NULL) return rows[i].first + (uint32_t)(at - rows[i].shifted);
    }
    fprintf(stderr, "no key for '%c'\n", c);
    exit(2);
}

static void win_code(uint32_t code, bool ctrl, bool alt, bool shift)
{
    if (win.over) return;
    if (ctrl) atom__test_key(win.win, 29, true);
    if (alt) atom__test_key(win.win, 56, true);
    if (shift) atom__test_key(win.win, 42, true);
    atom__test_key(win.win, code, true);
    atom__test_key(win.win, code, false);
    if (shift) atom__test_key(win.win, 42, false);
    if (alt) atom__test_key(win.win, 56, false);
    if (ctrl) atom__test_key(win.win, 29, false);
    settle();
}

static void text_bytes(const char *bytes, size_t len)
{
    if (!text.running) return;
    text_input(&text, &text_paste, (const unsigned char *)bytes, len);
    if (text.running) text_timeout(&text, &text_paste);
}

/* One key by name, "Ctrl+Shift+Left" or "Alt+m", to one face or both. */
static void press(const char *name, bool to_text)
{
    bool ctrl = false, alt = false, shift = false;
    const char *key = name;
    for (;;) {
        if (strncmp(key, "Ctrl+", 5) == 0) ctrl = true, key += 5;
        else if (strncmp(key, "Alt+", 4) == 0) alt = true, key += 4;
        else if (strncmp(key, "Shift+", 6) == 0) shift = true, key += 6;
        else break;
    }
    char bytes[32];
    int len = 0;
    uint32_t code = 0;
    if (key[1] == '\0') {
        bool upper;
        code = code_of(*key, &upper);
        shift |= upper;
        char c = *key;
        if (shift && c >= 'a' && c <= 'z') c = (char)(c - 32);
        len = snprintf(bytes, sizeof(bytes), "%s%c", alt ? "\033" : "",
                       ctrl ? (char)(c & 0x1f) : c);
    } else {
        for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
            if (strcmp(named[i].name, key) != 0) continue;
            code = named[i].code;
            int mods = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
            if (named[i].csi == 0)
                len = snprintf(bytes, sizeof(bytes), "%s%c", alt ? "\033" : "", named[i].number);
            else if (mods > 1)
                len = snprintf(bytes, sizeof(bytes), "\033[%d;%d%c", named[i].number, mods,
                               named[i].csi);
            else if (named[i].csi == '~')
                len = snprintf(bytes, sizeof(bytes), "\033[%d~", named[i].number);
            else
                len = snprintf(bytes, sizeof(bytes), "\033%c%c", *key == 'F' ? 'O' : '[',
                               named[i].csi);
        }
        if (code == 0) {
            fprintf(stderr, "no key %s\n", name);
            exit(2);
        }
    }
    win_code(code, ctrl, alt, shift);
    if (!to_text) return;
    text_bytes(bytes, (size_t)len);
    if (text.running && !win.over) text_show();
}

static void type(const char *s, bool to_text)
{
    for (; *s != '\0'; s++) press((char[]){*s, '\0'}, to_text);
}

/* Keys by name separated by spaces; 'words' in quotes are typed. */
static void keys(const char *all, bool to_text)
{
    char one[256];
    while (*all != '\0') {
        bool quoted = *all == '\'';
        if (quoted) all++;
        size_t len = strcspn(all, quoted ? "'" : " ");
        snprintf(one, sizeof(one), "%.*s", (int)len, all);
        all += len + (all[len] != '\0' ? 1 : 0);
        if (quoted && *all == ' ') all++;
        if (quoted) type(one, to_text);
        else press(one, to_text);
        if (to_text) agree(one);
    }
}

#define BOTH(all) keys(all, true)
#define ONLY(all) keys(all, false)

/* ---- Both faces ---- */

static const char *const poem =
    "/* one */\nint two = 2;\n\tthree\nvier \xc3\xa9t\xc3\xa9 \xe6\xbc\xa2\xe5\xad\x97 end\n"
    "five five five\nsix\nseven\n";

static void write_long(const char *name)
{
    FILE *f = fopen(name, "w");
    if (f == NULL) exit(2);
    for (int i = 1; i <= 300; i++) fprintf(f, "line %d of the long one\n", i);
    fclose(f);
}

static void test_agree(unsigned scale)
{
    static const char *const scripts[] = {
        "'hello world' Enter Enter 'x = (1 + 2);' Up Up End Backspace Delete Home Tab",
        "Down Down Right Right Shift+Right Shift+Down Ctrl+c Ctrl+End Ctrl+v Ctrl+z Ctrl+y",
        "Down Down Down End Left Left Left Shift+Left Ctrl+x Home Ctrl+v",
        "Ctrl+Right Ctrl+Right Ctrl+Shift+Left Ctrl+Left Shift+End Ctrl+a Down Ctrl+k Ctrl+k Ctrl+z",
        "Alt+m Down Down Right Alt+m Right Escape",
        "Down Alt+Down Alt+Down Alt+Up Alt+d Insert 'over' Insert 'in'",
        "Ctrl+f 'five' Enter Alt+j Alt+j F3 Alt+Shift+j",
        "Ctrl+f 'nothing here' Enter Ctrl+f 's' 'ix' Escape Ctrl+f Up Enter",
        "Alt+e 'goto 5' Enter Alt+e 'goto x' Enter Alt+e 'jump -2' Enter Alt+e 'nonsense' Enter",
        "Ctrl+e 'goto 4' Enter Ctrl+e Escape 'z'",
        "Alt+e 'replaceall five 5' Enter Ctrl+z Alt+e 'replace five 5' Enter y n y",
        "Alt+e 'replace five 5' Enter a Ctrl+z Alt+e 'replace five 5' Enter y Escape",
        "Alt+e 'set tabsize 8' Enter Alt+e 'set softwrap on' Enter Alt+e 'set ruler off' Enter",
        "Alt+Shift+Down Alt+Shift+Down 'mm' Backspace Escape Alt+c 'k'",
        "Alt+e 'vsplit' Enter Down Down 'left' Alt+i 'right' Alt+e 'hsplit' Enter Alt+i PageDown "
            "Alt+e 'unsplit' Enter",
        "Ctrl+n 'a new one' Alt+p Down 'old' Alt+1 Alt+2 Ctrl+d n",
        "'x' Ctrl+q Escape 'y' Ctrl+q n",
        "Ctrl+q",
    };
    put("poem.c", poem);
    for (size_t i = 0; i < sizeof(scripts) / sizeof(scripts[0]); i++) {
        /* What a script sets must not reach the next one. */
        remove("tam-edit/settings.ini");
        open_both("poem.c", 640, 480, scale);
        agree("opening");
        BOTH(scripts[i]);
        close_both();
    }
    write_long("long.txt");
    open_both("long.txt", 640, 480, scale);
    BOTH("PageDown PageDown PageUp Down Ctrl+End Up PageUp Ctrl+Home Alt+e 'goto 150' Enter "
         "Shift+PageDown Shift+PageUp Shift+Up Ctrl+f '200' Enter Up");
    close_both();
    /* Without a file. */
    open_both(NULL, 640, 480, scale);
    /* Both save the same file, so neither may notice the other. */
    BOTH("Alt+e 'set reload disabled' Enter 'text' Ctrl+s 'new.txt' Enter 'more' Ctrl+s Ctrl+q");
    CHECK(!gui.running && win.over);
    size_t len;
    char *saved = tam_fs_read("new.txt", 0, &len);
    CHECK(saved != NULL && strstr(saved, "text") != NULL && strstr(saved, "more") != NULL);
    free(saved);
    close_both();
}

/* ---- Only a window ---- */

static double cell_x(double col) /* from 0, in the document */
{
    int cols;
    atom_grid_size_get(win.grid, NULL, &cols);
    struct atom_rect r = atom_geometry(win.grid);
    return r.x + (col + 0.5) * (int)((r.w - 10) / cols);
}

static double cell_y(double row)
{
    int rows;
    atom_grid_size_get(win.grid, &rows, NULL);
    struct atom_rect r = atom_geometry(win.grid);
    return r.y + (row + 0.5) * r.h / (rows + 0.5);
}

static void click(double x, double y)
{
    atom__test_pointer(win.win, x, y);
    atom__test_button(win.win, true);
    atom__test_button(win.win, false);
    settle();
}

static void click_on(atom_widget *w)
{
    struct atom_rect r = atom_geometry(w);
    CHECK(r.w > 0 && r.h > 0);
    click(r.x + r.w / 2.0, r.y + r.h / 2.0);
}

static int gutter(void) { return gui.doc.count >= 1000 ? 5 : 4; }

static void test_pointer(void)
{
    remove("tam-edit/settings.ini");
    open_window("long.txt", 640, 480, 120);
    int row, col;
    click(cell_x(gutter() + 5), cell_y(3));
    CHECK(gui.cx_line == 3 && gui.cx_col == 5);
    CHECK(atom_grid_cursor_get(win.grid, &row, &col) && row == 3 && col == gutter() + 5);
    /* The first line can be clicked: no title is above it here. */
    click(cell_x(gutter() + 2), cell_y(0));
    CHECK(gui.cx_line == 0 && gui.cx_col == 2);
    atom__test_pointer(win.win, cell_x(gutter()), cell_y(2));
    atom__test_button(win.win, true);
    atom__test_pointer(win.win, cell_x(gutter() + 4), cell_y(4));
    atom__test_button(win.win, false);
    settle();
    CHECK(gui.sel.active && gui.sel.anchor.line == 2 && gui.cx_line == 4 && gui.cx_col == 4);

    /* The wheel moves the view only, and typing goes back to the cursor. */
    for (int i = 0; i < 20; i++) atom__test_axis(win.win, 0, 0, 120);
    settle();
    size_t top = gui.active_view->top_line;
    CHECK(top >= 20 && gui.cx_line == 4 && gui.sel.active);
    CHECK(!atom_grid_cursor_get(win.grid, NULL, NULL));
    const char *cell;
    char first[24], seen[24] = "";
    snprintf(first, sizeof(first), "%zu", top + 1);
    for (int i = 0; i < gutter(); i++)
        if (atom_grid_cell_get(win.grid, 0, i, &cell, NULL) && cell[0] > ' ')
            snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "%s", cell);
    CHECK(strcmp(first, seen) == 0);
    ONLY("Right");
    CHECK(gui.active_view->top_line < 10 && atom_grid_cursor_get(win.grid, NULL, NULL));
    for (int i = 0; i < 400; i++) atom__test_axis(win.win, 0, 0, 120);
    settle();
    CHECK(gui.active_view->top_line == view_last_top(gui.active_view, &gui.config));
    ONLY("x");
    CHECK(gui.active_view->top_line < 10 && gui.dirty);
    ONLY("Ctrl+z");

    /* The scrollbar's far end, and back. */
    struct atom_rect r = atom_geometry(win.grid);
    atom__test_pointer(win.win, r.x + r.w - 3, r.y + 3);
    atom__test_button(win.win, true);
    atom__test_pointer(win.win, r.x + r.w - 3, r.y + r.h - 1);
    settle();
    CHECK(gui.active_view->top_line == view_last_top(gui.active_view, &gui.config));
    atom__test_pointer(win.win, r.x + r.w - 3, r.y);
    atom__test_button(win.win, false);
    settle();
    CHECK(gui.active_view->top_line == 0);
    /* Click once to unlock the sticky scrollbar (tam-atom 0.6.38). */
    atom__test_button(win.win, true);
    atom__test_button(win.win, false);
    settle();

    /* Right click pastes what was copied here when the desktop has nothing. */
    ONLY("Ctrl+Home Shift+Right Shift+Right Ctrl+c Escape");
    size_t before = gui.doc.lens[5];
    atom__test_pointer(win.win, cell_x(gutter()), cell_y(5));
    atom__test_button_n(win.win, 0x111, true);
    atom__test_button_n(win.win, 0x111, false);
    settle();
    CHECK(gui.doc.lens[5] == before + 2 || gui.doc.lens[0] > strlen("line 1 of the long one"));
    close_window();
}

static bool find_open(void) { return atom_find_bar_is_open(win.bar); }

static void test_parts(void)
{
    remove("tam-edit/settings.ini");
    put("poem.c", poem);
    open_window("poem.c", 720, 480, 120);
    CHECK(!atom_visible_get(win.tabs) && !atom_visible_get(win.question));
    CHECK(strstr(win.hints, "Ctrl+E") != NULL && strstr(win.hints, "Ctrl+Q") != NULL);

    /* The find bar: matches while typing, on with the arrows, and Escape goes
     * back to where the search began. */
    ONLY("Down Ctrl+f 'five'");
    CHECK(find_open() && gui.cx_line == 4 && gui.cx_col == 0 && gui.sel.active);
    ONLY("Down");
    CHECK(find_open() && gui.cx_line == 4 && gui.cx_col == 5 && gui.sel.active);
    ONLY("Down Up Up");
    CHECK(gui.cx_line == 4 && gui.cx_col == 0);
    ONLY("Escape");
    CHECK(!find_open() && gui.cx_line == 1 && !gui.prompt.active);
    ONLY("Ctrl+f 'five' Down Enter");
    CHECK(!find_open() && gui.cx_line == 4 && gui.cx_col == 5);
    /* A click in the text ends a search and keeps what was found. */
    ONLY("Ctrl+Home Ctrl+f 'six'");
    click(cell_x(gutter() + 1), cell_y(1));
    CHECK(!find_open() && !gui.prompt.active && gui.cx_line == 1 && gui.cx_col == 1);
    CHECK(strcmp(gui.search.query, "six") == 0);

    /* Tab completes a command, and Up brings the last one back. */
    ONLY("Alt+e 'got' Tab");
    CHECK(strncmp(atom_find_bar_text_get(win.bar), "goto", 4) == 0);
    ONLY("Escape Alt+e 'goto 3' Enter Alt+e Up");
    CHECK(gui.cx_line == 2 && strcmp(atom_find_bar_text_get(win.bar), "goto 3") == 0);
    ONLY("Escape");
    CHECK(!find_open());

    /* Guide takes input without executing a command. */
    size_t before_guide = gui.cx_line;
    ONLY("Ctrl+g / 'goto 6' Escape Escape");
    CHECK(gui.cx_line == before_guide);
    ONLY("Ctrl+e 'goto 6' Enter");
    CHECK(gui.cx_line == 5);
    ONLY("Ctrl+e 'select all' Enter");
    CHECK(gui.sel.active && gui.sel.cursor.line >= 6);
    ONLY("Escape Ctrl+e 'larger' Enter");
    CHECK(atom_grid_zoom_get(win.grid) == 110);
    ONLY("Ctrl+- Ctrl+- Ctrl+0 Ctrl+=");
    CHECK(atom_grid_zoom_get(win.grid) == 110);
    ONLY("Ctrl+0");

    /* The question while replacing is under the text, with buttons. */
    ONLY("Ctrl+Home Alt+e 'replace five 5' Enter");
    CHECK(atom_visible_get(win.question) && gui.prompt.kind == PROMPT_REPLACE_CONFIRM);
    click_on(win.answers[1]);
    CHECK(atom_visible_get(win.question) && gui.cx_col > 0);
    click_on(win.answers[0]);
    click_on(win.answers[3]);
    CHECK(!atom_visible_get(win.question) && !gui.prompt.active);
    CHECK(strcmp(gui.doc.lines[4], "five 5 five") == 0);

    /* Tabs are buttons. */
    ONLY("Ctrl+n");
    CHECK(gui.tabs.count == 2 && atom_visible_get(win.tabs) && win.tab_row_count == 2);
    click_on(win.tab_row[0]);
    CHECK(gui.tabs.active == 0 && gui.doc.count >= 7);
    ONLY("'x'");
    CHECK(strchr(gui.doc.lines[4], 'x') != NULL);
    for (int i = 0; i < 40; i++) ONLY("Ctrl+n");
    CHECK(gui.tabs.count == 42 && win.tab_row_count >= 3 && win.tab_row_count < 20);
    ONLY("Alt+1");
    CHECK(gui.tabs.active == 0);

    /* A command that takes its time, seen by the loop. */
    ONLY("Alt+e 'run echo done' Enter");
    for (int i = 0; i < 300 && gui.bg_job.active; i++) {
        tam_loop_iterate(atom_main_loop(), 10);
    }
    CHECK(!gui.bg_job.active && strcmp(gui.message, "Finished (0): echo done") == 0);
    CHECK(gui.active_view->buf->scratch && strcmp(gui.doc.lines[0], "done") == 0);
    CHECK(win.job_fd < 0 && win.job_timer == 0);

    /* The X asks before it loses anything. */
    atom_emit(win.win, ATOM_CLOSE);
    settle();
    CHECK(gui.running && gui.prompt.active);
    ONLY("Escape");
    CHECK(gui.running && !gui.prompt.active && !atom_visible_get(win.question));
    close_window();
}

static void test_disk(void)
{
    remove("tam-edit/settings.ini");
    put("poem.c", poem);
    open_window("poem.c", 720, 480, 120);
    put("poem.c", "changed\n");
    struct timespec later[2] = {{.tv_sec = time(NULL) + 5}, {.tv_sec = time(NULL) + 5}};
    utimensat(AT_FDCWD, "poem.c", later, 0);
    ONLY("Right");
    CHECK(gui.prompt.active || strcmp(gui.doc.lines[0], "changed") == 0);
    if (gui.prompt.active) {
        ONLY("y");
        CHECK(!gui.prompt.active && strcmp(gui.doc.lines[0], "changed") == 0);
    }
    /* Unsaved, then closing: the terminal asks the same (test_agree). */
    ONLY("'x' Ctrl+q");
    CHECK(gui.running && atom_visible_get(win.question));
    ONLY("n");
    CHECK(gui.running && !atom_visible_get(win.question));
    ONLY("Ctrl+q");
    click_on(win.answers[0]);
    CHECK(!gui.running && win.over);
    /* Nothing after the end may do harm. */
    window_key(&win, &(tam_key_event_t){.type = TAM_KEY_CHAR, .codepoint = 'a'});
    close_window();
}

int main(void)
{
    private_home();
    tam_locale_init();
    if (chdir(getenv("HOME")) != 0 || atom_init() != 0) return 2;
    clipboard_init();
    test_agree(120);
    test_agree(180);
    test_pointer();
    test_parts();
    test_disk();
    clipboard_free();
    syntax_registry_free();
    atom_shutdown();
    printf("test_window: %d checks, %d failed\n", checks, failed);
    return failed > 0;
}
