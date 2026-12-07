#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>

#include "downloads.h"
#include "config.h"
#include "net.h"
#include "ym_api.h"

static volatile int g_dl_busy = 0;
static volatile int g_dl_done = 0;
static volatile int g_dl_ok = 0;
static char g_dl_base[192];
static YmTrack g_dl_tr;

void ym_dl_path(const char *id, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s.mp3", YM_DL_DIR, id ? id : "");
}

int ym_dl_exists(const char *id) {
    if (!id || !id[0]) return 0;
    char p[160];
    ym_dl_path(id, p, sizeof(p));
    SceIoStat st;
    return (sceIoGetstat(p, &st) >= 0 && st.st_size > 1024);
}

static void sanitize_field(char *dst, size_t cap, const char *src) {
    size_t o = 0;
    if (!src) { if (cap) dst[0] = '\0'; return; }
    for (; *src && o + 1 < cap; src++) {
        char c = *src;
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        dst[o++] = c;
    }
    dst[o] = '\0';
}

int ym_dl_load(YmTrack *out, int max_n) {
    static char buf[32 * 1024];
    SceUID fd = sceIoOpen(YM_DL_INDEX, SCE_O_RDONLY, 0);
    if (fd < 0) return 0;
    int got = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (got <= 0) return 0;
    buf[got] = '\0';

    int n = 0;
    char *line = buf;
    while (line && *line && n < max_n) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *f1 = strchr(line, '\t');
        char *f2 = f1 ? strchr(f1 + 1, '\t') : NULL;
        char *f3 = f2 ? strchr(f2 + 1, '\t') : NULL;
        char *f4 = f3 ? strchr(f3 + 1, '\t') : NULL;
        if (f1 && f2 && f3 && f4) {
            *f1 = *f2 = *f3 = *f4 = '\0';
            if (ym_dl_exists(line)) {
                YmTrack *t = &out[n];
                memset(t, 0, sizeof(*t));
                strncpy(t->id, line, sizeof(t->id) - 1);
                strncpy(t->title, f1 + 1, sizeof(t->title) - 1);
                strncpy(t->artist, f2 + 1, sizeof(t->artist) - 1);
                strncpy(t->album, f3 + 1, sizeof(t->album) - 1);
                t->dur_ms = atoi(f4 + 1);
                t->avail = 1;
                n++;
            }
        }
        line = nl ? (nl + 1) : NULL;
    }
    return n;
}

#define DL_WBUF_SZ (64 * 1024)
#define DL_WORKERS 2

typedef struct DlCtx {
    SceUID fd;
    int err;
    unsigned char *wbuf;
    size_t wlen;
} DlCtx;

static void dl_flush(DlCtx *c) {
    if (c->fd >= 0 && c->wlen > 0 && !c->err) {
        int w = sceIoWrite(c->fd, c->wbuf, (SceSize)c->wlen);
        if (w != (int)c->wlen) c->err = 1;
        c->wlen = 0;
    }
}

static int dl_stream_cb(void *u, const char *data, size_t len) {
    DlCtx *c = (DlCtx *)u;
    if (c->fd < 0 || c->err) return 1;
    size_t off = 0;
    while (off < len) {
        size_t room = DL_WBUF_SZ - c->wlen;
        size_t chunk = (len - off < room) ? (len - off) : room;
        memcpy(c->wbuf + c->wlen, data + off, chunk);
        c->wlen += chunk;
        off += chunk;
        if (c->wlen >= DL_WBUF_SZ) {
            dl_flush(c);
            if (c->err) return 1;
        }
    }
    return 0;
}

static YmTrack g_dl_q[YM_MAX_RESULTS];
static volatile int g_dl_ok_flags[YM_MAX_RESULTS];
static volatile int g_dl_q_n = 0, g_dl_q_next = 0, g_dl_q_done = 0, g_dl_all_ok = 1;
static SceUID g_dl_mtx = -1;

static int dl_one_track(const YmTrack *tr, unsigned char *wbuf) {
    if (!tr || !tr->id[0]) return 0;
    if (ym_dl_exists(tr->id)) return 2; /* already existed */
    char tmp[180], fin[160];
    char *url = (char *)malloc(2048);
    if (!url) return 0;
    ym_dl_path(tr->id, fin, sizeof(fin));
    snprintf(tmp, sizeof(tmp), "%s.tmp", fin);

    int status = 0, ok = 0;
    for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        if (attempt > 0) sceKernelDelayThread(400 * 1000);
        if (ym_api_resolve_stream(tr->id, 2, url, 2048) == 0) {
            DlCtx ctx = { sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777), 0, wbuf, 0 };
            if (ctx.fd >= 0) {
                int rc = ym_http_get_stream(url, dl_stream_cb, &ctx, &status);
                dl_flush(&ctx);
                sceIoClose(ctx.fd);
                SceIoStat st;
                if (rc == YM_HTTP_OK && !ctx.err && sceIoGetstat(tmp, &st) >= 0 && st.st_size > 4096) {
                    sceIoRemove(fin);
                    if (sceIoRename(tmp, fin) >= 0) ok = 1;
                }
                if (!ok) sceIoRemove(tmp);
            }
        }
        ym_logf("dl: %s try=%d ok=%d http=%d", tr->id, attempt + 1, ok, status);
    }
    free(url);
    return ok;
}

static int dl_worker(unsigned int args, void *arg) {
    (void)args; (void)arg;
    unsigned char *wbuf = (unsigned char *)malloc(DL_WBUF_SZ);
    if (!wbuf) { sceKernelExitDeleteThread(0); return 0; }
    for (;;) {
        int idx = -1;
        if (g_dl_mtx >= 0) sceKernelLockMutex(g_dl_mtx, 1, NULL);
        while (g_dl_q_next < g_dl_q_n) {
            int cand = g_dl_q_next++;
            if (g_dl_ok_flags[cand] == 0) { idx = cand; break; }
        }
        if (g_dl_mtx >= 0) sceKernelUnlockMutex(g_dl_mtx, 1);
        if (idx < 0) break;
        int r = dl_one_track(&g_dl_q[idx], wbuf);
        g_dl_ok_flags[idx] = r;
        if (r > 0) {
            if (g_dl_mtx >= 0) sceKernelLockMutex(g_dl_mtx, 1, NULL);
            g_dl_q_done++;
            if (g_dl_mtx >= 0) sceKernelUnlockMutex(g_dl_mtx, 1);
        }
    }
    free(wbuf);
    sceKernelExitDeleteThread(0);
    return 0;
}

static int dl_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    sceIoMkdir(YM_CONFIG_DIR, 0777);
    sceIoMkdir(YM_DL_DIR, 0777);
    if (g_dl_mtx < 0) g_dl_mtx = sceKernelCreateMutex("ym_dlm", 0, 0, NULL);
    for (int i = 0; i < g_dl_q_n; i++) g_dl_ok_flags[i] = 0;

    /* Verify after each pass that all tracks in the album exist on disk; retry missing ones */
    int verified_ok = 0;
    for (int pass = 0; pass < 3; pass++) {
        int missing = 0;
        for (int i = 0; i < g_dl_q_n; i++) {
            if (ym_dl_exists(g_dl_q[i].id)) {
                if (g_dl_ok_flags[i] == 0) g_dl_ok_flags[i] = 1;
            } else {
                g_dl_ok_flags[i] = 0;
                missing++;
            }
        }
        g_dl_q_done = g_dl_q_n - missing;
        if (missing == 0) { verified_ok = 1; break; }
        if (pass > 0) {
            ym_logf("dl: verify pass %d -> %d/%d missing, retrying", pass, missing, g_dl_q_n);
            sceKernelDelayThread(600 * 1000);
        }
        g_dl_q_next = 0;
        int nw = (missing < DL_WORKERS) ? missing : DL_WORKERS;
        SceUID ws[DL_WORKERS];
        for (int i = 0; i < nw; i++) {
            ws[i] = sceKernelCreateThread("ym_dlw", dl_worker, 0x10000100, 0x80000, 0, 0, NULL);
            if (ws[i] >= 0) sceKernelStartThread(ws[i], 0, NULL);
        }
        for (int i = 0; i < nw; i++) {
            if (ws[i] >= 0) { sceKernelWaitThreadEnd(ws[i], NULL, NULL); sceKernelDeleteThread(ws[i]); }
        }
    }
    int final_present = 0;
    for (int i = 0; i < g_dl_q_n; i++) if (ym_dl_exists(g_dl_q[i].id)) final_present++;
    verified_ok = (final_present == g_dl_q_n);
    ym_logf("dl: final verify %d/%d", final_present, g_dl_q_n);

    /* Append newly downloaded tracks to index.tsv strictly in original album order */
    SceUID ifd = sceIoOpen(YM_DL_INDEX, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (ifd >= 0) {
        for (int i = 0; i < g_dl_q_n; i++) {
            if (g_dl_ok_flags[i] != 1 || !ym_dl_exists(g_dl_q[i].id)) continue;
            const YmTrack *tr = &g_dl_q[i];
            char ti[96], ar[96], al[64], row[320];
            sanitize_field(ti, sizeof(ti), tr->title);
            sanitize_field(ar, sizeof(ar), tr->artist);
            sanitize_field(al, sizeof(al), tr->album[0] ? tr->album : "Без альбома");
            int n = snprintf(row, sizeof(row), "%s\t%s\t%s\t%s\t%d\n",
                             tr->id, ti, ar, al, tr->dur_ms);
            sceIoWrite(ifd, row, (SceSize)n);
        }
        sceIoClose(ifd);
    }

    g_dl_ok = verified_ok;
    g_dl_done = 1;
    g_dl_busy = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}

int ym_dl_delete_album(const char *album_name) {
    if (!album_name || !album_name[0] || g_dl_busy) return -1;
    YmTrack all[YM_MAX_RESULTS];
    int n = ym_dl_load(all, YM_MAX_RESULTS);
    int removed = 0;
    char tmp_idx[180];
    snprintf(tmp_idx, sizeof(tmp_idx), "%s.tmp", YM_DL_INDEX);
    SceUID fd = sceIoOpen(tmp_idx, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return -1;
    for (int i = 0; i < n; i++) {
        const char *al = all[i].album[0] ? all[i].album : "Без альбома";
        if (!strcmp(al, album_name)) {
            char fp[160]; ym_dl_path(all[i].id, fp, sizeof(fp));
            sceIoRemove(fp);
            removed++;
        } else {
            char row[320];
            int rn = snprintf(row, sizeof(row), "%s\t%s\t%s\t%s\t%d\n",
                              all[i].id, all[i].title, all[i].artist, al, all[i].dur_ms);
            sceIoWrite(fd, row, (SceSize)rn);
        }
    }
    sceIoClose(fd);
    sceIoRemove(YM_DL_INDEX);
    sceIoRename(tmp_idx, YM_DL_INDEX);
    return removed;
}

int ym_dl_start(const char *base_url, const YmTrack *t) {
    if (!t || !t->id[0]) return -1;
    if (ym_dl_exists(t->id)) return 1;
    if (g_dl_busy) return -2;
    (void)base_url;
    g_dl_q[0] = *t; g_dl_q_n = 1; g_dl_q_done = 0;
    g_dl_busy = 1;
    SceUID th = sceKernelCreateThread("ym_dl", dl_thread, 0x10000100, 0x80000, 0, 0, NULL);
    if (th < 0) { g_dl_busy = 0; return -3; }
    sceKernelStartThread(th, 0, NULL);
    return 0;
}

int ym_dl_start_album(const char *base_url, const YmTrack *tracks, int count) {
    (void)base_url;
    if (!tracks || count <= 0) return -1;
    if (g_dl_busy) return -2;
    int n = 0;
    for (int i = 0; i < count && n < YM_MAX_RESULTS; i++) {
        if (tracks[i].avail && !ym_dl_exists(tracks[i].id)) g_dl_q[n++] = tracks[i];
    }
    if (n == 0) return 1;
    g_dl_q_n = n; g_dl_q_done = 0; g_dl_busy = 1;
    SceUID th = sceKernelCreateThread("ym_dl", dl_thread, 0x10000100, 0x80000, 0, 0, NULL);
    if (th < 0) { g_dl_busy = 0; return -3; }
    sceKernelStartThread(th, 0, NULL);
    return 0;
}

void ym_dl_progress(int *done, int *total) {
    if (done) *done = g_dl_q_done;
    if (total) *total = g_dl_q_n;
}

int ym_dl_busy(void) { return g_dl_busy; }

int ym_dl_poll_done(int *ok) {
    if (!g_dl_done) return 0;
    if (ok) *ok = g_dl_ok;
    g_dl_done = 0;
    return 1;
}
