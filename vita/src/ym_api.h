/* YMVita -- direct HTTPS client for api.music.yandex.net & oauth.yandex.ru. */
#ifndef YM_API_H
#define YM_API_H

#include <stddef.h>
#include "search.h"
#include "library.h"

void ym_api_init(const char *token);
void ym_api_fini(void);
void ym_api_set_token(const char *token);
int  ym_api_has_token(void);

/* Account & OAuth device-code flow (direct to oauth.yandex.ru) */
int  ym_api_me(char *login_out, size_t login_cap, int *plus_out);
int  ym_api_device_start(char *dev_code, size_t dc_cap,
                         char *user_code, size_t uc_cap,
                         char *ver_url, size_t vu_cap,
                         int *interval, int *expires_in);
/* Returns: 0 = pending, 1 = success (token_out filled), -1 = expired/denied */
int  ym_api_device_poll(const char *dev_code, char *token_out, size_t tok_cap);

/* Direct MP3 stream URL resolution (download-info XML + MD5 sign).
 * quality: 0=low(64), 1=mid(192), 2=high(320). Returns 0 on success. */
int  ym_api_resolve_stream(const char *track_id, int quality,
                           char *url_out, size_t url_cap);

/* Search */
int  ym_api_search_tracks(const char *query, YmTrack *out, int max_n);
int  ym_api_search_items(const char *query, const char *type,
                         YmSearchItem *out, int max_n);
int  ym_api_artist_tracks(const char *artist_id, YmTrack *out, int max_n);

/* My Wave (modern /rotor/session/* flow + feedback) */
int  ym_api_wave_start(int div, int mood, YmTrack *out, int max_n);
int  ym_api_wave_next(const char *last_id, YmTrack *out, int max_n);
void ym_api_wave_feedback(const char *type, const char *track_id, int played_sec);

/* Library & likes */
int  ym_api_likes(YmTrack *out, int max_n);
int  ym_api_playlists(YmPlaylist *out, int max_n);
int  ym_api_playlist_tracks(const char *uid, const char *kind,
                            YmTrack *out, int max_n);
int  ym_api_liked_albums(YmAlbum *out, int max_n);
int  ym_api_album_tracks(const char *album_id, YmTrack *out, int max_n);
int  ym_api_like_track(const char *track_id);

/* Lyrics (LRC with TEXT fallback, HMAC-SHA256 signed).
 * Writes raw LRC or plain text into out_buf, sets *is_lrc = 1/0. Returns 0 on ok. */
int  ym_api_lyrics(const char *track_id, char *out_buf, size_t out_cap, int *is_lrc);

#endif /* YM_API_H */
