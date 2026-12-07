/* YMVita -- audio engine: HTTP stream -> mpg123 -> SceAudioOut.
 *
 * Threading (one worker thread, "ym_audio"):
 *
 *   libcurl /track/{id}/stream  --chunk-->  encoded ring (64 KiB)
 *                                              |
 *                                    mpg123 feed-decode
 *                                              |
 *                                    s16 PCM @48 kHz stereo
 *                                              |
 *                            volume -> sceAudioOutOutput()  (blocking)
 *
 * Why a single worker: sceAudioOutOutput blocks until the OS has room for
 * the next block, which paces the whole chain for free -- and it is the
 * only feed pattern that does not crackle on real hardware. The UI thread
 * only writes volatile state flags; it never touches curl/mpg123/SceAudio.
 *
 * Format handling: mpg123_format(48000, MPG123_STEREO, MPG123_ENC_SIGNED_16)
 * makes libmpg123 resample + channel-map everything itself, so the PCM we
 * hand to SceAudioOut is already in the port's only accepted layout.
 *
 * Pause: the worker stops submitting blocks (it parks in a short sleep);
 * resume is therefore instant and needs no re-buffering.
 * Stop: flag + join, so every libcurl/mpg123 handle is destroyed by the
 * thread that created it.
 */
#ifndef YM_AUDIO_H
#define YM_AUDIO_H

#include <stdint.h>

/* Player state machine (read atomically by the UI, never blocks). */
typedef enum {
    YM_AUDIO_IDLE = 0,     /* nothing loaded                        */
    YM_AUDIO_BUFFERING,    /* connecting / prebuffering             */
    YM_AUDIO_PLAYING,
    YM_AUDIO_PAUSED,
    YM_AUDIO_STOPPING,     /* stop requested, worker finishing      */
    YM_AUDIO_DONE,         /* stream ended                          */
    YM_AUDIO_ERROR         /* see ym_audio_error()                  */
} YmAudioState;

/* One-shot init/shutdown of mpg123 + the audio port machinery. 0 = ok. */
int  ym_audio_init(void);
void ym_audio_fini(void);

/* Streams + plays <base_url>/track/<id>/stream. Replaces the current track
 * (stop + join first). Non-blocking: returns once the worker is running.
 * title/artist/duration_ms are display-only and may be NULL / -1. */
int  ym_audio_play(const char *base_url, const char *track_id,
                   const char *title, const char *artist, int duration_ms);
int  ym_audio_play_file(const char *path, const char *title,
                        const char *artist, int duration_ms);

void ym_audio_pause(void);      /* PLAYING -> PAUSED            */
void ym_audio_resume(void);     /* PAUSED  -> PLAYING           */
void ym_audio_toggle(void);
void ym_audio_stop(void);       /* release -> IDLE              */
int  ym_audio_seek(int target_ms);

/* 0..100, default 100. Applied on the PCM block before it is submitted. */
void ym_audio_set_volume(int vol);
void ym_audio_set_quality(int quality);

typedef struct YmAudioStatus {
    YmAudioState state;
    int          position_ms;   /* playback position               */
    int          duration_ms;   /* stream length, -1 when unknown  */
    int          volume;        /* 0..100                          */
    int          buffered_kb;   /* encoded bytes waiting in ring   */
    char         title[128];
    char         artist[128];
    char         error[160];
} YmAudioStatus;

/* Non-blocking snapshot of everything the mini-player draws. */
void ym_audio_get_status(YmAudioStatus *out);
void ym_audio_get_levels(float *bass_out, float *rms_out);
void ym_audio_get_bands(float out[8]);

const char *ym_audio_error(void);
/* Diagnostic: play a synthetic 440 Hz sine directly to the port, bypassing
 * network, decoder and ring. Enable before starting playback (1=on). */
void ym_audio_test_tone(int on);

/* Optional diagnostic sink: audio.c calls this for decode/output milestones so
 * the on-console log shows whether PCM is actually reaching SceAudio. */
void ym_audio_set_logger(void (*fn)(const char *));

#endif /* YM_AUDIO_H */
