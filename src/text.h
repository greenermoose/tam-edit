#ifndef TAM_EDIT_TEXT_H
#define TAM_EDIT_TEXT_H

#include "editor.h"

#include <tam.h>

/* Edit in the terminal until the editor stops. Returns the exit status. */
int text_run(editor_t *ed);
/* Bytes from the terminal; true when something changed. paste holds a paste
 * that has not ended. ed->ui must be open. */
bool text_input(editor_t *ed, tam_str_t *paste, const unsigned char *bytes, size_t len);
/* Nothing followed what looked like the start of a sequence, such as Escape. */
bool text_timeout(editor_t *ed, tam_str_t *paste);
/* One frame. Returns -1 when the terminal cannot be written. */
int render_draw(editor_t *ed, tam_tui_t *ui);

#endif
