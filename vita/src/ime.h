/* YMVita -- native PS Vita system keyboard wrapper (SceImeDialog). */
#ifndef YM_IME_H
#define YM_IME_H

#include <stddef.h>

void ym_ime_init(void);
void ym_ime_shutdown(void);

/* Opens the system IME dialog. Returns 0 on success, <0 on error. */
int  ym_ime_open(const char *title_utf8, const char *initial_utf8,
                 int max_chars, int is_search);

/* Non-zero while the system keyboard is open. */
int  ym_ime_active(void);

/* Call once per frame. Returns:
 *   0  idle or still running
 *   1  finished with Enter (result written to out_utf8)
 *  -1  cancelled / closed */
int  ym_ime_poll(char *out_utf8, size_t out_cap);

#endif /* YM_IME_H */
