/* YMVita -- Library tab: Мне нравится, Плейлисты, Альбомы, Скачанное (with album filter). */
#ifndef YM_LIBRARY_H
#define YM_LIBRARY_H

#include "search.h"

#define YM_LIB_MAX_ITEMS 40

typedef struct YmPlaylist {
    char id[40];
    char uid[24];
    char kind[16];
    char title[96];
    int  track_count;
    int  liked;
} YmPlaylist;

typedef struct YmAlbum {
    char id[24];
    char title[96];
    char artist[96];
    int  track_count;
} YmAlbum;

#define YM_LC_LIKES     0
#define YM_LC_PLAYLISTS 1
#define YM_LC_ALBUMS    2
#define YM_LC_DOWNLOADS 3

#define YM_LI_NONE      0
#define YM_LI_PLAY      1   /* play lib->play_list[lib->play_idx] (streaming) */
#define YM_LI_PLAY_FILE 2   /* play lib->play_list[lib->play_idx] (local MP3) */
#define YM_LI_DOWNLOAD  3   /* download lib->play_list[lib->play_idx]         */
#define YM_LI_DEL_ALBUM 4   /* downloaded album was deleted                   */
#define YM_LI_DL_LIST   5   /* download all tracks in detail_tr               */

typedef struct YmLibrary {
    int  chip;                  /* 0..3 */
    char base[192];

    /* Sub-view when user opens a playlist or album */
    int  in_detail;             /* 0=top level, 1=detail tracks */
    char detail_title[96];
    char detail_artist[96];
    char detail_cover_id[40];
    volatile int detail_state;
    YmTrack detail_tr[YM_MAX_RESULTS];
    volatile int detail_count;
    int  detail_sel, detail_scroll;

    /* Tab 0: Likes */
    volatile int likes_state;
    YmTrack likes[YM_MAX_RESULTS];
    volatile int likes_count;
    int  likes_sel, likes_scroll;

    /* Tab 1: Playlists (own + liked) */
    volatile int pl_state;
    YmPlaylist pls[YM_LIB_MAX_ITEMS];
    volatile int pl_count;
    int  pl_sel, pl_scroll;

    /* Tab 2: Liked Albums */
    volatile int al_state;
    YmAlbum als[YM_LIB_MAX_ITEMS];
    volatile int al_count;
    int  al_sel, al_scroll;

    /* Tab 3: Downloaded tracks + Albums sub-tab + album detail view */
    YmTrack dl_all[YM_MAX_RESULTS];
    int  dl_all_count;
    int  dl_sub;                /* 0 = Все треки, 1 = Альбомы */
    int  in_dl_album;           /* 1 = viewing one downloaded album */
    char dl_albums[20][64];
    char dl_al_artist[20][96];
    char dl_al_cover[20][24];
    int  dl_al_cnt[20];
    int  dl_album_count;
    int  dl_album_idx;          /* currently opened album index */
    int  dl_al_sel, dl_al_scroll;
    YmTrack dl_view[YM_MAX_RESULTS];
    int  dl_view_count;
    int  dl_sel, dl_scroll;

    /* Output payload for YM_LI_PLAY / YM_LI_PLAY_FILE / YM_LI_DOWNLOAD */
    const YmTrack *out_list;
    int  out_count;
    int  out_idx;
} YmLibrary;

void ym_lib_init(YmLibrary *l);
void ym_lib_ensure_loaded(YmLibrary *l, const char *base_url);
void ym_lib_refresh_downloads(YmLibrary *l);
int  ym_lib_input(YmLibrary *l, unsigned int pressed, const char *base_url, int *handled_o);
int  ym_lib_touch(YmLibrary *l, int x, int y, const char *base_url);
void ym_lib_scroll(YmLibrary *l, int delta);
void ym_lib_draw(const YmLibrary *l);

#endif /* YM_LIBRARY_H */
