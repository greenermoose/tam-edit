/* The editor in a window. The core decides what every key does and paints
 * the document in cells, as in a terminal; the header, tabs, find bar,
 * questions, Commands menu and status line are tam-atom's. */
#include "window.h"

#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "mouse.h"
#include "prompt.h"
#include "render.h"
#include "search.h"

#include <tam_loop.h>
#include <tam_ui.h>
#include <tam_uni.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define APP_ID "org.tamlinux.Edit"
#define WIDTH 900
#define HEIGHT 760
#define COMMANDS_MAX 256
#define TAB_CELLS 24 /* of a name in the row of tabs */
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static void after(struct window *w);

/* ---- The document --------------------------------------------------------- */

static struct atom_grid_style grid_style(tam_tui_style_t s)
{
    return (struct atom_grid_style){s.fg, s.bg, s.attrs};
}

static void put(void *ctx, int row, int col, int cells, const char *text,
                size_t len, tam_tui_style_t style)
{
    atom_grid_put(ctx, row, col, cells, text, len, grid_style(style));
}

static void fill(void *ctx, tam_tui_rect_t area, tam_tui_style_t style)
{
    atom_grid_fill(ctx, area.row, area.col, area.rows, area.cols, grid_style(style));
}

/* A line where the two parts leave room for one. */
static void split(void *ctx, const pane_node_t *node, const view_t *focused)
{
    static const struct atom_grid_style line = {-1, -1, ATOM_GRID_DIM};
    tam_tui_rect_t at[2];
    pane_split_areas(node, focused, NULL, at);
    bool stacked = node->type == PANE_SPLIT_H;
    if (at[0].rows <= 0 || at[0].cols <= 0 || at[1].rows <= 0 || at[1].cols <= 0)
        return;
    int from = stacked ? at[0].row + at[0].rows : at[0].col + at[0].cols;
    int to = stacked ? at[1].row : at[1].col;
    for (; from < to; from++)
        for (int i = 0; i < (stacked ? node->w : node->h); i++)
            if (stacked)
                atom_grid_put(ctx, from, node->x + i, 1, "\xe2\x94\x80", 3, line);
            else
                atom_grid_put(ctx, node->y + i, from, 1, "\xe2\x94\x82", 3, line);
}

static void paint(atom_widget *grid, int rows, int cols, void *data)
{
    struct window *w = data;
    editor_t *ed = w->ed;
    editor_layout_in(ed, (tam_tui_rect_t){0, 0, rows, cols});
    render_body(ed, &(render_to_t){put, fill, split, grid});
    int row, col;
    if (render_cursor(ed, &row, &col))
        atom_grid_cursor_set(grid, row, col, ed->config.overwrite
                             ? ATOM_GRID_CURSOR_BLOCK : ATOM_GRID_CURSOR_BAR);
    const view_t *v = ed->active_view;
    if (v != NULL)
        atom_grid_bar_set(grid, v->top_line, view_last_top(v, &ed->config));
}

/* ---- Around the document -------------------------------------------------- */

static void on_tab(atom_widget *button, void *data)
{
    struct window *w = data;
    w->ed->drag_view = 0;
    actions_select_tab(w->ed, (size_t)(uintptr_t)atom_data_get(button));
    atom_focus(w->grid);
    after(w);
}

/* A name in at most TAB_CELLS cells, with its end when it is longer: that is
 * where names that start alike differ. */
static int tab_label(const tab_t *tab, char *out, size_t cap)
{
    char name[256];
    tab_get_title(tab, name, sizeof(name));
    size_t len = strlen(name), at = 0;
    while (tam_uni_str_width(name + at, len - at) > TAB_CELLS - 1)
        at += tam_uni_grapheme_next(name + at, len - at);
    snprintf(out, cap, "%s%s%s", at > 0 ? "\xe2\x80\xa6" : "", name + at,
             tab_is_dirty(tab) ? " [+]" : "");
    return tam_uni_str_width(out, strlen(out));
}

static void add_count(struct window *w, size_t count)
{
    char text[24];
    snprintf(text, sizeof(text), "+%zu", count);
    atom_widget *label = atom_label_add(w->tabs, text);
    atom_style(label, "small");
    w->tab_row[w->tab_row_count++] = label;
}

/* As many tabs around the current one as fit. */
static void show_tabs(struct window *w)
{
    const editor_t *ed = w->ed;
    const tab_list_t *tabs = &ed->tabs;
    bool shown = tabs->count > 0 && (ed->config.tabbar == TABBAR_ON ||
                 (ed->config.tabbar == TABBAR_AUTO && tabs->count > 1));
    int cols;
    atom_grid_size_get(w->grid, NULL, &cols);
    char label[320], all[sizeof(w->shown_tabs)] = "";
    size_t from = tabs->active, to = tabs->active;
    if (shown) {
        int room = cols - 12 - tab_label(tabs->tabs[from], label, sizeof(label)) - 4;
        for (bool more = true; more && to - from + 1 < WINDOW_TABS;) {
            more = false;
            for (int side = 0; side < 2; side++) {
                if (side == 0 ? to + 1 >= tabs->count : from == 0) continue;
                size_t next = side == 0 ? to + 1 : from - 1;
                int cells = tab_label(tabs->tabs[next], label, sizeof(label)) + 4;
                if (cells > room) continue;
                room -= cells;
                if (side == 0) to++;
                else from--;
                more = true;
            }
        }
        snprintf(all, sizeof(all), "%zu %zu %zu %zu", from, to, tabs->active, tabs->count);
        for (size_t i = from; i <= to; i++) {
            size_t used = strlen(all);
            tab_label(tabs->tabs[i], label, sizeof(label));
            snprintf(all + used, sizeof(all) - used, "\n%s", label);
        }
    }
    if (strcmp(all, w->shown_tabs) == 0) return;
    memcpy(w->shown_tabs, all, sizeof(all));
    while (w->tab_row_count > 0) atom_del(w->tab_row[--w->tab_row_count]);
    atom_visible_set(w->tabs, shown);
    if (!shown) return;
    if (from > 0) add_count(w, from);
    for (size_t i = from; i <= to; i++) {
        tab_label(tabs->tabs[i], label, sizeof(label));
        atom_widget *button = atom_button_add(w->tabs, label);
        atom_style(button, i == tabs->active ? "accent" : "flat");
        atom_data_set(button, (void *)(uintptr_t)i);
        atom_on(button, ATOM_CLICKED, on_tab, w);
        w->tab_row[w->tab_row_count++] = button;
    }
    if (to + 1 < tabs->count) add_count(w, tabs->count - 1 - to);
}

static void show_words(struct window *w)
{
    editor_t *ed = w->ed;
    const char *path = ed->path != NULL && ed->path[0] != '\0' ? ed->path : "[No Name]";
    const char *base = strrchr(path, '/');
    char text[512];
    snprintf(text, sizeof(text), "%.480s%s", path, ed->dirty ? " [+]" : "");
    atom_win_header_subject_set(w->header, text);
    snprintf(text, sizeof(text), "%.480s%s - tam-edit",
             base != NULL && base[1] != '\0' ? base + 1 : path, ed->dirty ? " [+]" : "");
    atom_win_title_set(w->win, text);

    char state[352];
    render_state(ed, state, sizeof(state));
    const char *left = ed->message[0] != '\0' ? ed->message : w->hints;
    if (tam_tui_press_waiting(&w->press)) left = w->press.first;
    atom_status_set(w->status, left, state);
    if (atom_find_bar_is_open(w->bar)) atom_find_bar_note_set(w->bar, ed->message);
}

static void make_hints(struct window *w)
{
    static const char *const ids[] = {"execute", "save", "find", "guidance", "quit"};
    static const char *const names[] = {"Commands", "Save", "Find", "Guide", "Quit"};
    w->hints[0] = '\0';
    for (size_t i = 0; i < COUNT(ids); i++) {
        char key[32];
        size_t used = strlen(w->hints);
        if (tam_tui_actions_key(actions_table(w->ed), EDIT_CONTEXT, ids[i], key, sizeof(key)))
            snprintf(w->hints + used, sizeof(w->hints) - used, "%s%s %s",
                     used > 0 ? "   " : "", key, names[i]);
    }
}

/* ---- Prompts -------------------------------------------------------------- */

static bool edit_line(atom_widget *from, uint32_t key, bool shift, const char *text,
                      char *out, size_t cap, void *data)
{
    (void)from;
    struct window *w = data;
    if (key != ATOM_KEY_TAB)
        return prompt_recall_line(w->ed, text, key == ATOM_KEY_UP ? -1 : 1, out, cap);
    return prompt_complete_line(w->ed, text, shift ? -1 : 1, out, cap);
}

static bool takes_line(const char *text, void *data)
{
    (void)data;
    return prompt_takes_line(text);
}

static void run_line(atom_widget *owner, const char *text, void *data)
{
    (void)owner;
    struct window *w = data;
    if (!w->ed->prompt.active) prompt_open_command(w->ed);
    prompt_submit(w->ed, text);
    after(w);
}

static void chosen(atom_widget *owner, const char *id, void *data)
{
    (void)owner;
    window_action(data, id);
}

/* Every command with its key: the menu and the guide in one. */
static void open_menu(struct window *w)
{
    static const char *const views[] = {EDIT_CONTEXT, EDIT_WINDOW_CONTEXT};
    const tam_tui_actions_t *table = actions_table(w->ed);
    struct atom_command commands[COMMANDS_MAX];
    static char keys[COMMANDS_MAX][32];
    size_t count = 0;
    for (size_t i = 0; i < COUNT(views); i++) {
        const tam_tui_action_t *list[COMMANDS_MAX];
        size_t n = tam_tui_actions_list(table, views[i], list, COMMANDS_MAX);
        for (size_t k = 0; k < n && count < COMMANDS_MAX; k++) {
            const char *id = list[k]->id;
            if (strcmp(id, "execute") == 0 || strcmp(id, "guidance") == 0) continue;
            bool bound = tam_tui_actions_key(table, views[i], id, keys[count],
                                             sizeof(keys[count]));
            commands[count] = (struct atom_command){id, list[k]->title,
                                                    bound ? keys[count] : NULL};
            count++;
        }
    }
    static const struct atom_command_line line = {takes_line, edit_line, run_line};
    /* Completion works on the core's prompt, so there is one meanwhile. It
     * does not count as open: nothing says when the menu is left. */
    prompt_open_command(w->ed);
    prompt_t *p = &w->ed->prompt;
    p->active = false;
    if (atom_commands_open_line(w->grid, "Commands", commands, count, &line, chosen, w) < 0)
        editor_set_message(w->ed, "Answer the question first");
}

static void give_key(struct window *w, uint32_t cp)
{
    prompt_handle_key(w->ed, &(tam_key_event_t){
        .type = cp == 27 ? TAM_KEY_ESC : TAM_KEY_CHAR, .codepoint = cp == 27 ? 0 : cp});
}

/* What can be answered, with the key that does it in a terminal too. */
static const struct answer { const char *label; uint32_t key; }
    replace_answers[] = {{"Replace", 'y'}, {"Skip", 'n'}, {"All", 'a'}, {"Stop", 27}},
    save_answers[] = {{"Save", 'y'}, {"Do not save", 'n'}, {"Cancel", 27}},
    discard_answers[] = {{"Discard", 'y'}, {"Cancel", 27}},
    reload_answers[] = {{"Reload", 'y'}, {"Keep mine", 27}};

/* A question stays until it is answered. */
static bool asked(const struct window *w)
{
    return atom_visible_get(w->question);
}

static void on_answer(atom_widget *button, void *data)
{
    struct window *w = data;
    if (!w->ed->prompt.active) return;
    w->ed->prompt.ui_open = false;
    give_key(w, (uint32_t)(uintptr_t)atom_data_get(button));
    after(w);
}

/* A question under the document, which stays in sight. The document keeps the
 * keyboard: y, n and so on answer it. */
static void ask(struct window *w, const char *text, const struct answer *answers,
                size_t count)
{
    atom_label_text_set(w->question_text, text);
    for (size_t i = 0; i < COUNT(w->answers); i++) {
        atom_visible_set(w->answers[i], i < count);
        if (i >= count) continue;
        char label[48];
        snprintf(label, sizeof(label), "%s  %s", answers[i].label,
                 answers[i].key == 27 ? "Esc" : (char[]){(char)answers[i].key, '\0'});
        atom_button_text_set(w->answers[i], label);
        atom_data_set(w->answers[i], (void *)(uintptr_t)answers[i].key);
    }
    atom_visible_set(w->question, true);
}

/* Show the prompt that the core has open, if it is another one. */
static void show_prompt(struct window *w)
{
    editor_t *ed = w->ed;
    prompt_t *p = &ed->prompt;
    if (p->active && p->ui_open) return;
    w->capture = false;
    if (!p->active) {
        atom_visible_set(w->question, false);
        atom_find_bar_close(w->bar);
        return;
    }
    if (p->kind == PROMPT_PALETTE) {
        w->menu = true;
        return;
    }
    bool line = p->kind == PROMPT_COMMAND || p->kind == PROMPT_FIND ||
                p->kind == PROMPT_FIND_LITERAL || p->kind == PROMPT_GOTO ||
                p->kind == PROMPT_SAVE_AS || p->kind == PROMPT_SHELL;
    if (!line) atom_find_bar_close(w->bar);
    p->ui_open = true;
    switch (p->kind) {
    case PROMPT_SHOW_KEY:
        w->capture = true;
        editor_set_message(ed, "%s", p->label);
        break;
    case PROMPT_REPLACE_CONFIRM:
        ask(w, p->label, replace_answers, COUNT(replace_answers));
        break;
    case PROMPT_QUIT_CONFIRM:
        ask(w, p->label, save_answers, COUNT(save_answers));
        break;
    case PROMPT_DISCARD_QUIT:
    case PROMPT_CONFIRM_CLOSE:
        ask(w, p->label, discard_answers, COUNT(discard_answers));
        break;
    case PROMPT_CONFIRM_RELOAD:
        ask(w, p->label, reload_answers, COUNT(reload_answers));
        break;
    default:
        atom_visible_set(w->question, false);
        atom_find_bar_open(w->bar, p->label, p->buf,
                           p->kind == PROMPT_FIND || p->kind == PROMPT_FIND_LITERAL);
        break;
    }
}

static void bar_changed(atom_widget *bar, const char *text, void *data)
{
    (void)bar;
    struct window *w = data;
    if (!w->ed->prompt.active) return;
    prompt_use_line(w->ed, text);
    after(w);
}

static void bar_done(atom_widget *bar, const char *text, void *data)
{
    (void)bar;
    struct window *w = data;
    if (!w->ed->prompt.active) return;
    if (text != NULL) prompt_submit(w->ed, text);
    else give_key(w, 27);
    after(w);
}

/* The arrows find on, and leave the bar open. */
static void bar_step(atom_widget *bar, bool back, void *data)
{
    (void)bar;
    struct window *w = data;
    if (!w->ed->prompt.active) return;
    search_inc_step(w->ed, back);
    after(w);
}

/* ---- What the user does --------------------------------------------------- */

static bool zoom(struct window *w, const char *id)
{
    int percent = atom_grid_zoom_get(w->grid);
    if (strcmp(id, "zoom-in") == 0) percent += 10;
    else if (strcmp(id, "zoom-out") == 0) percent -= 10;
    else if (strcmp(id, "zoom-reset") == 0) percent = 100;
    else return false;
    atom_grid_zoom_set(w->grid, percent);
    editor_set_message(w->ed, "Text size %d%%", atom_grid_zoom_get(w->grid));
    return true;
}

static void ask_guide(void *ctx);

static void act(struct window *w, const char *id, tam_key_event_t key)
{
    if (id && !strcmp(id, "guidance")) {
        ask_guide(w);
        return;
    }
    if (id != NULL && zoom(w, id)) {
        ;
    } else if (id != NULL && !strcmp(id, "execute")) {
        w->menu = true;
    } else {
        actions_handle_event(w->ed, &(tam_tui_event_t){
            .type = id != NULL ? TAM_TUI_EVENT_ACTION : TAM_TUI_EVENT_TEXT,
            .action = id, .key = key, .codepoint = key.codepoint});
    }
    after(w);
}

void window_action(struct window *w, const char *id)
{
    act(w, id, (tam_key_event_t){0});
}

bool window_key(struct window *w, const tam_key_event_t *key)
{
    editor_t *ed = w->ed;
    if (w->over) return true;
    if (w->capture || asked(w)) {
        if (key->type == TAM_KEY_CHAR && key->mods == TAM_MOD_CTRL && key->codepoint == 'g') {
            ask_guide(w);
            return true;
        }
        ed->prompt.ui_open = false;
        prompt_handle_key(ed, key);
        after(w);
        return true;
    }
    const tam_tui_actions_t *table = actions_table(ed);
    bool second = tam_tui_press_waiting(&w->press);
    const char *id = tam_tui_actions_press(table, EDIT_CONTEXT, &w->press, key);
    if (id == NULL && !second && !tam_tui_press_waiting(&w->press))
        id = tam_tui_actions_lookup(table, EDIT_WINDOW_CONTEXT, key);
    if (id == NULL && (second || tam_tui_press_waiting(&w->press))) {
        show_words(w);
        return true;
    }
    act(w, id, *key);
    return true;
}

static bool on_key(atom_widget *grid, const tam_key_event_t *key, void *data)
{
    (void)grid;
    return window_key(data, key);
}

/* A click in the document ends a line that is being asked for. What was
 * found stays found. */
static void leave_line(struct window *w)
{
    prompt_t *p = &w->ed->prompt;
    if (!p->active || !atom_find_bar_is_open(w->bar)) return;
    if ((p->kind == PROMPT_FIND || p->kind == PROMPT_FIND_LITERAL) && p->len > 0)
        prompt_submit(w->ed, p->buf);
    else
        give_key(w, 27);
}

static void on_mouse(atom_widget *grid, const tam_key_event_t *mouse, void *data)
{
    (void)grid;
    struct window *w = data;
    if (w->over) return;
    if (!mouse->motion && !mouse->release) leave_line(w);
    if (w->ed->prompt.active) {
        show_prompt(w);
        return;
    }
    mouse_handle_event(w->ed, mouse);
    after(w);
}

static void on_wheel(atom_widget *grid, int row, int col, int lines, void *data)
{
    (void)grid;
    struct window *w = data;
    editor_t *ed = w->ed;
    if (w->over || ed->tabs.active >= ed->tabs.count) return;
    view_t *v = pane_hit_test(ed->tabs.tabs[ed->tabs.active]->root, col - 1, row - 1);
    if (v == NULL) return;
    editor_sync_to_active(ed);
    editor_scroll_view(ed, v, (long)v->top_line + lines);
    atom_grid_refresh(w->grid);
}

static void on_scroll(atom_widget *grid, size_t first, void *data)
{
    (void)grid;
    struct window *w = data;
    if (w->over) return;
    editor_scroll_view(w->ed, w->ed->active_view, (long)first);
    atom_grid_refresh(w->grid);
}

static void on_paste(atom_widget *grid, const char *text, size_t len, void *data)
{
    (void)grid;
    struct window *w = data;
    if (w->over) return;
    /* As in a terminal, what was copied here when the desktop has nothing. */
    if (text == NULL) text = clipboard_own(&len);
    editor_paste(w->ed, text, len);
    after(w);
}

static bool copy_text(void *ctx, const char *text, size_t len)
{
    return atom_grid_copy(((struct window *)ctx)->grid, text, len);
}

static void ask_paste(void *ctx)
{
    atom_grid_paste(((struct window *)ctx)->grid);
}

static void ask_guide(void *ctx)
{
    struct window *w = ctx;
    atom_guide_open(w->grid, &(tam_guide_t){
        .program = "tam-edit", .version = TAM_EDIT_VERSION,
        .context = "Editing text",
        .intro = "Type to edit. Select text to copy or replace it. Save to keep your changes.",
        .actions = actions_table(w->ed), .view = EDIT_CONTEXT,
        .window_view = EDIT_WINDOW_CONTEXT });
}

static void close_window(struct window *w)
{
    if (w->over) return;
    if (w->ed->prompt.active) give_key(w, 27);
    window_action(w, "quit");
}

static void on_close(atom_widget *win, void *data)
{
    (void)win;
    close_window(data);
}

/* Ctrl+C in the terminal behind the window, or that terminal closing, must
 * not lose what was typed: they ask as the X does. */
static void on_signal(int signo, void *data)
{
    struct window *w = data;
    if (signo != SIGTERM) {
        close_window(w);
        return;
    }
    w->ed->running = false;
    after(w);
}

static void on_keys_file(int fd, unsigned events, void *data)
{
    (void)events;
    struct window *w = data;
    if (actions_keys_signaled(w->ed, fd)) {
        actions_reload_files(w->ed);
        atom_guide_refresh(w->grid);
    }
    after(w);
}

/* ---- Commands that run beside the editor ---------------------------------- */

static bool on_job_time(void *data)
{
    struct window *w = data;
    w->job_timer = 0;
    int ms;
    if (shell_bg_check_timeout(&w->ed->bg_job, &ms)) editor_show_job(w->ed);
    after(w);
    return false;
}

static void on_job(int fd, unsigned events, void *data)
{
    (void)fd;
    (void)events;
    struct window *w = data;
    if (shell_bg_poll_read(&w->ed->bg_job)) return;
    editor_show_job(w->ed);
    after(w);
}

static void watch_job(struct window *w)
{
    shell_bg_t *job = &w->ed->bg_job;
    struct atom_loop *loop = atom_main_loop();
    int fd = job->active && !w->over ? job->pipe_fd : -1;
    if (fd != w->job_fd) {
        if (w->job_fd >= 0) atom_loop_unwatch(loop, w->job_fd);
        w->job_fd = fd >= 0 && atom_loop_watch(loop, fd, ATOM_FD_READ, on_job, w) == 0
                    ? fd : -1;
    }
    int ms;
    if (fd < 0) {
        atom_loop_timer_cancel(loop, w->job_timer);
        w->job_timer = 0;
    } else if (w->job_timer == 0 && !shell_bg_check_timeout(job, &ms)) {
        w->job_timer = atom_loop_timer(loop, (uint64_t)ms, on_job_time, w);
    }
}

/* ---- Putting it together -------------------------------------------------- */

/* Show what an event changed. */
static void after(struct window *w)
{
    editor_t *ed = w->ed;
    if (w->over) return;
    if (!ed->running) {
        w->over = true;
        watch_job(w);
        atom_quit(0);
        return;
    }
    editor_check_disk(ed);
    ed->force_redraw = false;
    show_prompt(w);
    if (w->menu) {
        w->menu = false;
        open_menu(w);
    }
    watch_job(w);
    atom_grid_refresh(w->grid);
    show_tabs(w);
    make_hints(w);
    show_words(w);
}

/* The number of tabs that fit depends on the width. */
static void after_layout(void *data)
{
    struct window *w = data;
    if (!w->over) show_tabs(w);
}

static void on_layout(atom_widget *win, int width, void *data)
{
    (void)win;
    (void)width;
    atom_loop_defer(atom_main_loop(), after_layout, data);
}

bool window_open(struct window *w, atom_widget *win, editor_t *ed)
{
    *w = (struct window){.ed = ed, .win = win, .keys_fd = -1, .job_fd = -1};
    w->hooks = (edit_window_t){ask_paste, ask_guide, w};
    ed->window = &w->hooks;
    clipboard_use(copy_text, w);
    if (!actions_ui_init(ed)) return false;

    const struct atom_grid_model grid = {
        .paint = paint, .key = on_key, .mouse = on_mouse, .wheel = on_wheel,
        .scroll = on_scroll, .paste = on_paste, .data = w};
    const struct atom_find_bar_model bar = {
        .changed = bar_changed, .done = bar_done, .step = bar_step, .edit = edit_line,
        .data = w};
    atom_style(win, "flush");
    atom_widget *box = atom_box_add(win, ATOM_VERTICAL);
    atom_expand(box, 1, 1);
    atom_box_padding_set(box, 0);
    atom_box_spacing_set(box, 0);
    w->header = atom_win_header_add(box, "tam-edit", TAM_EDIT_VERSION);
    w->tabs = atom_box_add(box, ATOM_HORIZONTAL);
    w->grid = atom_grid_add(box, &grid);
    atom_guide_bind(box, ask_guide, w);
    w->bar = atom_find_bar_add(box, &bar);
    w->question = atom_box_add(box, ATOM_HORIZONTAL);
    w->question_text = atom_label_add(w->question, "");
    bool ok = w->header != NULL && w->tabs != NULL && w->grid != NULL && w->bar != NULL &&
              w->question_text != NULL && atom_on(win, ATOM_CLOSE, on_close, w) == 0;
    for (size_t i = 0; i < COUNT(w->answers); i++) {
        w->answers[i] = atom_button_add(w->question, "");
        ok = ok && w->answers[i] != NULL &&
             atom_on(w->answers[i], ATOM_CLICKED, on_answer, w) == 0;
    }
    w->status = atom_status_add(box);
    if (!ok || w->status == NULL) return false;
    atom_box_padding_set(w->tabs, 4);
    atom_box_padding_set(w->question, 6);
    atom_expand(w->question_text, 1, 0);
    atom_align(w->question_text, ATOM_FILL, ATOM_CENTER);
    atom_visible_set(w->tabs, false);
    atom_visible_set(w->question, false);
    atom_win_prepare_layout_set(win, on_layout, w);
    atom_focus(w->grid);
    w->keys_fd = actions_keys_watch(ed);
    if (w->keys_fd >= 0)
        atom_loop_watch(atom_main_loop(), w->keys_fd, ATOM_FD_READ, on_keys_file, w);
    after(w);
    return true;
}

void window_close(struct window *w)
{
    struct atom_loop *loop = atom_main_loop();
    w->over = true;
    watch_job(w);
    if (w->keys_fd >= 0) {
        atom_loop_unwatch(loop, w->keys_fd);
        close(w->keys_fd);
    }
    tam_loop_defer_cancel(loop, after_layout, w);
    atom_del(w->win);
    clipboard_use(NULL, NULL);
    w->ed->window = NULL;
    actions_ui_free(w->ed);
}

int window_run(editor_t *ed, char *why, size_t why_cap)
{
    static struct window w;
    atom_widget *win = atom_init() == 0
                       ? atom_win_add("tam-edit", APP_ID, WIDTH, HEIGHT) : NULL;
    if (win == NULL) {
        snprintf(why, why_cap, "%s", atom_error());
        atom_shutdown();
        return WINDOW_NONE;
    }
    static const int signals[] = {SIGINT, SIGHUP, SIGTERM};
    sigset_t set, old;
    sigemptyset(&set);
    for (size_t i = 0; i < COUNT(signals); i++) sigaddset(&set, signals[i]);
    sigprocmask(SIG_BLOCK, &set, &old);
    for (size_t i = 0; i < COUNT(signals); i++)
        tam_loop_add_signal(atom_main_loop(), signals[i], on_signal, &w);
    /* What it starts opens in windows too. */
    (void)tam_ui_pass_on(TAM_UI_GUI);
    int status = 1;
    if (!window_open(&w, win, ed)) {
        fprintf(stderr, "tam-edit: %s\n", ed->message[0] != '\0' ? ed->message
                                                               : "out of memory");
    } else {
        status = atom_run();
        if (status != 0 && !w.over)
            fprintf(stderr, "tam-edit: %s\n", atom_error());
    }
    window_close(&w);
    for (size_t i = 0; i < COUNT(signals); i++)
        tam_loop_remove_signal(atom_main_loop(), signals[i]);
    atom_shutdown();
    sigprocmask(SIG_SETMASK, &old, NULL);
    return status;
}
