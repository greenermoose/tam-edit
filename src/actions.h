#ifndef TAM_EDIT_ACTIONS_H
#define TAM_EDIT_ACTIONS_H

#include "editor.h"
#include <tam_key.h>

typedef void (*action_fn)(editor_t *ed);

/* The views in the action table: the editor, and what only a window has. */
#define EDIT_CONTEXT "editor"
#define EDIT_WINDOW_CONTEXT "window"
/* The keys in effect. They can be replaced by any action. */
tam_tui_actions_t *actions_table(const editor_t *ed);

const char *actions_name_at(size_t index);
bool actions_ui_init(editor_t *ed);
void actions_ui_free(editor_t *ed);
bool actions_reload(editor_t *ed);
bool actions_reload_files(editor_t *ed);
int actions_keys_watch(editor_t *ed);
bool actions_keys_signaled(editor_t *ed, int fd);
void actions_select_tab(editor_t *ed, size_t index);
bool actions_handle_event(editor_t *ed, const tam_tui_event_t *event);
bool actions_execute(editor_t *ed, const char *name);
bool actions_handle_key(editor_t *ed, const tam_key_event_t *ev, int text_rows);
const char *actions_lookup_key_description(const editor_t *ed, const tam_key_event_t *ev);
void actions_open_keybindings_help(editor_t *ed);
/* --binds: one "context TAB key TAB action TAB title" line per key that
 * does something, user bindings first. */
int actions_print_binds(const custom_keybind_t *custom, FILE *out);

#endif
