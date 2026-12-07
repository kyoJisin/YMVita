/* YMRing -- byte ring buffer with monotonic counters (no modulo ambiguity).
 *
 * Used by audio.c to move encoded MP3 bytes from the libcurl callback
 * (producer thread) to the mpg123 decoder (consumer thread).
 *
 * Header-only and allocation-free so tools/test_ring.c can exercise the
 * exact same code on the PC. Synchronisation is the CALLER's business:
 * audio.c guards it with a SceUID mutex. All indices are monotonic size_t
 * counters, so "used" is always wr - rd -- no wraparound edge cases.
 */
#ifndef YM_RING_H
#define YM_RING_H

#include <stddef.h>
#include <string.h>

typedef struct YmRing {
    unsigned char *buf;
    size_t         cap;    /* usable capacity in bytes        */
    size_t         rd;     /* monotonic read counter          */
    size_t         wr;     /* monotonic write counter         */
} YmRing;

static inline void ym_ring_init(YmRing *r, unsigned char *buf, size_t cap) {
    r->buf = buf;
    r->cap = cap;
    r->rd = 0;
    r->wr = 0;
}

static inline void ym_ring_reset(YmRing *r) {
    r->rd = 0;
    r->wr = 0;
}

static inline size_t ym_ring_used(const YmRing *r) { return r->wr - r->rd; }
static inline size_t ym_ring_free(const YmRing *r) { return r->cap - (r->wr - r->rd); }
static inline int    ym_ring_empty(const YmRing *r) { return r->wr == r->rd; }

/* Writes up to n bytes. Returns the number actually written (0 when full). */
static inline size_t ym_ring_write(YmRing *r, const void *src, size_t n) {
    size_t space = ym_ring_free(r);
    if (n > space) n = space;
    if (!n) return 0;

    size_t off = r->wr % r->cap;
    size_t first = r->cap - off;
    if (first > n) first = n;
    memcpy(r->buf + off, src, first);
    if (n > first) memcpy(r->buf, (const unsigned char *)src + first, n - first);
    r->wr += n;
    return n;
}

/* Reads up to n bytes. Returns the number actually read (0 when empty). */
static inline size_t ym_ring_read(YmRing *r, void *dst, size_t n) {
    size_t used = ym_ring_used(r);
    if (n > used) n = used;
    if (!n) return 0;

    size_t off = r->rd % r->cap;
    size_t first = r->cap - off;
    if (first > n) first = n;
    memcpy(dst, r->buf + off, first);
    if (n > first) memcpy((unsigned char *)dst + first, r->buf, n - first);
    r->rd += n;
    return n;
}

/* Peeks without consuming. */
static inline size_t ym_ring_peek(const YmRing *r, void *dst, size_t n) {
    size_t used = ym_ring_used(r);
    if (n > used) n = used;
    if (!n) return 0;
    size_t off = r->rd % r->cap;
    size_t first = r->cap - off;
    if (first > n) first = n;
    memcpy(dst, r->buf + off, first);
    if (n > first) memcpy((unsigned char *)dst + first, r->buf, n - first);
    return n;
}

/* Consumes n bytes without copying. */
static inline size_t ym_ring_skip(YmRing *r, size_t n) {
    size_t used = ym_ring_used(r);
    if (n > used) n = used;
    r->rd += n;
    return n;
}

#endif /* YM_RING_H */
