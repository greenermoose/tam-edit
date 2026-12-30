#ifndef TAM_EDIT_PROMPT_H
#define TAM_EDIT_PROMPT_H

#include "editor.h"
#include "search.h"
#include <tam_key.h>

const char *prompt_palette_match(const prompt_t *p);
void prompt_open_palette(editor_t *ed);
void prompt_open_confirm_close(editor_t *ed);
void prompt_paste_text(editor_t *ed, const char *text, size_t len);
void prompt_open_command(editor_t *ed);
void prompt_open_command_prefill(editor_t *ed, const char *prefill);
void prompt_open_find(editor_t *ed);
void prompt_open_find_literal(editor_t *ed);
void prompt_open_goto(editor_t *ed);
void prompt_open_save_as(editor_t *ed);
void prompt_open_quit_confirm(editor_t *ed);
void prompt_open_discard_quit(editor_t *ed);
void prompt_open_shell(editor_t *ed);
void prompt_open_replace_confirm(editor_t *ed);
void prompt_open_confirm_reload(editor_t *ed, const char *path, bool manual);
void prompt_open_show_key(editor_t *ed);
void prompt_close(editor_t *ed);

bool prompt_handle_key(editor_t *ed, const tam_key_event_t *ev);
/* For the face that shows the prompt. The text changed, Tab completes it, the
 * arrows bring back an earlier line, and Enter gives it. */
void prompt_use_line(editor_t *ed, const char *text);
bool prompt_complete_line(editor_t *ed, const char *text, int direction,
                          char *out, size_t cap);
bool prompt_recall_line(editor_t *ed, const char *text, int direction,
                        char *out, size_t cap);
void prompt_submit(editor_t *ed, const char *text);
/* Whether the text starts with a command that has arguments. */
bool prompt_takes_line(const char *text);
const prompt_history_t *prompt_history(editor_t *ed);
void prompt_execute_command(editor_t *ed, const char *cmd);

#endif
