/* YMVita -- synchronized LRC lyrics view with manual scroll & tap-to-seek. */
#ifndef YM_LYRICS_H
#define YM_LYRICS_H

#define YM_LYRICS_MAX 360

typedef struct YmLyricLine {
    int  ms;            /* >=0 timecode in ms, -1 if unsynced */
    char text[128];
} YmLyricLine;

#define YM_LS_IDLE    0
#define YM_LS_LOADING 1
#define YM_LS_OK      2
#define YM_LS_EMPTY   3

typedef struct YmLyrics {
    char base[192];
    char track_id[24];
    volatile int state;
    volatile int synced;
    volatile int count;
    YmLyricLine lines[YM_LYRICS_MAX];

    int   cur_idx;          /* active line for current playback position */
    int   sel_idx;          /* manual D-pad selection */
    int   manual_frames;    /* >0 = manual mode (counts down 300 -> 0 = 5s) */
    float scroll_y;         /* current smooth vertical scroll in px */
    float target_y;         /* target vertical scroll in px */
} YmLyrics;

void ym_lyrics_init(YmLyrics *ly);
void ym_lyrics_load(YmLyrics *ly, const char *base_url, const char *track_id);
void ym_lyrics_tick(YmLyrics *ly, int pos_ms);
void ym_lyrics_scroll_px(YmLyrics *ly, float dy);
void ym_lyrics_step(YmLyrics *ly, int delta);
int  ym_lyrics_tap(YmLyrics *ly, int x, int y, int *out_seek_ms);
int  ym_lyrics_seek_selected(YmLyrics *ly, int *out_seek_ms);
void ym_lyrics_draw(const YmLyrics *ly, const char *track_id,
                    const char *title, const char *artist);
void ym_lyrics_draw_anim(const YmLyrics *ly, const char *track_id,
                         const char *title, const char *artist,
                         float t, float x0, float y0, float s0);

#endif /* YM_LYRICS_H */
