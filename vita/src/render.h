/* YMVita -- GXM/vita2d hardware renderer matching the 960x544 monochrome UI spec. */
#ifndef YM_RENDER_H
#define YM_RENDER_H

#include <stdint.h>

#define RGBA_C(r, g, b, a) ((((uint32_t)(a) & 0xFFu) << 24) | (((uint32_t)(b) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(r) & 0xFFu))
#define RGB(r, g, b) RGBA_C(r, g, b, 0xFF)

/* ---- Vita Yandex Music palette (#0e0e0e .. #f2f2f2) ---- */
#define COL_BG           RGB(0x0E, 0x0E, 0x0E)
#define COL_PANEL        RGB(0x1A, 0x1A, 0x1A)
#define COL_PANEL2       RGB(0x22, 0x22, 0x22)
#define COL_FOCUS_BG     RGB(0x22, 0x22, 0x22)
#define COL_BORDER       RGB(0x2A, 0x2A, 0x2A)
#define COL_DIVIDER      RGB(0x22, 0x22, 0x22)
#define COL_CHIP_BORDER  RGB(0x3A, 0x3A, 0x3A)
#define COL_RING_MID     RGB(0x3A, 0x3A, 0x3A)
#define COL_RING_INNER   RGB(0x5A, 0x5A, 0x5A)
#define COL_TEXT_DIM     RGB(0xA8, 0xA8, 0xA8)
#define COL_TEXT         RGB(0xF2, 0xF2, 0xF2)
#define COL_INVERSE_BG   RGB(0xF2, 0xF2, 0xF2)
#define COL_INVERSE_TEXT RGB(0x0E, 0x0E, 0x0E)

#define SCREEN_W      960
#define SCREEN_H      544
#define HEADER_H      64
#define CONTENT_Y     64
#define MINIPLAYER_H  88
#define MINIPLAYER_Y  (SCREEN_H - MINIPLAYER_H)   /* 456 */
#define CONTENT_H     (MINIPLAYER_Y - CONTENT_Y)  /* 392 */
#define SAFE_MARGIN   24
#define PAGE_PAD_X    64

/* Pre-baked diagonal gradient cover slots */
enum {
    R_COV_MINI = 0,   /* 56x56 rx=8  #6a6a6a -> #2a2a2a */
    R_COV_ROW  = 1,   /* 44x44 rx=6  #6a6a6a -> #2a2a2a */
    R_COV_LIB0 = 2,   /* 190x140 rx=10 #f2f2f2 -> #4a4a4a */
    R_COV_LIB1 = 3,   /* 190x140 rx=10 #8a8a8a -> #3a3a3a */
    R_COV_LIB2 = 4,   /* 190x140 rx=10 #6a6a6a -> #2a2a2a */
    R_COV_LIB3 = 5,   /* 190x140 rx=10 #4a4a4a -> #1c1c1c */
    R_COV_COUNT
};

typedef enum RFont {
    R_FONT_SMALL = 15,
    R_FONT_BODY  = 18,
    R_FONT_HEAD  = 32
} RFont;

int  r_startup(void);
void r_shutdown(void);

void r_frame_begin(void);
void r_frame_end_and_present(void);

void r_clip_begin(int x, int y, int w, int h);
void r_clip_end(void);

void r_clear(uint32_t color);
void r_fill(int x, int y, int w, int h, uint32_t color);
void r_hline(int x, int y, int w, uint32_t color);
void r_vline(int x, int y, int h, uint32_t color);
void r_frame(int x, int y, int w, int h, uint32_t color);

void r_pill(int x, int y, int w, int h, int radius, uint32_t color);
void r_pill_outline(int x, int y, int w, int h, int radius, uint32_t bg, uint32_t border);
void r_disc(float cx, float cy, float r, uint32_t color);
void r_ring(float cx, float cy, float r, float thickness, uint32_t color);
void r_cover(int slot, int x, int y);

/* Anti-aliased TTF typography (size in px, bold = 0 regular / 1 semibold). */
int  r_text_w(int size, int bold, const char *s);
void r_text_px(int x, int y, int size, int bold, uint32_t color, const char *s);
void r_text_px_center(int cx, int y, int size, int bold, uint32_t color, const char *s);
void r_text_px_center_scale(int cx, int y, int size, int bold, float scale, uint32_t color, const char *s);
void r_text_px_right(int rx, int y, int size, int bold, uint32_t color, const char *s);
void r_text_fit(const char *s, int max_w, int size, int bold, char *out, int out_size);

/* Legacy helpers */
int  r_text_width(const char *s, RFont font);
int  r_text_height(RFont font);
void r_text(int x, int y, const char *s, uint32_t color, RFont font);
void r_text_center(int cx, int y, const char *s, uint32_t color, RFont font);
void r_text_right(int right_x, int y, const char *s, uint32_t color, RFont font);
void r_text_ellipsize(const char *s, int max_w, RFont font, char *out, int out_size);

/* Vector icons matching the HTML SVG set */
void r_icon_tab(int tab_idx, float x, float y, float size, uint32_t col);
void r_icon_search(float x, float y, float size, uint32_t col);
void r_icon_play(float cx, float cy, float size, uint32_t col);
void r_icon_pause(float cx, float cy, float size, uint32_t col);
void r_icon_prev(float cx, float cy, float size, uint32_t col);
void r_icon_next(float cx, float cy, float size, uint32_t col);
void r_icon_heart(float cx, float cy, float size, int filled, uint32_t col);
void r_icon_more(float cx, float cy, uint32_t col);
void r_icon_lyrics(float cx, float cy, uint32_t col);
void r_icon_chevron(float cx, float cy, float size, uint32_t col);
void r_toggle_switch(int x, int y, int on);
void r_wave_art(float cx, float cy, float phase);
void r_wave_glow(float cx, float cy, float phase, float bass, const float bands[8],
                 uint32_t c1, uint32_t c2, uint32_t c3, float alpha);

#endif /* YM_RENDER_H */
