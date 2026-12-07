/* YMFont -- glyph drawing front-end shared by the console (vita2d texture
 * path) and the host preview (CPU rasterizer).
 *
 * The 1-bit glyphs come from font_data.h (tools/genfont.py, ASCII + Cyrillic).
 * On the Vita the glyph scan is re-implemented on top of the SAME tables, but
 * fills a single RGBA8888 vita2d texture (one strip per string draw) that the
 * GPU blits once per frame. On the host the identical scan writes into the
 * plain framebuffer, which is what tools/preview.c and preview.py check.
 *
 * Keeping both behind one API means ui.c stays render-agnostic:
 *   - console build (YM_HAVE_VITA2D): vfont_draw_text -> texture strip blit;
 *   - host/preview build (no YM_HAVE_VITA2D): vfont_draw_text -> CPU pixels.
 *
 * Colors are framebuffer-order RGBA words (0xAABBGGRR), matching render.h.
 */
#ifndef YM_VFONT_H
#define YM_VFONT_H

#include <stdint.h>
#include "render.h"     /* RFont, COL_*, layout */

/* Initialize/shutdown the backend (vita2d atlas texture or nothing).
 * Idempotent; vfont_* draw calls are no-ops before a successful init. */
int  vfont_init(void);
void vfont_fini(void);

void vfont_draw_text(int x, int y, const char *s, uint32_t color, RFont font);
void vfont_draw_text_center(int cx, int y, const char *s, uint32_t color, RFont font);
void vfont_draw_text_right(int right_x, int y, const char *s, uint32_t color, RFont font);

/* Ellipsize against the CURRENT backend's metrics, then draw. */
void vfont_draw_text_ellipsize(int x, int y, const char *s, int max_w,
                               uint32_t color, RFont font);

/* Metrics: identical numbers on both backends (same baked tables), so
 * layout code never branches on the render mode. */
int  vfont_text_width(const char *s, RFont font);
int  vfont_text_height(RFont font);

#endif /* YM_VFONT_H */
