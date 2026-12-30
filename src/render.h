#ifndef TAM_EDIT_RENDER_H
#define TAM_EDIT_RENDER_H

#include "editor.h"
#include <tam_tui.h>

/* Whoever shows the cells: the terminal (text.c) or the window (window.c). */
typedef struct {
    void (*put)(void *ctx, int row, int col, int cells, const char *text,
                size_t len, tam_tui_style_t style);
    void (*fill)(void *ctx, tam_tui_rect_t area, tam_tui_style_t style);
    void (*split)(void *ctx, const pane_node_t *split, const view_t *focused);
    void *ctx;
} render_to_t;

/* The document with its splits, where editor_layout put them. */
void render_body(editor_t *ed, const render_to_t *to);
/* The cell of the cursor; false when it is not in view. */
bool render_cursor(const editor_t *ed, int *row, int *col);
/* The words about the document: changed, type, encoding and place. */
void render_state(const editor_t *ed, char *out, size_t cap);
tam_tui_style_t render_style(style_t style);

#endif
