/* YMVita audio engine: network -> encoded ring -> mpg123 -> PCM ring -> SceAudio.
 * The dedicated output thread is deliberately isolated from decoding/network I/O:
 * it submits one fixed BGM block every iteration and pads with silence on underrun.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <mpg123.h>
#include "audio.h"
#include "net.h"
#include "ring.h"
#include "ym_api.h"

#define ENC_CAP       (512u * 1024u)
#define PCM_CAP       (1u << 16)       /* stereo frames (~1.5 s @44.1k, like Vibe) */
#define GRAIN         2048             /* BGM output frames */
#define PREBUFFER     8192             /* frames before output starts */
#define OUT_RATE      48000
#define NET_STACK     (512 * 1024)
#define DEC_STACK     (256 * 1024)
#define OUT_STACK     (64 * 1024)
#define THREAD_PRIO   0x10000100
#define OUT_PRIO      (THREAD_PRIO - 16)  /* output outranks decode (Vibe's trick) */
#define DEC_PRIO      (THREAD_PRIO - 8)
#define NET_PRIO      (THREAD_PRIO - 4)
#define PCM_BLOCK_B   (GRAIN * 2u * sizeof(short))

static volatile YmAudioState g_state = YM_AUDIO_IDLE;
static volatile int g_stop, g_pause, g_net_done, g_dec_done, g_volume = 100;
static volatile long long g_played_frames;
static volatile int g_buffered_kb;
static int g_dur_ms = -1, g_inited;
static char g_title[128], g_artist[128], g_error[160], g_url[512];
static void (*g_log_cb)(const char *);
static mpg123_handle *g_mh;
static int g_port = -1;
static SceUID g_net_th = -1, g_dec_th = -1, g_out_th = -1;

static SceUID g_enc_mtx = -1, g_pcm_mtx = -1, g_api_mtx = -1;
static void api_lock(void)   { if (g_api_mtx >= 0) sceKernelLockMutex(g_api_mtx, 1, NULL); }
static void api_unlock(void) { if (g_api_mtx >= 0) sceKernelUnlockMutex(g_api_mtx, 1); }
static unsigned char *g_enc_buf;
static YmRing g_enc_ring;
static short *g_pcm_mem;
static size_t g_pcm_cap, g_pcm_rd, g_pcm_wr;
static volatile int g_native_rate = 0;   /* stream's real rate, set on NEW_FORMAT */
static int g_port_rate = 0;              /* rate currently configured on the port */
static volatile int g_test_tone = 0;     /* 1 = synthetic sine, bypass net+decoder */
static volatile double g_tone_phase = 0;
static volatile int g_underruns = 0;     /* times output found <GRAIN frames */
static volatile int g_min_avail = 999999;/* min ring level seen once primed */
static volatile int g_late_blocks = 0;   /* output iterations that took >1.5x block time */
static volatile unsigned g_max_out_us = 0;
static volatile float g_lvl_bass = 0.0f, g_lvl_rms = 0.0f;
static volatile float g_bands[8];

void ym_audio_set_logger(void (*fn)(const char *)) { g_log_cb = fn; }
static void alog(const char *s) { if (g_log_cb && s) g_log_cb(s); }
static void fail(const char *s) {
    strncpy(g_error, s ? s : "audio error", sizeof(g_error)-1);
    g_error[sizeof(g_error)-1] = 0;
    g_state = YM_AUDIO_ERROR;
}
static void elock(void) { if (g_enc_mtx >= 0) sceKernelLockMutex(g_enc_mtx,1,NULL); }
static void eunlock(void) { if (g_enc_mtx >= 0) sceKernelUnlockMutex(g_enc_mtx,1); }
static void plock(void) { if (g_pcm_mtx >= 0) sceKernelLockMutex(g_pcm_mtx,1,NULL); }
static void punlock(void) { if (g_pcm_mtx >= 0) sceKernelUnlockMutex(g_pcm_mtx,1); }
static size_t pcm_used(void) { return g_pcm_wr-g_pcm_rd; }
static size_t pcm_free(void) { return PCM_CAP-pcm_used(); }

/* PCM frame-ring operations. Caller holds g_pcm_mtx. */
static size_t pcm_write(const short *src, size_t n) {
    size_t free_n=pcm_free(); if (n>free_n) n=free_n; if (!n) return 0;
    size_t off=g_pcm_wr%PCM_CAP, first=PCM_CAP-off; if(first>n) first=n;
    memcpy(g_pcm_mem+off*2,src,first*4);
    if(n>first) memcpy(g_pcm_mem,src+first*2,(n-first)*4);
    g_pcm_wr+=n; return n;
}
static size_t pcm_read(short *dst,size_t n) {
    size_t used=pcm_used(); if(n>used)n=used; if(!n)return 0;
    size_t off=g_pcm_rd%PCM_CAP, first=PCM_CAP-off; if(first>n)first=n;
    memcpy(dst,g_pcm_mem+off*2,first*4);
    if(n>first)memcpy(dst+first*2,g_pcm_mem,(n-first)*4);
    g_pcm_rd+=n; return n;
}

/* curl producer -> encoded ring */
static volatile long long g_net_bytes = 0;
static volatile long long g_total_bytes = 0;
static long long g_seek_offset = 0;
static volatile int g_quality = 2;
static int stream_cb(void *u,const char *data,size_t len) {
    (void)u; size_t off=0;
    while(off<len) {
        if(g_stop)return 1;
        elock(); size_t w=ym_ring_write(&g_enc_ring,data+off,len-off);
        size_t used=ym_ring_used(&g_enc_ring); eunlock();
        off+=w; g_net_bytes+=(long long)w; g_buffered_kb=(int)(used/1024);
        if(!w)sceKernelDelayThread(2000);
    }
    return 0;
}
static int net_main(unsigned int a,void *b) {
    (void)a;(void)b; int status=0;
    if (!strncmp(g_url, "ux0:", 4)) {
        char s0[128]; snprintf(s0, sizeof s0, "file: %s off=%lld", g_url, g_seek_offset); alog(s0);
        SceUID fd = sceIoOpen(g_url, SCE_O_RDONLY, 0);
        if (fd < 0) { fail("файл не найден"); g_net_done = 1; return 0; }
        SceOff sz = sceIoLseek(fd, 0, SCE_SEEK_END);
        if (sz > 0) g_total_bytes = (long long)sz;
        sceIoLseek(fd, g_seek_offset > 0 ? g_seek_offset : 0, SCE_SEEK_SET);
        static char fbuf[8192];
        while (!g_stop) {
            int n = sceIoRead(fd, fbuf, sizeof(fbuf));
            if (n <= 0) break;
            if (stream_cb(NULL, fbuf, (size_t)n) != 0) break;
        }
        sceIoClose(fd);
        g_net_done = 1; return 0;
    }
    static char resolved[2048];
    const char *stream_url = g_url;
    int is_ym = (!strncmp(g_url, "ym:", 3));
    if (is_ym) {
        if (ym_api_resolve_stream(g_url + 3, g_quality, resolved, sizeof(resolved)) != 0) {
            fail("не удалось получить поток");
            g_net_done = 1;
            return 0;
        }
        stream_url = resolved;
    }
    int rc = YM_HTTP_OK, retries = 0;
    while (!g_stop) {
        long long cur_off = g_seek_offset + g_net_bytes;
        long long prev_bytes = g_net_bytes;
        char s0[128]; snprintf(s0, sizeof s0, "net: GET %.72s off=%lld", stream_url, cur_off); alog(s0);
        rc = ym_http_get_stream_range(stream_url, cur_off, stream_cb, NULL, &status, &g_total_bytes);
        char s1[128]; snprintf(s1, sizeof s1, "net: done rc=%d http=%d bytes=%lld/%lld stop=%d",
                               rc, status, g_net_bytes, g_total_bytes, (int)g_stop); alog(s1);
        if (g_stop || rc == YM_HTTP_OK) break;
        if (g_total_bytes > 0 && (g_seek_offset + g_net_bytes) >= g_total_bytes) { rc = YM_HTTP_OK; break; }
        if (g_net_bytes > prev_bytes) retries = 0;
        else retries++;
        if (retries > 6) break;
        if (is_ym && (status == 403 || status == 410 || status == 0 || retries >= 2)) {
            ym_api_resolve_stream(g_url + 3, g_quality, resolved, sizeof(resolved));
        }
        sceKernelDelayThread(250 * 1000);
    }
    if (!g_stop) {
        if (rc == YM_HTTP_ERR_STATUS && status == 409) fail("Токен не задан (409)");
        else if (rc != YM_HTTP_OK) { char s[96]; snprintf(s, sizeof s, "network rc=%d http=%d", rc, status); fail(s); }
    }
    g_net_done = 1; return 0;
}

/* mpg123 consumer -> PCM ring.
 *
 * Modelled on Vibe's decoder: read a FIXED CHUNK of frames per iteration,
 * align to whole frames, and never spin/delay inside the ring write (a
 * "write what fits, wait only if the ring is genuinely full" loop injected
 * jitter into the PCM stream -- the source of the clicks). */
#define DEC_CHUNK_FRAMES 8192
static int decode_main(unsigned int a,void *b) {
    (void)a;(void)b;
    /* Large output buffer: mpg123_read() must be handed a buffer big enough for
     * several MP3 frames at once. A tiny (1024-frame) buffer made it truncate /
     * re-sync on every read, dropping ~one MP3 frame's worth of samples at each
     * 1024-frame boundary -- the periodic clicks. 8192 frames = 7 MP3 frames. */
    static short pcmtmp[DEC_CHUNK_FRAMES * 2];
    long rate=0; int ch=0,enc=0;
    unsigned long long last_stat=0;
    while(!g_stop && !g_dec_done) {
        {   /* stats logged from here: file I/O must never run in the output thread */
            unsigned long long now=sceKernelGetProcessTimeWide();
            if(now-last_stat>2000000ULL){
                last_stat=now; plock(); size_t pu=pcm_used(); punlock();
                elock(); size_t eu=ym_ring_used(&g_enc_ring); eunlock();
                char s[128];snprintf(s,sizeof s,"stat: underruns=%d late=%d maxout=%uus minpcm=%d pcm=%u enc=%uKB",
                    g_underruns,g_late_blocks,g_max_out_us,g_min_avail,(unsigned)pu,(unsigned)(eu/1024));alog(s);
            }
        }
        elock(); size_t avail=ym_ring_used(&g_enc_ring);
        size_t n=avail<4096?avail:4096;
        static unsigned char inbuf[4096];
        size_t got=n?ym_ring_read(&g_enc_ring,inbuf,n):0; eunlock();

        if(!got) {
            if(g_net_done) {
                char s[112];snprintf(s,sizeof s,"dec: end (net_done, ring empty, netbytes=%lld)",g_net_bytes);alog(s);
                g_dec_done=1; break;   /* producer finished, ring drained */
            }
            sceKernelDelayThread(2000);
            continue;
        }

        int rc=mpg123_feed(g_mh,inbuf,got);
        if(rc!=MPG123_OK && rc!=MPG123_NEED_MORE){fail("mpg123 feed");g_dec_done=1;break;}

        /* Drain everything mpg123 can give, in fixed-size frame chunks. */
        for(;;){
            if(g_stop||g_dec_done)break;
            size_t done=0;
            int r=mpg123_read(g_mh,(unsigned char*)pcmtmp,sizeof(pcmtmp),&done);
            if(r==MPG123_NEW_FORMAT){
                mpg123_getformat(g_mh,&rate,&ch,&enc);
                if(rate>0)g_native_rate=(int)rate;
                char s[96];snprintf(s,sizeof s,"dec: format %ld Hz %dch enc=%d",rate,ch,enc);alog(s);
                continue;
            }
            /* In feed mode mpg123_read() returns MPG123_NEED_MORE *together with*
             * a partial buffer (done>0). That data is valid PCM and MUST be kept;
             * discarding it dropped every chunk (silence / periodic clicks). */
            if(r!=MPG123_OK && r!=MPG123_NEED_MORE && r!=MPG123_DONE){fail("mpg123 read");g_dec_done=1;break;}
            if(!done){ if(r==MPG123_DONE)g_dec_done=1; break; }
            if(rate>0&&g_dur_ms<0){off_t l=mpg123_length(g_mh);if(l>0)g_dur_ms=(int)((long long)l*1000/rate);}

            /* pcmtmp holds done/4 stereo frames; hand them over whole frames. */
            size_t frames=done/4, off=0;
            while(off<frames&&!g_stop){
                plock(); size_t w=pcm_write(pcmtmp+off*2, frames-off); punlock();
                off+=w;
                if(!w) sceKernelDelayThread(500);   /* ring full: let output drain */
            }
            if(r==MPG123_NEED_MORE) break;
            if(r==MPG123_DONE){ g_dec_done=1; break; }
        }
    }
    return 0;
}

/* Dedicated output thread: pulls whole GRAIN blocks from the PCM ring and
 * submits them. It NEVER injects silence mid-stream (that caused the bursty
 * "click-click" when the ring dipped below one block): it simply waits for a
 * full block. Only at true end-of-stream does it flush the final partial block.
 * No per-block cross-fade either -- consecutive blocks are contiguous PCM, so a
 * fade would itself pulse at block rate. */
static int output_main(unsigned int a,void *b) {
    (void)a;(void)b; short *block=malloc(PCM_BLOCK_B);
    if(!block){fail("output alloc");return 0;}
    int primed=0,logged=0;
    while(!g_stop) {
        if(g_pause){primed=0;sceKernelDelayThread(5000);continue;}

        /* Test mode: generate a continuous 440 Hz sine in this thread, with the
         * phase carried across blocks. Bypasses net, decoder and PCM ring, so
         * any click heard here is pure output-path (port/blocking) artefact. */
        if(g_test_tone){
            if(g_port_rate!=44100){
                if(g_port<0){
                    g_port=sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM,GRAIN,44100,SCE_AUDIO_OUT_MODE_STEREO);
                } else {
                    sceAudioOutSetConfig(g_port,GRAIN,44100,SCE_AUDIO_OUT_MODE_STEREO);
                }
                if(g_port>=0){
                    int vl[2]={SCE_AUDIO_VOLUME_0DB,SCE_AUDIO_VOLUME_0DB};
                    sceAudioOutSetVolume(g_port,(SceAudioOutChannelFlag)(SCE_AUDIO_VOLUME_FLAG_L_CH|SCE_AUDIO_VOLUME_FLAG_R_CH),vl);
                    g_port_rate=44100;
                    char s[96];snprintf(s,sizeof s,"tone: BGM port -> %d",g_port);alog(s);
                }
            }
            if(g_port<0){sceKernelDelayThread(5000);continue;}
            for(int i=0;i<GRAIN;i++){
                short v=(short)(12000.0*sin(g_tone_phase));
                block[i*2]=v; block[i*2+1]=v;
                g_tone_phase+=2.0*3.14159265358979*440.0/44100.0;
                if(g_tone_phase>2.0*3.14159265358979) g_tone_phase-=2.0*3.14159265358979;
            }
            int rco=sceAudioOutOutput(g_port,block);
            if(!logged){logged=1;char s[96];snprintf(s,sizeof s,"tone: first rc=%d port=%d",rco,g_port);alog(s);}
            continue;
        }

        if(!primed){plock();size_t u=pcm_used();punlock();if(u<PREBUFFER&&!g_dec_done){sceKernelDelayThread(2000);continue;}primed=1;if(g_state==YM_AUDIO_BUFFERING)g_state=YM_AUDIO_PLAYING;}

        plock();size_t avail=pcm_used();punlock();
        if(primed && avail<g_min_avail) g_min_avail=(int)avail;
        if(avail>=GRAIN){
            plock();pcm_read(block,GRAIN);punlock();
        } else if(g_dec_done && avail>0){
            /* true end: flush the last partial block, zero-padded once */
            plock();size_t t=pcm_read(block,avail);punlock();
            memset(block+t*2,0,(GRAIN-t)*4);
        } else if(g_dec_done){
            if(g_state!=YM_AUDIO_ERROR) g_state=YM_AUDIO_DONE;
            break;
        } else {
            /* underrun: wait for the decoder/network, do NOT emit silence */
            g_underruns++;
            sceKernelDelayThread(2000);continue;
        }

        int nr=g_native_rate;
        /* DIAGNOSTIC: dump the exact PCM we are about to send to the port, so
         * the decoded stream can be analysed on PC for discontinuities. */
        /* (PCM file dump removed: blocking flash I/O in this thread starved SceAudio) */
        if(nr>0 && nr!=g_port_rate){
            /* BGM port (as Vibe): it is the port meant for music playback and
             * accepts all standard rates. Open on the stream's native rate so
             * mpg123 never resamples; reconfigure if the rate changes. */
            if(g_port<0){
                g_port=sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM,GRAIN,nr,SCE_AUDIO_OUT_MODE_STEREO);
            } else {
                sceAudioOutSetConfig(g_port,GRAIN,nr,SCE_AUDIO_OUT_MODE_STEREO);
            }
            int rc2=g_port;
            if(rc2>=0){
                int vl[2]={SCE_AUDIO_VOLUME_0DB,SCE_AUDIO_VOLUME_0DB};
                sceAudioOutSetVolume(g_port,(SceAudioOutChannelFlag)(SCE_AUDIO_VOLUME_FLAG_L_CH|SCE_AUDIO_VOLUME_FLAG_R_CH),vl);
                g_port_rate=nr;
            }
            char s[112];snprintf(s,sizeof s,"out: BGM port %d Hz -> %d rc=%d",nr,g_port,rc2);alog(s);
            if(g_port<0){fail("open port");break;}
        }
        if(g_port<0){sceKernelDelayThread(2000);continue;}
        if(g_volume<100){for(size_t i=0;i<GRAIN*2;i++)block[i]=(short)((int)block[i]*g_volume/100);}
        {
            /* 20..150 Hz bass detector + 8-band frequency splitter (at ~22 kHz effective) */
            static float hp = 0.0f, lp1 = 0.0f, lp2 = 0.0f;
            static float f_st[8] = {0};
            static const float F_A[8] = { 0.024f, 0.045f, 0.085f, 0.15f, 0.26f, 0.42f, 0.65f, 0.90f };
            static const float F_G[8] = { 3.2f, 3.0f, 3.4f, 3.8f, 4.2f, 4.8f, 5.4f, 6.2f };
            const float a_hp = 0.0057f, a_lp = 0.0410f;
            float sb = 0.0f, sr = 0.0f, be[8] = {0};
            for (size_t i = 0; i < GRAIN; i += 2) {
                float s = ((float)block[i * 2] + (float)block[i * 2 + 1]) * (0.5f / 32768.0f);
                hp += a_hp * (s - hp);
                float x = s - hp;
                lp1 += a_lp * (x - lp1);
                lp2 += a_lp * (lp1 - lp2);
                sb += lp2 * lp2;
                sr += s * s;
                float prev = 0.0f;
                for (int k = 0; k < 8; k++) {
                    f_st[k] += F_A[k] * (x - f_st[k]);
                    float band = (k == 0) ? f_st[0] : (f_st[k] - prev);
                    prev = f_st[k];
                    be[k] += band * band;
                }
            }
            float b = sqrtf(sb / (GRAIN / 2)) * 3.4f; if (b > 1.0f) b = 1.0f;
            float r = sqrtf(sr / (GRAIN / 2)) * 2.2f; if (r > 1.0f) r = 1.0f;
            g_lvl_bass = b; g_lvl_rms = r;
            for (int k = 0; k < 8; k++) {
                float v = sqrtf(be[k] / (GRAIN / 2)) * F_G[k];
                if (v > 1.0f) v = 1.0f;
                g_bands[k] = v;
            }
        }
        unsigned long long t0=sceKernelGetProcessTimeWide();
        int rc=sceAudioOutOutput(g_port,block);
        {
            static unsigned long long last_end=0;
            unsigned long long t1=sceKernelGetProcessTimeWide();
            if(last_end && (t1-last_end)>(unsigned long long)GRAIN*1000000ULL/(g_port_rate>0?g_port_rate:44100)*3/2) g_late_blocks++;
            if((t1-t0)>g_max_out_us) g_max_out_us=(unsigned)(t1-t0);
            last_end=t1;
        }
        if(!logged){logged=1;int peak=0;for(size_t i=0;i<GRAIN*2;i++){int x=block[i]<0?-block[i]:block[i];if(x>peak)peak=x;}char s[96];snprintf(s,sizeof s,"out: rc=%d port=%d peak=%d frames=%d",rc,g_port,peak,GRAIN);alog(s);}
        g_played_frames+=GRAIN;
    }
    free(block);return 0;
}

int ym_audio_init(void) {
    if(g_inited)return 0;
    if(mpg123_init()!=MPG123_OK)return -1;
    g_mh=mpg123_new(NULL,NULL);if(!g_mh)return -1;
    mpg123_param(g_mh,MPG123_ADD_FLAGS,MPG123_GAPLESS,0);
    mpg123_format_none(g_mh);
    { const long *rates; size_t nrates=0; mpg123_rates(&rates,&nrates);
      for(size_t i=0;i<nrates;i++) mpg123_format(g_mh,rates[i],MPG123_STEREO,MPG123_ENC_SIGNED_16); }
    mpg123_open_feed(g_mh);
    g_port_rate=0; g_native_rate=0; g_port=-1;
    g_enc_buf=malloc(ENC_CAP);if(!g_enc_buf)return -1;ym_ring_init(&g_enc_ring,g_enc_buf,ENC_CAP);
    g_pcm_cap=PCM_CAP;g_pcm_mem=malloc(g_pcm_cap*4);if(!g_pcm_mem)return -1;g_pcm_rd=g_pcm_wr=0;
    g_enc_mtx=sceKernelCreateMutex("ym_enc",0,0,NULL);g_pcm_mtx=sceKernelCreateMutex("ym_pcm",0,0,NULL);g_api_mtx=sceKernelCreateMutex("ym_aapi",0,0,NULL);
    if(g_enc_mtx<0||g_pcm_mtx<0||g_api_mtx<0)return -1;
    /* Port is opened lazily by the output thread once the stream's native rate
     * is known (MAIN port on native rate -- no resampling, no BGM clicks). */
    g_state=YM_AUDIO_IDLE;g_inited=1;return 0;
}

void ym_audio_stop(void);
void ym_audio_fini(void){if(!g_inited)return;ym_audio_stop();if(g_port>=0){sceAudioOutReleasePort(g_port);g_port=-1;}if(g_enc_mtx>=0){sceKernelDeleteMutex(g_enc_mtx);g_enc_mtx=-1;}if(g_pcm_mtx>=0){sceKernelDeleteMutex(g_pcm_mtx);g_pcm_mtx=-1;}if(g_api_mtx>=0){sceKernelDeleteMutex(g_api_mtx);g_api_mtx=-1;}if(g_mh){mpg123_close(g_mh);mpg123_delete(g_mh);g_mh=NULL;}mpg123_exit();free(g_enc_buf);g_enc_buf=NULL;free(g_pcm_mem);g_pcm_mem=NULL;g_inited=0;}

static void stop_threads(void){
    g_stop=1;
    SceUID *ths[]={&g_net_th,&g_dec_th,&g_out_th};
    for(int i=0;i<3;i++){
        if(*ths[i]<0) continue;
        /* Bounded wait: never hang the exit if a thread is stuck in curl or
         * sceAudioOutOutput. If it does not stop within ~1.5 s we delete it
         * regardless, so the caller (and sceKernelExitProcess) always returns. */
        SceUInt timeout=1500000;
        int wr=sceKernelWaitThreadEnd(*ths[i],NULL,&timeout);
        if(wr<0){
            char s[96];snprintf(s,sizeof s,"stop_threads: thread %d stuck (0x%08X), deleting",i,wr);alog(s);
            sceKernelDeleteThread(*ths[i]);
        } else {
            sceKernelDeleteThread(*ths[i]);
        }
        *ths[i]=-1;
    }
    g_stop=0;
}

static int start_from_offset(long long byte_off, int pos_ms){
    int rate = g_port_rate > 0 ? g_port_rate : (g_native_rate > 0 ? g_native_rate : 44100);
    g_seek_offset = byte_off > 0 ? byte_off : 0;
    g_played_frames = (long long)pos_ms * rate / 1000;
    g_buffered_kb=0;g_pause=0;g_stop=0;g_net_done=0;g_dec_done=0;g_underruns=0;g_min_avail=999999;g_late_blocks=0;g_max_out_us=0;g_net_bytes=0;
    elock();ym_ring_reset(&g_enc_ring);eunlock();plock();g_pcm_rd=g_pcm_wr=0;punlock();
    mpg123_close(g_mh);mpg123_param(g_mh,MPG123_ADD_FLAGS,MPG123_GAPLESS,0);mpg123_format_none(g_mh);
    { const long *rates; size_t nrates=0; mpg123_rates(&rates,&nrates);
      for(size_t i=0;i<nrates;i++) mpg123_format(g_mh,rates[i],MPG123_STEREO,MPG123_ENC_SIGNED_16); }
    mpg123_open_feed(g_mh);g_state=YM_AUDIO_BUFFERING;
    g_out_th=sceKernelCreateThread("ym_out",output_main,OUT_PRIO,OUT_STACK,0,0,NULL);if(g_out_th<0){fail("out thread");return -1;}sceKernelStartThread(g_out_th,0,NULL);
    g_dec_th=sceKernelCreateThread("ym_dec",decode_main,DEC_PRIO,DEC_STACK,0,0,NULL);if(g_dec_th<0){fail("decode thread");stop_threads();return -1;}sceKernelStartThread(g_dec_th,0,NULL);
    g_net_th=sceKernelCreateThread("ym_net",net_main,NET_PRIO,NET_STACK,0,0,NULL);if(g_net_th<0){fail("net thread");stop_threads();return -1;}sceKernelStartThread(g_net_th,0,NULL);return 0;
}
static void audio_stop_unlocked(void){if(g_net_th<0&&g_dec_th<0&&g_out_th<0){if(g_state!=YM_AUDIO_ERROR)g_state=YM_AUDIO_IDLE;return;}g_state=YM_AUDIO_STOPPING;stop_threads();plock();g_pcm_rd=g_pcm_wr=0;punlock();if(g_state!=YM_AUDIO_ERROR)g_state=YM_AUDIO_IDLE;g_played_frames=0;g_buffered_kb=0;}
static int play_url_internal(const char *url,const char *title,const char *artist,int dur){
    if (!g_inited && ym_audio_init() != 0) return -1;
    api_lock();
    audio_stop_unlocked();
    if (!url || !url[0]) { api_unlock(); return -1; }
    snprintf(g_url,sizeof g_url,"%s",url);strncpy(g_title,title?title:"",sizeof g_title-1);g_title[sizeof g_title-1]=0;strncpy(g_artist,artist?artist:"",sizeof g_artist-1);g_artist[sizeof g_artist-1]=0;g_error[0]=0;g_dur_ms=dur>0?dur:-1;g_total_bytes=0;
    int r = start_from_offset(0, 0);
    api_unlock();
    return r;
}
int ym_audio_seek(int target_ms){
    if (!g_inited || !g_url[0] || g_dur_ms <= 0 || g_total_bytes <= 4096) return -1;
    api_lock();
    if (target_ms < 0) target_ms = 0;
    if (target_ms > g_dur_ms - 500) target_ms = g_dur_ms - 500;
    long long off = (g_total_bytes * (long long)target_ms) / (long long)g_dur_ms;
    if (off < 0) off = 0;
    if (off > g_total_bytes - 4096) off = g_total_bytes - 4096;
    int was_paused = g_pause;
    stop_threads();
    int r = start_from_offset(off, target_ms);
    if (r == 0 && was_paused) { g_pause = 1; g_state = YM_AUDIO_PAUSED; }
    api_unlock();
    return r;
}
int ym_audio_play(const char *base,const char *id,const char *title,const char *artist,int dur){
    (void)base;
    if (!id || !id[0]) return -1;
    char u[128]; snprintf(u, sizeof u, "ym:%s", id);
    return play_url_internal(u, title, artist, dur);
}
int ym_audio_play_file(const char *path,const char *title,const char *artist,int dur){
    return play_url_internal(path, title, artist, dur);
}
void ym_audio_pause(void){if(g_state==YM_AUDIO_PLAYING){g_pause=1;g_state=YM_AUDIO_PAUSED;}}
void ym_audio_resume(void){if(g_state==YM_AUDIO_PAUSED){g_pause=0;g_state=YM_AUDIO_PLAYING;}}
void ym_audio_toggle(void){if(g_state==YM_AUDIO_PLAYING)ym_audio_pause();else if(g_state==YM_AUDIO_PAUSED)ym_audio_resume();}
void ym_audio_stop(void){api_lock();audio_stop_unlocked();api_unlock();}
void ym_audio_set_volume(int vol){if(vol<0)vol=0;if(vol>100)vol=100;g_volume=vol;}
void ym_audio_set_quality(int q){if(q<0)q=0;if(q>2)q=2;g_quality=q;}
void ym_audio_get_status(YmAudioStatus *out){if(!out)return;out->state=g_state;out->position_ms=(int)(g_played_frames*1000/(g_port_rate>0?g_port_rate:OUT_RATE));out->duration_ms=g_dur_ms;out->volume=g_volume;out->buffered_kb=g_buffered_kb;strncpy(out->title,g_title,sizeof out->title-1);out->title[sizeof out->title-1]=0;strncpy(out->artist,g_artist,sizeof out->artist-1);out->artist[sizeof out->artist-1]=0;strncpy(out->error,g_error,sizeof out->error-1);out->error[sizeof out->error-1]=0;}
void ym_audio_get_levels(float *bass_out, float *rms_out){
    if(g_state!=YM_AUDIO_PLAYING){ if(bass_out)*bass_out=0.0f; if(rms_out)*rms_out=0.0f; return; }
    if(bass_out)*bass_out=g_lvl_bass;
    if(rms_out)*rms_out=g_lvl_rms;
}
void ym_audio_get_bands(float out[8]){
    if(!out) return;
    if(g_state!=YM_AUDIO_PLAYING){ for(int i=0;i<8;i++) out[i]=0.0f; return; }
    for(int i=0;i<8;i++) out[i]=g_bands[i];
}
const char *ym_audio_error(void){return g_error;}
void ym_audio_test_tone(int on){g_test_tone=on?1:0;}
