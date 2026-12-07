/* YMVita -- async track cover loader (raw rounded RGBA from backend /cover). */
#ifndef YM_COVER_H
#define YM_COVER_H

void ym_cover_init(const char *base_url);
void ym_cover_set_base(const char *base_url);
void ym_cover_register(const char *id, const char *cover_uri);
void ym_cover_fini(void);

/* Call once per frame on the main thread (uploads completed RGBA to GXM). */
void ym_cover_tick(void);

/* Draws cover for track_id at (x, y) (size 44, 56 or 220). Falls back to gradient
 * while loading or if unavailable. */
void ym_cover_draw(const char *track_id, int x, int y, int size);

/* Returns 1 if id has a registered URI and did not fail to load. */
int  ym_cover_has(const char *id);

/* Draws cover smoothly scaled to disp_size x disp_size with alpha (0..1),
 * requesting req_size (<= 300) in cache and falling back to any cached size. */
void ym_cover_draw_scaled(const char *id, float x, float y, float disp_size, int req_size, float alpha);

/* Returns 1 and writes vibrant accent RGB if cover for id has been decoded. */
int  ym_cover_get_accent(const char *id, unsigned char *r, unsigned char *g, unsigned char *b);

#endif /* YM_COVER_H */
