/* YMVita -- search tab (HTML mockup layout + native SceImeDialog trigger). */
#ifndef YM_SEARCH_H
#define YM_SEARCH_H

#define YM_MAX_RESULTS 30

typedef struct YmTrack {
    char id[24];
    char title[96];
    char artist[96];
    char album[64];
    char genre[24];
    unsigned char dc_accent[3];
    unsigned char dc_avg[3];
    unsigned char has_dc;
    int  dur_ms;
    int  avail;
} YmTrack;

#define YM_SS_IDLE    0
#define YM_SS_LOADING 1
#define YM_SS_OK      2
#define YM_SS_EMPTY   3
#define YM_SS_ERROR   4

typedef struct YmSearchItem {
    char id[40];
    char uid[24];
    char kind[16];
    char title[96];
    char artist[96];
    int  track_count;
} YmSearchItem;

typedef struct YmSearch {
    char query[128];
    int  chip;                   /* 0=Треки, 1=Исполнители, 2=Альбомы, 3=Плейлисты */
    volatile int state;          /* YM_SS_* */
    char base[192];
    char err[96];
    YmTrack tr[YM_MAX_RESULTS];
    volatile int count;
    YmSearchItem items[YM_MAX_RESULTS];
    volatile int item_count;
    int  sel;                    /* -1 = search bar focused, 0..n-1 = row */
    int  scroll;

    /* Drill-down into an artist / album / playlist from search */
    int  in_detail;
    int  detail_chip;            /* 1=artist, 2=album, 3=playlist */
    char detail_title[96];
    char detail_artist[96];
    char detail_cover_id[40];
    volatile int detail_state;
    YmTrack detail_tr[YM_MAX_RESULTS];
    volatile int detail_count;
    int  detail_sel, detail_scroll;

    /* Output payload for YM_SI_PLAY */
    const YmTrack *out_list;
    int  out_count;
    int  out_idx;
} YmSearch;

#define YM_SI_NONE     0
#define YM_SI_PLAY     1
#define YM_SI_OPEN_IME 2
#define YM_SI_DL_ALBUM 3

void ym_search_init(YmSearch *s);
void ym_search_run(YmSearch *s, const char *base_url, const char *query);
int  ym_search_input(YmSearch *s, unsigned int pressed, unsigned int *consumed, int *handled_o);
int  ym_search_touch(YmSearch *s, int x, int y);
void ym_search_scroll(YmSearch *s, int delta);
void ym_search_draw(const YmSearch *s);

/* Shared JSON parser for {"tracks":[...]} used by /search, /likes, /rotor/start. */
int  ym_parse_tracks_json(const char *json, YmTrack *out, int max_n);

/* provided by main.c */
void ym_logf(const char *fmt, ...);

#endif
