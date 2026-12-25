#ifndef TAM_EDIT_MOUSE_H
#define TAM_EDIT_MOUSE_H

#include "editor.h"

#include <tam_key.h>

/* Act on one mouse event decoded by tam_key: tab and split clicks, the
 * wheel, Ctrl+click cursors, and drag selection. True when the screen may
 * have changed. */
bool mouse_handle_event(editor_t *ed, const tam_key_event_t *ev);

#endif
