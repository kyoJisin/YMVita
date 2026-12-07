/* YMVita -- offline track downloads in ux0:data/YandexMusic/downloads/. */
#ifndef YM_DOWNLOADS_H
#define YM_DOWNLOADS_H

#include <stddef.h>
#include "search.h"

#define YM_DL_DIR   "ux0:data/YandexMusic/downloads"
#define YM_DL_INDEX "ux0:data/YandexMusic/downloads/index.tsv"

void ym_dl_path(const char *id, char *out, size_t cap);
int  ym_dl_exists(const char *id);
int  ym_dl_load(YmTrack *out, int max_n);

/* Starts background download of track t. Returns 0 if started, 1 if already downloaded, <0 if busy. */
int  ym_dl_start(const char *base_url, const YmTrack *t);
/* Starts background download of a list of tracks (album). Returns 0 if started, 1 if all exist, <0 if busy. */
int  ym_dl_start_album(const char *base_url, const YmTrack *tracks, int count);
int  ym_dl_delete_album(const char *album_name);
void ym_dl_progress(int *done, int *total);
int  ym_dl_busy(void);
/* Returns 1 if a download finished since last poll (sets *ok = 1/0), else 0. */
int  ym_dl_poll_done(int *ok);

#endif /* YM_DOWNLOADS_H */
