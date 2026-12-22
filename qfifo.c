/**
 * Author: luoqi
 * Created Date: 2026-09-04 23:25:22
 * Last Modified: 2026-12-22 23:45:48
 * Modified By: luoqi at <**@****>
 * Copyright (c) 2026 <*****>
 * Description:
 */

#include "qfifo.h"
#include <stdint.h>

#ifndef QFIFO_LIBC_UNDEPENDENT
#include <string.h>
#define memcpy_ memcpy
#else
/* Word-wise fallback memcpy for libc-independent builds */
static void *memcpy_(void *dest, const void *src, size_t n)
{
    char *d = (char *)dest;
    const char *s = (const char *)src;
    if((((uintptr_t)d | (uintptr_t)s) & (sizeof(size_t) - 1)) == 0) {
        while(n >= sizeof(size_t)) {
            *(size_t *)d = *(const size_t *)s;
            d += sizeof(size_t);
            s += sizeof(size_t);
            n -= sizeof(size_t);
        }
    }
    while(n--) {
        *d++ = *s++;
    }
    return dest;
}
#endif

/* Compiler barrier for lock-free SPSC ordering between payload copies and
 * index updates. Single-core targets only need this compiler barrier;
 * multi-core targets require hardware memory barriers. */
#if defined(__GNUC__) || defined(__clang__)
#define QFIFO_BARRIER() __asm__ volatile("" ::: "memory")
#else
#define QFIFO_BARRIER() ((void)0)
#endif

/* --------------------------------------------------------------------------
 * Internal helpers
 * -------------------------------------------------------------------------- */

/* NOTE: in/out are monotonically growing size_t indices owned by the producer
 * and consumer respectively. Power-of-two buffers are masked and wrap naturally
 * with unsigned arithmetic (2^N is a multiple of sz). Non power-of-two buffers
 * wrap at limit = 2 * sz, so a physical offset is idx % sz = (idx < sz ? idx :
 * idx - sz) without any division, and used = (in - out) mod limit is still
 * unambiguous for every value in [0, sz]. */

/** Map a logical index to a physical buffer offset (mask fast path for
 *  power-of-two sizes, single conditional subtract otherwise). */
static inline size_t qfifo_off(const QFifo *fifo, size_t idx)
{
    if(fifo->limit) {
        return (idx >= fifo->sz) ? (idx - fifo->sz) : idx;
    }
    return idx & (fifo->sz - 1);
}

/** An uninitialized (or failed-init) fifo has sz == 0 / buf == NULL. Using it
 *  would copy to a NULL buffer, so every public entry point must reject it. */
static inline bool qfifo_ready(const QFifo *fifo)
{
    return fifo != NULL && fifo->buf != NULL && fifo->sz != 0;
}

/** Advance an index by @p n, wrapping at limit for non power-of-two sizes. */
static inline size_t qfifo_idx_add(const QFifo *fifo, size_t idx, size_t n)
{
    if(!fifo->limit) {
        return idx + n;
    }
    size_t room = fifo->limit - idx;
    return (n >= room) ? (n - room) : (idx + n);
}

/** Retreat an index by @p n, wrapping at limit for non power-of-two sizes. */
static inline size_t qfifo_idx_sub(const QFifo *fifo, size_t idx, size_t n)
{
    if(!fifo->limit) {
        return idx - n;
    }
    return (idx >= n) ? (idx - n) : (fifo->limit - (n - idx));
}

/** Number of bytes in the fifo from snapshot indices (not clamped). */
static inline size_t qfifo_used_raw(const QFifo *fifo, size_t in, size_t out)
{
    if(!fifo->limit || in >= out) {
        return in - out;
    }
    return (fifo->limit - out) + in;
}

/** Copy @p sz bytes from @p src to the write position @p in (no state change). */
static inline void qfifo_copy_in(const QFifo *fifo, size_t in, const uint8_t *src, size_t sz)
{
    size_t off = qfifo_off(fifo, in);
    size_t n = fifo->sz - off; /* bytes until physical wrap */
    if(sz <= n) {
        memcpy_((char *)fifo->buf + off, src, sz);
    } else {
        memcpy_((char *)fifo->buf + off, src, n);
        memcpy_(fifo->buf, src + n, sz - n);
    }
}

/** Copy @p sz bytes from the read position @p out into @p buf (no state change). */
static inline void qfifo_copy_out(const QFifo *fifo, size_t out, void *buf, size_t sz)
{
    size_t off = qfifo_off(fifo, out);
    size_t n = fifo->sz - off; /* bytes until physical wrap */
    if(sz <= n) {
        memcpy_(buf, (const char *)fifo->buf + off, sz);
    } else {
        memcpy_(buf, (const char *)fifo->buf + off, n);
        memcpy_((char *)buf + n, fifo->buf, sz - n);
    }
}

static inline void qfifo_update_max(QFifo *fifo, size_t used)
{
    if(used > fifo->max_used) {
        fifo->max_used = used;
    }
}

static inline void qfifo_lock(QFifo *fifo)
{
    if(fifo->lock) {
        fifo->lock(true);
    }
}

static inline void qfifo_unlock(QFifo *fifo)
{
    if(fifo->lock) {
        fifo->lock(false);
    }
}

/* --------------------------------------------------------------------------
 * Public API
 * -------------------------------------------------------------------------- */

int qfifo_init(QFifo *fifo, void *buf, size_t sz, void (*lock)(bool))
{
    if(!fifo) {
        return -1;
    }
    /* Leave the object in a well-defined "not initialized" state even on
     * failure, otherwise a caller that ignores the return value would later
     * dereference a NULL buffer. */
    fifo->in = 0;
    fifo->out = 0;
    fifo->sz = 0;
    fifo->limit = 0;
    fifo->buf = NULL;
    fifo->max_used = 0;
    fifo->lock = NULL;
    if(!buf || sz == 0) {
        return -1;
    }
    bool pow2 = ((sz & (sz - 1)) == 0);
    /* The wrap limit is 2 * sz for non power-of-two sizes. */
    if(!pow2 && sz > SIZE_MAX / 2) {
        return -1;
    }
    fifo->sz = sz;
    fifo->limit = pow2 ? 0 : (sz << 1);
    fifo->buf = buf;
    fifo->lock = lock;
    return 0;
}

/**
 * @brief Cover-write: always succeeds (sz bytes accepted).
 *        If the buffer is full, oldest data is silently overwritten.
 *        Writes at most fifo->sz bytes of the *tail* of @p data when
 *        @p sz exceeds the buffer size.
 */
size_t qfifo_write(QFifo *fifo, const void *data, size_t sz)
{
    if(!qfifo_ready(fifo) || !data || sz == 0) {
        return 0;
    }

    qfifo_lock(fifo);

    size_t in = fifo->in;
    size_t out = fifo->out;
    size_t out_orig = out;
    size_t used = qfifo_used_raw(fifo, in, out);
    if(used > fifo->sz) {
        /* Indices were corrupted (race or reset in between): treat the fifo as
         * full and repair the read position so "sz - used" cannot underflow. */
        out = qfifo_idx_sub(fifo, in, fifo->sz);
        used = fifo->sz;
    }
    size_t freesp = fifo->sz - used;
    size_t wsz = (sz < fifo->sz) ? sz : fifo->sz;
    const uint8_t *src = (const uint8_t *)data;
    if(sz > fifo->sz) {
        src += sz - fifo->sz; /* keep only the tail of oversized input */
    }

    /* Advance out-pointer to make room (cover semantics) */
    if(wsz > freesp) {
        out = qfifo_idx_add(fifo, out, wsz - freesp);
    }

    qfifo_copy_in(fifo, in, src, wsz);

    size_t new_in = qfifo_idx_add(fifo, in, wsz);
    qfifo_update_max(fifo, (wsz > freesp) ? fifo->sz : (used + wsz));

    /* Publish payload and dropped bytes before publishing the new write index. */
    QFIFO_BARRIER();
    if(out != out_orig) {
        fifo->out = out;
    }
    fifo->in = new_in;

    qfifo_unlock(fifo);
    return wsz;
}

size_t qfifo_write_non_cover(QFifo *fifo, const void *data, size_t sz)
{
    if(!qfifo_ready(fifo) || !data || sz == 0) {
        return 0;
    }

    qfifo_lock(fifo);

    size_t in = fifo->in;
    size_t out = fifo->out;
    size_t out_orig = out;
    size_t used = qfifo_used_raw(fifo, in, out);
    if(used > fifo->sz) {
        /* Same defensive repair as the cover-write path. */
        out = qfifo_idx_sub(fifo, in, fifo->sz);
        used = fifo->sz;
    }
    size_t freesp = fifo->sz - used;
    size_t wsz = (sz < freesp) ? sz : freesp;

    if(wsz == 0) {
        if(out != out_orig) {
            fifo->out = out;
        }
        qfifo_unlock(fifo);
        return 0;
    }

    qfifo_copy_in(fifo, in, (const uint8_t *)data, wsz);

    size_t new_in = qfifo_idx_add(fifo, in, wsz);
    qfifo_update_max(fifo, used + wsz);

    /* Publish payload before publishing the new write index. */
    QFIFO_BARRIER();
    fifo->in = new_in;

    qfifo_unlock(fifo);
    return wsz;
}

size_t qfifo_read(QFifo *fifo, void *buf, size_t sz)
{
    if(!qfifo_ready(fifo) || !buf || sz == 0) {
        return 0;
    }

    qfifo_lock(fifo);

    size_t in = fifo->in;
    QFIFO_BARRIER(); /* payload must be read after observing the write index */
    size_t out = fifo->out;
    size_t used = qfifo_used_raw(fifo, in, out);
    if(used > fifo->sz) {
        used = fifo->sz; /* corrupted index count: never read past the ring */
    }
    if(sz > fifo->sz) {
        sz = fifo->sz; /* the destination may be bigger than the ring */
    }
    sz = (sz < used) ? sz : used;

    if(sz == 0) {
        qfifo_unlock(fifo);
        return 0;
    }

    /* Read in 1 or 2 contiguous segments */
    qfifo_copy_out(fifo, out, buf, sz);
    size_t new_out = qfifo_idx_add(fifo, out, sz);

    /* Release consumed space only after the payload copies have completed. */
    QFIFO_BARRIER();
    fifo->out = new_out;

    qfifo_unlock(fifo);
    return sz;
}

void qfifo_reset(QFifo *fifo)
{
    if(!qfifo_ready(fifo)) {
        return;
    }
    qfifo_lock(fifo);
    fifo->in = 0;
    fifo->out = 0;
    fifo->max_used = 0;
    qfifo_unlock(fifo);
}

size_t qfifo_peek(QFifo *fifo, void *buf, size_t sz)
{
    if(!qfifo_ready(fifo) || !buf || sz == 0) {
        return 0;
    }

    qfifo_lock(fifo);

    size_t in = fifo->in;
    QFIFO_BARRIER(); /* payload must be read after observing the write index */
    size_t out = fifo->out;
    size_t used = qfifo_used_raw(fifo, in, out);
    if(used > fifo->sz) {
        used = fifo->sz; /* corrupted index count: never read past the ring */
    }
    if(sz > fifo->sz) {
        sz = fifo->sz; /* the destination may be bigger than the ring */
    }
    sz = (sz < used) ? sz : used;

    if(sz == 0) {
        qfifo_unlock(fifo);
        return 0;
    }

    /* Peek in 1 or 2 contiguous segments (read-only, out unchanged) */
    qfifo_copy_out(fifo, out, buf, sz);

    qfifo_unlock(fifo);
    return sz;
}

size_t qfifo_used(QFifo *fifo)
{
    if(!qfifo_ready(fifo)) {
        return 0;
    }
    size_t in = fifo->in;
    size_t out = fifo->out;
    size_t used = qfifo_used_raw(fifo, in, out);
    return (used <= fifo->sz) ? used : fifo->sz;
}

size_t qfifo_available(QFifo *fifo)
{
    if(!qfifo_ready(fifo)) {
        return 0;
    }
    size_t in = fifo->in;
    size_t out = fifo->out;
    size_t used = qfifo_used_raw(fifo, in, out);
    if(used > fifo->sz) {
        used = fifo->sz;
    }
    return fifo->sz - used;
}

size_t qfifo_max_used(QFifo *fifo)
{
    if(!qfifo_ready(fifo)) {
        return 0;
    }
    return (fifo->max_used <= fifo->sz) ? fifo->max_used : fifo->sz;
}
