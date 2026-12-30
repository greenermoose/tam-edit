#ifndef TAM_EDIT_CLIPBOARD_H
#define TAM_EDIT_CLIPBOARD_H

#include <stdbool.h>
#include <stddef.h>

void  clipboard_init(void);
void  clipboard_free(void);
bool  clipboard_set(const char *text, size_t len, int tty_fd);
char *clipboard_get(size_t *out_len);
/* Give what is copied to a window instead of the terminal and the clipboard
 * programs. NULL goes back. */
void  clipboard_use(bool (*copy)(void *ctx, const char *text, size_t len), void *ctx);
/* What this editor copied last, or NULL. Stays until the next copy. */
const char *clipboard_own(size_t *len);

#endif
