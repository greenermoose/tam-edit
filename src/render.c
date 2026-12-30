#include "render.h"

#include "buffer.h"
#include "syntax.h"
#include "search.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam_uni.h>

static int tui_color(uint32_t color)
{
    if (COLOR_IS_ANSI(color)) return (int)COLOR_ANSI_NUM(color);
    if (COLOR_IS_RGB(color)) return TAM_TUI_RGB(color);
    return -1;
}

static tam_tui_style_t tui_style(style_t style)
{
    unsigned attr = 0;
    if (style.attr & ATTR_BOLD) attr |= TAM_TUI_BOLD;
    if (style.attr & ATTR_REVERSE) attr |= TAM_TUI_REVERSE;
    if (style.attr & ATTR_UNDERLINE) attr |= TAM_TUI_UNDERLINE;
    if (style.attr & ATTR_ITALIC) attr |= TAM_TUI_ITALIC;
    return (tam_tui_style_t){tui_color(style.fg), tui_color(style.bg), attr};
}

static void paint_cell(tam_tui_t *ui, int row, int col, uint32_t cp,
                       uint32_t fg, uint32_t bg, unsigned attr)
{
    char text[4];
    size_t len = tam_utf8_encode(cp, text);
    tam_tui_put_styled(ui, (tam_tui_rect_t){row, col, 1, 1}, 0, 0, text, len,
                      tui_style((style_t){fg, bg, attr}));
}

static void paint_cluster(tam_tui_t *ui, int row, int col, int cols, int at,
                          int width, uint32_t cp, const char *text, size_t len,
                          style_t style)
{
    if (width <= 0 || at + width <= 0 || at >= cols) return;
    tam_tui_style_t st = tui_style(style);
    if (cp < ' ' || cp == 0x7f || at < 0 || at + width > cols) {
        int left = at < 0 ? 0 : at;
        int right = at + width > cols ? cols : at + width;
        tam_tui_fill_styled(ui, (tam_tui_rect_t){row, col + left, 1, right - left}, st);
    } else {
        tam_tui_put_styled(ui, (tam_tui_rect_t){row, col + at, 1, width},
                          0, 0, text, len, st);
    }
}

static bool loc_in_sel(const selection_t *sel, size_t line, size_t rune_col)
{
    if (!sel->active) return false;
    loc_t start = sel->anchor;
    loc_t end   = sel->cursor;
    if (start.line > end.line || (start.line == end.line && start.col > end.col)) {
        loc_t tmp = start;
        start = end;
        end = tmp;
    }
    if (line < start.line || line > end.line) return false;
    if (line == start.line && rune_col < start.col) return false;
    if (line == end.line && rune_col >= end.col) return false;
    return true;
}

static bool in_view_selection(const view_t *v, size_t line, size_t rune_col)
{
    if (loc_in_sel(&v->sel, line, rune_col)) return true;
    for (size_t i = 0; i < v->extra_count; i++) {
        if (loc_in_sel(&v->extra_cursors[i].sel, line, rune_col)) return true;
    }
    return false;
}

static bool is_extra_cursor_at(const view_t *v, size_t line, size_t rune_col)
{
    for (size_t i = 0; i < v->extra_count; i++) {
        if (v->extra_cursors[i].cx_line == line &&
            v->extra_cursors[i].cx_col == rune_col) {
            return true;
        }
    }
    return false;
}

static bool byte_in_matches(const tam_regex_match_t *ms, size_t count, size_t byte_off)
{
    for (size_t i = 0; i < count; i++) {
        if (byte_off >= ms[i].start && byte_off < ms[i].end) return true;
    }
    return false;
}

static inline void apply_cell_syntax(const colorscheme_t *cs,
                                     const style_t *def_style,
                                     const uint16_t *syn_groups,
                                     size_t syn_runes,
                                     size_t rune_col,
                                     uint32_t *cell_fg,
                                     uint32_t *cell_bg,
                                     uint16_t *attr)
{
    if (!syn_groups || rune_col >= syn_runes) return;
    uint16_t gid = syn_groups[rune_col];
    if (gid == 0 || gid >= SYNTAX_MAX_GROUPS) return;
    style_t st = cs->group_cache[gid];
    *cell_fg = st.fg;
    *attr = st.attr;
    if (st.bg != COLOR_DEFAULT && st.bg != def_style->bg) {
        *cell_bg = st.bg;
    }
}

static void render_paint_view(editor_t *ed, const view_t *v, tam_tui_t *ui,
                              style_t def_style, style_t num_style,
                              style_t cur_num_style, style_t curline_style)
{
    if (v == NULL || v->buf == NULL || v->w <= 0 || v->h <= 0) return;
    buffer_t *b = v->buf;

    int text_rows = v->h;
    int tabsize = ed->config.tabsize > 0 ? ed->config.tabsize : 4;

    /* Ruler gutter calculation */
    int gw = 0;
    if (ed->config.ruler) {
        gw = 4;
        if (b->doc.count >= 1000) gw = 5;
        if (b->doc.count >= 10000) gw = 6;
        if (gw >= v->w / 2) gw = 0;
    }
    int text_cols = v->w - gw;
    if (text_cols < 1) text_cols = 1;

    style_t hl_style = colorscheme_get(&ed->colorscheme, "hlsearch");
    bool do_hl = (v == ed->active_view && ed->config.hlsearch && ed->search.query[0] != '\0');

    /* Advance incremental syntax states up through the visible viewport */
    if (b->syntax_enabled && b->syntax_def != NULL && text_rows > 0) {
        buffer_syntax_update_to(b, v->top_line + (size_t)text_rows);
    }

    /* Paint text rows */
    int screen_r = 0;
    size_t line_idx = v->top_line;

    while (screen_r < text_rows) {
        int r = v->y + screen_r;
        if (line_idx < b->doc.count) {
            const char *line = b->doc.lines[line_idx];
            size_t len = b->doc.lens[line_idx];
            bool is_cur_line = (v == ed->active_view && line_idx == v->cx_line);
            size_t syn_runes = 0;
            const uint16_t *syn_groups = buffer_syntax_get_line_groups(b, line_idx, &syn_runes);
            tam_regex_match_t hl_matches[64];
            size_t hl_count = do_hl ? search_line_matches(ed, line_idx, hl_matches, 64) : 0;

            /* Paint gutter line number */
            if (gw > 0) {
                char num_buf[32];
                snprintf(num_buf, sizeof(num_buf), "%*zu ", gw - 1, line_idx + 1);
                style_t n_st = is_cur_line ? cur_num_style : num_style;
                for (int gc = 0; gc < gw && v->x + gc < v->x + v->w; gc++) {
                    uint32_t cp = (gc < (int)strlen(num_buf)) ? (unsigned char)num_buf[gc] : ' ';
                    paint_cell(ui, r, v->x + gc, cp, n_st.fg, n_st.bg, n_st.attr);
                }
            }

            int content_x = v->x + gw;
            uint32_t row_bg = (ed->config.cursorline && is_cur_line) ? curline_style.bg : def_style.bg;

            if (!v->softwrap) {
                /* Non-wrapped line painting */
                int visual = 0;
                size_t i = 0;
                size_t rune_col = 0;

                while (i < len && visual < (int)v->left_col + text_cols) {
                    uint32_t cp = 0;
                    size_t nr = 0;
                    int width = 0;
                    size_t used = edit_cluster_at(line, len, i, visual, tabsize, &cp, &nr, &width);
                    if (used == 0) break;

                    uint16_t attr = def_style.attr;
                    uint32_t cell_fg = def_style.fg;
                    uint32_t cell_bg = row_bg;

                    apply_cell_syntax(&ed->colorscheme, &def_style,
                                      syn_groups, syn_runes, rune_col,
                                      &cell_fg, &cell_bg, &attr);

                    if (hl_count > 0 && byte_in_matches(hl_matches, hl_count, i)) {
                        if (hl_style.fg != COLOR_DEFAULT) cell_fg = hl_style.fg;
                        if (hl_style.bg != COLOR_DEFAULT) cell_bg = hl_style.bg;
                        if (hl_style.fg == COLOR_DEFAULT && hl_style.bg == COLOR_DEFAULT) {
                            attr |= ATTR_REVERSE;
                        }
                    }

                    if (in_view_selection(v, line_idx, rune_col) ||
                        is_extra_cursor_at(v, line_idx, rune_col)) {
                        attr |= ATTR_REVERSE;
                    }

                    paint_cluster(ui, r, content_x, text_cols,
                                  visual - (int)v->left_col, width,
                                  cp, line + i, used, (style_t){cell_fg, cell_bg, attr});

                    visual += width;
                    i += used;
                    rune_col += nr;
                }

                /* Clear remaining line columns (draw secondary cursor if at EOL) */
                bool eol_cur = (i == len && is_extra_cursor_at(v, line_idx, rune_col));
                int sc = visual - (int)v->left_col;
                if (sc < 0) sc = 0;
                for (; sc < text_cols; sc++) {
                    uint16_t eol_attr = def_style.attr;
                    if (eol_cur && visual >= (int)v->left_col && sc == visual - (int)v->left_col) {
                        eol_attr |= ATTR_REVERSE;
                    }
                    paint_cell(ui, r, content_x + sc, ' ', def_style.fg, row_bg, eol_attr);
                }
                screen_r++;
            } else {
                /* Softwrap line painting */
                size_t sublines = edit_softwrap_line_sublines(line, len, text_cols, tabsize, v->wordwrap);
                for (size_t sub = 0; sub < sublines && screen_r < text_rows; sub++) {
                    int r_sub = v->y + screen_r;
                    if (sub > 0 && gw > 0) {
                        /* Continuation line gutter */
                        for (int gc = 0; gc < gw; gc++) {
                            paint_cell(ui, r_sub, v->x + gc, ' ', num_style.fg, num_style.bg, num_style.attr);
                        }
                    }

                    /* Paint characters belonging to this subline */
                    size_t rune_start = edit_softwrap_vloc_to_rune(line, len, (int)sub, 0, text_cols, tabsize, v->wordwrap);
                    size_t rune_end   = edit_softwrap_vloc_to_rune(line, len, (int)sub + 1, 0, text_cols, tabsize, v->wordwrap);

                    size_t b_start = edit_rune_to_byte(line, len, rune_start);
                    size_t b_end   = edit_rune_to_byte(line, len, rune_end);
                    size_t i = b_start;
                    size_t rune_col = rune_start;
                    int visual = 0;

                    while (i < b_end && visual < text_cols) {
                        uint32_t cp = 0;
                        size_t nr = 0;
                        int width = 0;
                        size_t used = edit_cluster_at(line, len, i, visual, tabsize, &cp, &nr, &width);
                        if (used == 0) break;

                        uint16_t attr = def_style.attr;
                        uint32_t cell_fg = def_style.fg;
                        uint32_t cell_bg = row_bg;

                        apply_cell_syntax(&ed->colorscheme, &def_style,
                                          syn_groups, syn_runes, rune_col,
                                          &cell_fg, &cell_bg, &attr);

                        if (hl_count > 0 && byte_in_matches(hl_matches, hl_count, i)) {
                            if (hl_style.fg != COLOR_DEFAULT) cell_fg = hl_style.fg;
                            if (hl_style.bg != COLOR_DEFAULT) cell_bg = hl_style.bg;
                            if (hl_style.fg == COLOR_DEFAULT && hl_style.bg == COLOR_DEFAULT) {
                                attr |= ATTR_REVERSE;
                            }
                        }

                        if (in_view_selection(v, line_idx, rune_col) ||
                            is_extra_cursor_at(v, line_idx, rune_col)) {
                            attr |= ATTR_REVERSE;
                        }

                        paint_cluster(ui, r_sub, content_x, text_cols, visual,
                                      width, cp, line + i, used,
                                      (style_t){cell_fg, cell_bg, attr});

                        visual += width;
                        i += used;
                        rune_col += nr;
                    }

                    bool eol_cur = (sub + 1 == sublines && is_extra_cursor_at(v, line_idx, rune_col));
                    int eol_sc = visual;
                    for (; visual < text_cols; visual++) {
                        uint16_t eol_attr = def_style.attr;
                        if (eol_cur && visual == eol_sc) eol_attr |= ATTR_REVERSE;
                        paint_cell(ui, r_sub, content_x + visual, ' ', def_style.fg, row_bg, eol_attr);
                    }
                    screen_r++;
                }
            }
            line_idx++;
        } else {
            /* Empty lines beyond EOF */
            if (gw > 0) {
                for (int gc = 0; gc < gw; gc++) {
                    paint_cell(ui, r, v->x + gc, ' ', num_style.fg, num_style.bg, num_style.attr);
                }
            }
            paint_cell(ui, r, v->x + gw, '~', def_style.fg, def_style.bg, def_style.attr);
            for (int sc = 1; sc < text_cols; sc++) {
                paint_cell(ui, r, v->x + gw + sc, ' ', def_style.fg, def_style.bg, def_style.attr);
            }
            screen_r++;
            line_idx++;
        }
    }

}

static void paint_panes(editor_t *ed, const pane_node_t *pane, tam_tui_t *ui,
                        style_t text, style_t number, style_t current,
                        style_t cursorline)
{
    if (pane == NULL || pane->w <= 0 || pane->h <= 0) return;
    if (pane->type == PANE_LEAF) {
        render_paint_view(ed, pane->view, ui, text, number, current, cursorline);
        return;
    }
    pane_split_areas(pane, ed->active_view, ui, NULL);
    paint_panes(ed, pane->child1, ui, text, number, current, cursorline);
    paint_panes(ed, pane->child2, ui, text, number, current, cursorline);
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
    view_t *av = ed->active_view;
    if (av == NULL || av->h <= 0 || av->w <= 0 ||
        ed->prompt.active || tam_tui_modal(ui) != TAM_TUI_MODAL_NONE) return;
    int crow, ccol;
    int tabsize = ed->config.tabsize > 0 ? ed->config.tabsize : 4;
    int gw = 0;
    if (ed->config.ruler && av->buf != NULL) {
        gw = 4;
        if (av->buf->doc.count >= 1000) gw = 5;
        if (av->buf->doc.count >= 10000) gw = 6;
        if (gw >= av->w / 2) gw = 0;
    }

    if (!av->softwrap) {
        crow = av->y + (int)(av->cx_line - av->top_line);
        int cursor_cells = 0;
        if (av->buf != NULL && av->cx_line < av->buf->doc.count) {
            cursor_cells = edit_visual_col(av->buf->doc.lines[av->cx_line],
                                           av->buf->doc.lens[av->cx_line],
                                           av->cx_col, tabsize);
        }
        ccol = av->x + gw + cursor_cells - (int)av->left_col;
    } else {
        int subline = 0, vx = 0;
        int tabsize = ed->config.tabsize > 0 ? ed->config.tabsize : 4;
        int text_cols = av->w > gw ? av->w - gw : 80;
        if (av->buf != NULL && av->cx_line < av->buf->doc.count) {
            edit_softwrap_loc_to_vloc(av->buf->doc.lines[av->cx_line],
                                      av->buf->doc.lens[av->cx_line],
                                      av->cx_col, text_cols, tabsize,
                                      av->wordwrap, &subline, &vx);
        }
        int vrow = 0;
        if (av->buf != NULL && av->cx_line > av->top_line) {
            for (size_t li = av->top_line; li < av->cx_line && li < av->buf->doc.count; li++) {
                vrow += (int)edit_softwrap_line_sublines(av->buf->doc.lines[li],
                                                         av->buf->doc.lens[li],
                                                         text_cols, tabsize,
                                                         av->wordwrap);
            }
        }
        crow = av->y + vrow + subline;
        ccol = av->x + gw + vx;
    }
    tam_tui_rect_t area = {av->y, av->x, av->h, av->w};
    tam_tui_cursor(ui, area, crow - av->y, ccol - av->x);
}

static void paint_footer(editor_t *ed, tam_tui_t *ui)
{
    char state[352] = "";
    int role = TAM_TUI_ROLE_STATUS;
    const view_t *v = ed->active_view;
    if (ed->message[0] != '\0') {
        snprintf(state, sizeof(state), "%.351s", ed->message);
        role = TAM_TUI_ROLE_WARNING;
    } else if (v != NULL && v->buf != NULL) {
        const buffer_t *b = v->buf;
        char extra[40] = "";
        if (v->extra_count > 0)
            snprintf(extra, sizeof(extra), " (%zu cursors)", 1 + v->extra_count);
        const char *filetype = strcmp(b->filetype, "unknown") == 0 ? "" : b->filetype;
        snprintf(state, sizeof(state), "%s%s%s%s%s %s %zu:%zu%s",
                 b->dirty ? "[+] " : "", b->readonly ? "[RO] " : "",
                 ed->config.overwrite ? "[OVR] " : "",
                 filetype,
                 b->crlf ? " CRLF" : "",
                 b->encoding[0] ? b->encoding : "utf-8",
                 v->cx_line + 1, v->cx_col + 1, extra);
    }
    tam_tui_status(ui, &(tam_tui_status_t){
        .left = state, .left_role = role, .hints = tam_tui_hints(ui),
        .name = "tam-edit", .version = TAM_EDIT_VERSION,
    });
}

int render_draw(editor_t *ed, tam_tui_t *ui)
{
    if (!ed->colorscheme.cache_valid) {
        syntax_build_style_cache(&ed->colorscheme, ed->colorscheme.group_cache);
        ed->colorscheme.cache_valid = true;
    }
    style_t status = colorscheme_get(&ed->colorscheme, "statusline");
    tam_tui_style_t st = tui_style(status);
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
        if (ed->tabs.active < ed->tabs.count) {
            paint_panes(ed, ed->tabs.tabs[ed->tabs.active]->root, ui,
                        colorscheme_get(&ed->colorscheme, "default"),
                        colorscheme_get(&ed->colorscheme, "line-number"),
                        colorscheme_get(&ed->colorscheme, "current-line-number"),
                        colorscheme_get(&ed->colorscheme, "cursor-line"));
        }
        paint_footer(ed, ui);
        paint_cursor(ed, ui);
    }
    return tam_tui_frame_end(ui);
}
