/**
 * Comprehensive test suite for qfifo.
 *
 * The tests cover the public API, boundary conditions, wrap-around behavior,
 * cover/non-cover write semantics, lock callback pairing, defensive handling
 * of corrupted indices, and randomized model-based verification.
 */

#include "qfifo.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if(!(cond)) {                                                        \
            fprintf(stderr, "  %s:%d: check failed: %s\n", __FILE__,         \
                    __LINE__, #cond);                                        \
            g_failures++;                                                    \
        }                                                                    \
    } while(0)

#define MODEL_CHECK(cond, ...)                                               \
    do {                                                                     \
        g_checks++;                                                          \
        if(!(cond)) {                                                        \
            fprintf(stderr, "  %s:%d: model mismatch: ", __FILE__, __LINE__);\
            fprintf(stderr, __VA_ARGS__);                                    \
            fprintf(stderr, "\n");                                           \
            g_failures++;                                                    \
            return;                                                          \
        }                                                                    \
    } while(0)

static const size_t k_caps[] = {
    1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 100, 127, 128, 255, 256
};

#define CAP_COUNT (sizeof(k_caps) / sizeof(k_caps[0]))

static void fill_pattern(uint8_t *buf, size_t n, uint8_t seed)
{
    for(size_t i = 0; i < n; i++) {
        buf[i] = (uint8_t)(seed + i * 37u);
    }
}

static void report_mismatch(const char *what, size_t cap, size_t i,
                            uint8_t expected, uint8_t actual)
{
    fprintf(stderr, "  %s mismatch: cap=%zu index=%zu expected=%u actual=%u\n",
            what, cap, i, (unsigned)expected, (unsigned)actual);
}

/* --------------------------------------------------------------------------
 * Initialization and argument validation
 * -------------------------------------------------------------------------- */

static void test_init_invalid_args(void)
{
    QFifo fifo;
    uint8_t storage[16];

    CHECK(qfifo_init(NULL, storage, sizeof(storage), NULL) == -1);

    memset(&fifo, 0xA5, sizeof(fifo));
    CHECK(qfifo_init(&fifo, NULL, sizeof(storage), NULL) == -1);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 0);
    CHECK(qfifo_max_used(&fifo) == 0);
    CHECK(qfifo_write(&fifo, "x", 1) == 0);
    CHECK(qfifo_read(&fifo, storage, 1) == 0);
    CHECK(qfifo_peek(&fifo, storage, 1) == 0);
    qfifo_reset(&fifo);
    CHECK(qfifo_used(&fifo) == 0);

    memset(&fifo, 0xA5, sizeof(fifo));
    CHECK(qfifo_init(&fifo, storage, 0, NULL) == -1);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 0);

    /* A failed re-initialization must fully clear a previously valid fifo. */
    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);
    CHECK(qfifo_write_non_cover(&fifo, "abcdef", 6) == 6);
    CHECK(qfifo_used(&fifo) == 6);
    CHECK(qfifo_init(&fifo, NULL, sizeof(storage), NULL) == -1);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 0);
    CHECK(qfifo_max_used(&fifo) == 0);
    CHECK(qfifo_write(&fifo, "x", 1) == 0);
    CHECK(qfifo_read(&fifo, storage, 1) == 0);
    CHECK(qfifo_peek(&fifo, storage, 1) == 0);
    qfifo_reset(&fifo);

    /* Non power-of-two capacity above SIZE_MAX / 2 cannot use a 2 * sz limit. */
    uint8_t dummy = 0;
    CHECK(qfifo_init(&fifo, &dummy, (SIZE_MAX / 2) + 2, NULL) == -1);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 0);

    /* Capacity 1 is a power of two and must be accepted. */
    CHECK(qfifo_init(&fifo, &dummy, 1, NULL) == 0);
    CHECK(qfifo_available(&fifo) == 1);
}

static void test_zero_initialized_fifo(void)
{
    QFifo fifo;
    uint8_t data = 0x55;

    memset(&fifo, 0, sizeof(fifo));

    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 0);
    CHECK(qfifo_max_used(&fifo) == 0);
    CHECK(qfifo_write(&fifo, &data, 1) == 0);
    CHECK(qfifo_write_non_cover(&fifo, &data, 1) == 0);
    CHECK(qfifo_read(&fifo, &data, 1) == 0);
    CHECK(qfifo_peek(&fifo, &data, 1) == 0);
    qfifo_reset(&fifo);
    CHECK(qfifo_used(&fifo) == 0);
}

static void test_zero_length_and_null_requests(void)
{
    QFifo fifo;
    uint8_t storage[8];
    uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t out[8] = {0};

    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);

    CHECK(qfifo_write(&fifo, NULL, 4) == 0);
    CHECK(qfifo_write(&fifo, data, 0) == 0);
    CHECK(qfifo_write(&fifo, NULL, 0) == 0);
    CHECK(qfifo_write_non_cover(&fifo, NULL, 4) == 0);
    CHECK(qfifo_write_non_cover(&fifo, data, 0) == 0);
    CHECK(qfifo_read(&fifo, NULL, 4) == 0);
    CHECK(qfifo_read(&fifo, out, 0) == 0);
    CHECK(qfifo_read(&fifo, NULL, 0) == 0);
    CHECK(qfifo_peek(&fifo, NULL, 4) == 0);
    CHECK(qfifo_peek(&fifo, out, 0) == 0);
    CHECK(qfifo_peek(&fifo, NULL, 0) == 0);

    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == sizeof(storage));
    CHECK(qfifo_max_used(&fifo) == 0);

    /* Empty fifo with valid destination arguments still returns 0. */
    CHECK(qfifo_read(&fifo, out, 4) == 0);
    CHECK(qfifo_peek(&fifo, out, 4) == 0);
    CHECK(qfifo_used(&fifo) == 0);
}

/* --------------------------------------------------------------------------
 * Basic write / read / peek
 * -------------------------------------------------------------------------- */

static void test_write_read_all_capacities(void)
{
    QFifo fifo;
    uint8_t storage[300];
    uint8_t src[300];
    uint8_t dst[300];

    for(size_t c = 0; c < CAP_COUNT; c++) {
        size_t cap = k_caps[c];
        fill_pattern(src, cap, (uint8_t)cap);

        CHECK(qfifo_init(&fifo, storage, cap, NULL) == 0);
        CHECK(qfifo_used(&fifo) == 0);
        CHECK(qfifo_available(&fifo) == cap);
        CHECK(qfifo_max_used(&fifo) == 0);

        CHECK(qfifo_write_non_cover(&fifo, src, cap) == cap);
        CHECK(qfifo_used(&fifo) == cap);
        CHECK(qfifo_available(&fifo) == 0);
        CHECK(qfifo_max_used(&fifo) == cap);

        /* Full non-cover write must not overwrite or report success. */
        uint8_t extra = 0xEE;
        CHECK(qfifo_write_non_cover(&fifo, &extra, 1) == 0);
        CHECK(qfifo_used(&fifo) == cap);

        /* Peek the complete ring without consuming it. */
        memset(dst, 0, sizeof(dst));
        CHECK(qfifo_peek(&fifo, dst, cap + 10) == cap);
        CHECK(memcmp(dst, src, cap) == 0);
        CHECK(qfifo_used(&fifo) == cap);

        /* Read in two pieces. */
        size_t first = (cap > 1) ? (cap / 2) : 1;
        memset(dst, 0, sizeof(dst));
        CHECK(qfifo_read(&fifo, dst, first) == first);
        CHECK(memcmp(dst, src, first) == 0);
        CHECK(qfifo_used(&fifo) == cap - first);
        CHECK(qfifo_available(&fifo) == first);

        memset(dst, 0, sizeof(dst));
        CHECK(qfifo_read(&fifo, dst, cap + 10) == cap - first);
        CHECK(memcmp(dst, src + first, cap - first) == 0);
        CHECK(qfifo_used(&fifo) == 0);
        CHECK(qfifo_available(&fifo) == cap);
        CHECK(qfifo_max_used(&fifo) == cap);

        /* Empty again. */
        CHECK(qfifo_read(&fifo, dst, 1) == 0);
        CHECK(qfifo_peek(&fifo, dst, 1) == 0);
        CHECK(qfifo_used(&fifo) == 0);
    }
}

static void test_write_non_cover_semantics(void)
{
    QFifo fifo;
    uint8_t storage[6];
    uint8_t src[16];
    uint8_t dst[16];

    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);
    fill_pattern(src, sizeof(src), 0x11);

    /* Partial write fills the fifo exactly. */
    CHECK(qfifo_write_non_cover(&fifo, src, 4) == 4);
    CHECK(qfifo_write_non_cover(&fifo, src + 4, 5) == 2);
    CHECK(qfifo_write_non_cover(&fifo, src + 6, 1) == 0);
    CHECK(qfifo_used(&fifo) == 6);
    CHECK(qfifo_available(&fifo) == 0);

    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 6);
    CHECK(memcmp(dst, src, 6) == 0);

    /* Oversized request on an empty ring stores the leading capacity bytes. */
    CHECK(qfifo_write_non_cover(&fifo, src, 10) == 6);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 6);
    CHECK(memcmp(dst, src, 6) == 0);
    CHECK(qfifo_used(&fifo) == 0);

    /* Oversized request on a partially filled ring only writes free bytes. */
    CHECK(qfifo_write_non_cover(&fifo, "ab", 2) == 2);
    CHECK(qfifo_write_non_cover(&fifo, "CDEFGHIJ", 8) == 4);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 6);
    CHECK(memcmp(dst, "abCDEF", 6) == 0);
    CHECK(qfifo_used(&fifo) == 0);
}

static void test_cover_write_semantics(void)
{
    QFifo fifo;
    uint8_t storage[5];
    uint8_t src[16];
    uint8_t dst[16];

    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);

    /* Oversized request keeps only the tail of the input. */
    fill_pattern(src, 10, 0x21);
    CHECK(qfifo_write(&fifo, src, 10) == 5);
    CHECK(qfifo_used(&fifo) == 5);
    CHECK(qfifo_available(&fifo) == 0);
    CHECK(qfifo_max_used(&fifo) == 5);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 5);
    CHECK(memcmp(dst, src + 5, 5) == 0);

    /* Cover write on a full ring drops the oldest bytes. */
    CHECK(qfifo_write(&fifo, "ABCDE", 5) == 5);
    CHECK(qfifo_write(&fifo, "XY", 2) == 2);
    CHECK(qfifo_used(&fifo) == 5);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 5);
    CHECK(memcmp(dst, "CDEXY", 5) == 0);

    /* Cover write that fits into free space must preserve existing data. */
    CHECK(qfifo_write(&fifo, "abc", 3) == 3);
    CHECK(qfifo_read(&fifo, dst, 1) == 1);
    CHECK(dst[0] == 'a');
    CHECK(qfifo_used(&fifo) == 2);
    CHECK(qfifo_write(&fifo, "XYZ", 3) == 3);
    CHECK(qfifo_used(&fifo) == 5);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 5);
    CHECK(memcmp(dst, "bcXYZ", 5) == 0);

    /* Partial overflow drops exactly the oldest bytes. */
    CHECK(qfifo_write(&fifo, "abcde", 5) == 5);
    CHECK(qfifo_write(&fifo, "WXYZ", 4) == 4);
    CHECK(qfifo_used(&fifo) == 5);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 5);
    CHECK(memcmp(dst, "eWXYZ", 5) == 0);

    /* A single-byte overwrite on a full ring. */
    CHECK(qfifo_write(&fifo, "12345", 5) == 5);
    CHECK(qfifo_write(&fifo, "9", 1) == 1);
    memset(dst, 0, sizeof(dst));
    CHECK(qfifo_read(&fifo, dst, sizeof(dst)) == 5);
    CHECK(memcmp(dst, "23459", 5) == 0);
}

static void test_cover_write_all_capacities(void)
{
    QFifo fifo;
    uint8_t storage[300];
    uint8_t src[700];
    uint8_t expected[300];
    uint8_t actual[300];

    for(size_t c = 0; c < CAP_COUNT; c++) {
        size_t cap = k_caps[c];
        CHECK(qfifo_init(&fifo, storage, cap, NULL) == 0);

        /* Fill to capacity with a known pattern. */
        fill_pattern(expected, cap, (uint8_t)(cap + 3));
        CHECK(qfifo_write_non_cover(&fifo, expected, cap) == cap);
        CHECK(qfifo_used(&fifo) == cap);

        /* Oversized cover write keeps only the trailing cap bytes. */
        size_t req = cap * 2 + 3;
        fill_pattern(src, req, (uint8_t)(cap + 9));
        CHECK(qfifo_write(&fifo, src, req) == cap);
        CHECK(qfifo_used(&fifo) == cap);
        CHECK(qfifo_max_used(&fifo) == cap);
        memcpy(expected, src + (req - cap), cap);

        memset(actual, 0, sizeof(actual));
        CHECK(qfifo_peek(&fifo, actual, cap) == cap);
        CHECK(memcmp(actual, expected, cap) == 0);

        /* Overwrite a strict subset and verify exact rotation. */
        size_t k = (cap > 1) ? (cap / 2) : 1;
        fill_pattern(src, k, (uint8_t)(cap + 0x55));
        CHECK(qfifo_write(&fifo, src, k) == k);
        if(k < cap) {
            memmove(expected, expected + k, cap - k);
            memcpy(expected + (cap - k), src, k);
        } else {
            memcpy(expected, src, cap);
        }
        memset(actual, 0, sizeof(actual));
        CHECK(qfifo_read(&fifo, actual, cap) == cap);
        CHECK(memcmp(actual, expected, cap) == 0);
        CHECK(qfifo_used(&fifo) == 0);
    }
}

/* --------------------------------------------------------------------------
 * Wrap-around tests
 * -------------------------------------------------------------------------- */

static void test_wrap_positions(void)
{
    QFifo fifo;
    uint8_t storage[300];
    uint8_t src[300];
    uint8_t expected[300];
    uint8_t actual[300];

    for(size_t c = 0; c < CAP_COUNT; c++) {
        size_t cap = k_caps[c];
        for(size_t pre = 0; pre <= cap + 2; pre++) {
            CHECK(qfifo_init(&fifo, storage, cap, NULL) == 0);

            /* Advance both logical indices to the desired physical offset. */
            size_t rem = pre;
            while(rem > 0) {
                size_t chunk = (rem < cap) ? rem : cap;
                fill_pattern(src, chunk, (uint8_t)(pre + chunk));
                CHECK(qfifo_write_non_cover(&fifo, src, chunk) == chunk);
                CHECK(qfifo_read(&fifo, actual, chunk) == chunk);
                CHECK(memcmp(actual, src, chunk) == 0);
                rem -= chunk;
            }
            CHECK(qfifo_used(&fifo) == 0);

            /* Fill and drain the ring from this offset. */
            fill_pattern(src, cap, (uint8_t)(pre + 0x31));
            CHECK(qfifo_write_non_cover(&fifo, src, cap) == cap);
            CHECK(qfifo_used(&fifo) == cap);
            CHECK(qfifo_peek(&fifo, actual, cap) == cap);
            CHECK(memcmp(actual, src, cap) == 0);
            CHECK(qfifo_read(&fifo, actual, cap) == cap);
            CHECK(memcmp(actual, src, cap) == 0);
            CHECK(qfifo_used(&fifo) == 0);

            /* Cover write across the physical wrap boundary. */
            fill_pattern(expected, cap, (uint8_t)(pre + 0x77));
            CHECK(qfifo_write_non_cover(&fifo, expected, cap) == cap);
            size_t k = (cap > 1) ? (cap / 2) : 1;
            fill_pattern(src, k, (uint8_t)(pre + 0x99));
            CHECK(qfifo_write(&fifo, src, k) == k);
            if(k < cap) {
                memmove(expected, expected + k, cap - k);
                memcpy(expected + (cap - k), src, k);
            } else {
                memcpy(expected, src, cap);
            }
            memset(actual, 0, sizeof(actual));
            CHECK(qfifo_read(&fifo, actual, cap) == cap);
            for(size_t i = 0; i < cap; i++) {
                if(actual[i] != expected[i]) {
                    report_mismatch("wrap cover", cap, i, expected[i], actual[i]);
                }
            }
            CHECK(memcmp(actual, expected, cap) == 0);
        }
    }
}

static void test_peek_does_not_consume_and_clamps(void)
{
    QFifo fifo;
    uint8_t storage[8];
    uint8_t data[8] = {'a', 'b', 'c', 'd', 'e', 0, 0, 0};
    uint8_t out[16];

    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);
    CHECK(qfifo_write_non_cover(&fifo, data, 5) == 5);

    memset(out, 0, sizeof(out));
    CHECK(qfifo_peek(&fifo, out, 3) == 3);
    CHECK(memcmp(out, "abc", 3) == 0);
    CHECK(qfifo_used(&fifo) == 5);

    memset(out, 0, sizeof(out));
    CHECK(qfifo_peek(&fifo, out, 100) == 5);
    CHECK(memcmp(out, "abcde", 5) == 0);
    CHECK(qfifo_used(&fifo) == 5);
    CHECK(qfifo_available(&fifo) == 3);

    CHECK(qfifo_read(&fifo, out, 2) == 2);
    CHECK(memcmp(out, "ab", 2) == 0);
    CHECK(qfifo_used(&fifo) == 3);

    memset(out, 0, sizeof(out));
    CHECK(qfifo_peek(&fifo, out, 100) == 3);
    CHECK(memcmp(out, "cde", 3) == 0);

    memset(out, 0, sizeof(out));
    CHECK(qfifo_read(&fifo, out, 100) == 3);
    CHECK(memcmp(out, "cde", 3) == 0);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 8);
}

/* --------------------------------------------------------------------------
 * Reset and peak usage tracking
 * -------------------------------------------------------------------------- */

static void test_reset_and_max_used(void)
{
    QFifo fifo;
    uint8_t storage[8];
    uint8_t src[32];
    uint8_t out[32];

    fill_pattern(src, sizeof(src), 0x5A);
    CHECK(qfifo_init(&fifo, storage, sizeof(storage), NULL) == 0);

    CHECK(qfifo_max_used(&fifo) == 0);
    CHECK(qfifo_write_non_cover(&fifo, src, 3) == 3);
    CHECK(qfifo_max_used(&fifo) == 3);
    CHECK(qfifo_read(&fifo, out, 1) == 1);
    CHECK(qfifo_max_used(&fifo) == 3);
    CHECK(qfifo_write_non_cover(&fifo, src, 4) == 4);
    CHECK(qfifo_used(&fifo) == 6);
    CHECK(qfifo_max_used(&fifo) == 6);

    /* Peek and read must not update peak usage. */
    CHECK(qfifo_peek(&fifo, out, 6) == 6);
    CHECK(qfifo_max_used(&fifo) == 6);
    CHECK(qfifo_read(&fifo, out, 2) == 2);
    CHECK(qfifo_max_used(&fifo) == 6);

    /* Cover write that fills the ring raises the peak to capacity. */
    CHECK(qfifo_write(&fifo, src, 20) == 8);
    CHECK(qfifo_used(&fifo) == 8);
    CHECK(qfifo_max_used(&fifo) == 8);

    /* Reset clears data and peak usage. */
    qfifo_reset(&fifo);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_available(&fifo) == 8);
    CHECK(qfifo_max_used(&fifo) == 0);

    /* Peak tracking restarts after reset. */
    CHECK(qfifo_write_non_cover(&fifo, src, 2) == 2);
    CHECK(qfifo_max_used(&fifo) == 2);
    qfifo_reset(&fifo);
    qfifo_reset(&fifo);
    CHECK(qfifo_used(&fifo) == 0);
    CHECK(qfifo_max_used(&fifo) == 0);

    /* Re-initialization with a different capacity resets the state. */
    CHECK(qfifo_init(&fifo, storage, 4, NULL) == 0);
    CHECK(qfifo_available(&fifo) == 4);
    CHECK(qfifo_max_used(&fifo) == 0);
    CHECK(qfifo_write_non_cover(&fifo, src, 4) == 4);
    CHECK(qfifo_max_used(&fifo) == 4);
}

/* --------------------------------------------------------------------------
 * Lock callback
 * -------------------------------------------------------------------------- */

static int g_lock_depth;
static int g_lock_pairs;
static int g_lock_bad;

static void test_lock_cb(bool lock)
{
    if(lock) {
        if(g_lock_depth != 0) {
            g_lock_bad = 1;
        }
        g_lock_depth++;
    } else {
        if(g_lock_depth != 1) {
            g_lock_bad = 1;
        }
        g_lock_depth--;
        g_lock_pairs++;
    }
}

static void check_lock_state(void)
{
    CHECK(g_lock_depth == 0);
    CHECK(g_lock_bad == 0);
}

static void test_lock_callback_pairing(void)
{
    QFifo fifo;
    QFifo bad;
    uint8_t storage[8];
    uint8_t data[16];
    uint8_t out[16];
    int pairs;

    fill_pattern(data, sizeof(data), 0x33);
    g_lock_depth = 0;
    g_lock_pairs = 0;
    g_lock_bad = 0;

    CHECK(qfifo_init(&fifo, storage, sizeof(storage), test_lock_cb) == 0);
    CHECK(g_lock_pairs == 0);
    check_lock_state();

    /* Invalid requests reject before invoking the lock callback. */
    pairs = g_lock_pairs;
    CHECK(qfifo_write(&fifo, NULL, 4) == 0);
    CHECK(qfifo_write(&fifo, data, 0) == 0);
    CHECK(qfifo_write_non_cover(&fifo, NULL, 4) == 0);
    CHECK(qfifo_write_non_cover(&fifo, data, 0) == 0);
    CHECK(qfifo_read(&fifo, NULL, 4) == 0);
    CHECK(qfifo_read(&fifo, out, 0) == 0);
    CHECK(qfifo_peek(&fifo, NULL, 4) == 0);
    CHECK(qfifo_peek(&fifo, out, 0) == 0);
    CHECK(g_lock_pairs == pairs);
    check_lock_state();

    /* Every valid operation invokes exactly one balanced lock/unlock pair. */
    pairs = g_lock_pairs;
    CHECK(qfifo_write_non_cover(&fifo, data, 3) == 3);
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_write(&fifo, data, 4) == 4);
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_peek(&fifo, out, 2) == 2);
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_read(&fifo, out, 1) == 1);
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    /* Early exits inside locked paths must still unlock. */
    pairs = g_lock_pairs;
    CHECK(qfifo_write_non_cover(&fifo, data, 8) == 2); /* ring now full */
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_write_non_cover(&fifo, data, 1) == 0); /* full */
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    qfifo_reset(&fifo);
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_read(&fifo, out, 4) == 0); /* empty */
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    pairs = g_lock_pairs;
    CHECK(qfifo_peek(&fifo, out, 4) == 0); /* empty */
    CHECK(g_lock_pairs == pairs + 1);
    check_lock_state();

    /* A failed initialization clears the lock; reset must not call it. */
    memset(&bad, 0xA5, sizeof(bad));
    pairs = g_lock_pairs;
    CHECK(qfifo_init(&bad, NULL, sizeof(storage), test_lock_cb) == -1);
    CHECK(g_lock_pairs == pairs);
    check_lock_state();
    qfifo_reset(&bad);
    CHECK(g_lock_pairs == pairs);
    check_lock_state();
}

/* --------------------------------------------------------------------------
 * White-box wrap and corrupted-index repair tests
 * -------------------------------------------------------------------------- */

static void test_non_power_of_two_wrap_boundaries(void)
{
    QFifo fifo;
    uint8_t storage[10];
    uint8_t in_data[16];
    uint8_t out_data[16];
    size_t n;

    CHECK(qfifo_init(&fifo, storage, 10, NULL) == 0);
    CHECK(fifo.limit == 20);

    /* Index wrap during non-cover write and read. */
    fifo.in = 19;
    fifo.out = 15; /* physical out = 5, used = 4 */
    storage[5] = 11;
    storage[6] = 22;
    storage[7] = 33;
    storage[8] = 44;
    CHECK(qfifo_used(&fifo) == 4);
    CHECK(qfifo_available(&fifo) == 6);

    fill_pattern(in_data, 4, 55);
    CHECK(qfifo_write_non_cover(&fifo, in_data, 4) == 4);
    CHECK(fifo.in == 3);
    CHECK(qfifo_used(&fifo) == 8);
    n = qfifo_read(&fifo, out_data, 8);
    CHECK(n == 8);
    CHECK(out_data[0] == 11 && out_data[1] == 22 && out_data[2] == 33 &&
          out_data[3] == 44);
    CHECK(memcmp(out_data + 4, in_data, 4) == 0);
    CHECK(fifo.out == 3);
    CHECK(qfifo_used(&fifo) == 0);

    /* Another wrap position for the read pointer. */
    fifo.in = 18;
    fifo.out = 18;
    CHECK(qfifo_used(&fifo) == 0);
    fill_pattern(in_data, 4, 0x10);
    CHECK(qfifo_write_non_cover(&fifo, in_data, 4) == 4);
    CHECK(fifo.in == 2);
    CHECK(qfifo_used(&fifo) == 4);
    n = qfifo_read(&fifo, out_data, 4);
    CHECK(n == 4);
    CHECK(memcmp(out_data, in_data, 4) == 0);
    CHECK(fifo.out == 2);
    CHECK(qfifo_used(&fifo) == 0);

    /* Cover write wrapping both indices across limit. */
    fifo.in = 19;
    fifo.out = 12; /* used = 7, physical out = 2 */
    for(size_t i = 0; i < 7; i++) {
        storage[2 + i] = (uint8_t)(i + 1);
    }
    fill_pattern(in_data, 5, 101);
    CHECK(qfifo_write(&fifo, in_data, 5) == 5);
    CHECK(fifo.in == 4);
    CHECK(fifo.out == 14);
    CHECK(qfifo_used(&fifo) == 10);
    n = qfifo_read(&fifo, out_data, 10);
    CHECK(n == 10);
    CHECK(out_data[0] == 3 && out_data[1] == 4 && out_data[2] == 5 &&
          out_data[3] == 6 && out_data[4] == 7);
    CHECK(memcmp(out_data + 5, in_data, 5) == 0);
    CHECK(qfifo_used(&fifo) == 0);
}

static void test_corrupted_index_repair(void)
{
    QFifo fifo;
    uint8_t storage[10];
    uint8_t out[16];

    CHECK(qfifo_init(&fifo, storage, 10, NULL) == 0);

    /* Corrupt indices so used_raw > capacity. */
    fifo.in = 18;
    fifo.out = 19; /* used_raw = (20 - 19) + 18 = 19 > 10 */
    CHECK(qfifo_used(&fifo) == 10);
    CHECK(qfifo_available(&fifo) == 0);

    /* Non-cover write repairs out and reports full. */
    CHECK(qfifo_write_non_cover(&fifo, "x", 1) == 0);
    CHECK(fifo.out == 8);
    CHECK(qfifo_used(&fifo) == 10);
    CHECK(qfifo_read(&fifo, out, 10) == 10);
    CHECK(qfifo_used(&fifo) == 0);

    /* Cover write repairs out, treats the ring as full, and overwrites. */
    fifo.in = 18;
    fifo.out = 19;
    CHECK(qfifo_write(&fifo, "AB", 2) == 2);
    CHECK(fifo.out == 10);
    CHECK(fifo.in == 0);
    CHECK(qfifo_used(&fifo) == 10);
    CHECK(qfifo_available(&fifo) == 0);
    CHECK(qfifo_read(&fifo, out, 10) == 10);
    CHECK(qfifo_used(&fifo) == 0);

    /* Read and peek clamp corrupted usage without reading past the ring. */
    fifo.in = 18;
    fifo.out = 19;
    memset(out, 0, sizeof(out));
    CHECK(qfifo_peek(&fifo, out, 100) == 10);
    CHECK(qfifo_used(&fifo) == 10);
    CHECK(qfifo_read(&fifo, out, 100) == 10);
    CHECK(qfifo_used(&fifo) <= 10);
}

/* --------------------------------------------------------------------------
 * Model-based randomized verification
 * -------------------------------------------------------------------------- */

typedef struct {
    uint8_t buf[300];
    size_t cap;
    size_t len;
    size_t max_used;
} Model;

static size_t model_cover_write(Model *m, const uint8_t *data, size_t req)
{
    if(req == 0) {
        return 0;
    }
    size_t wsz = (req < m->cap) ? req : m->cap;
    const uint8_t *src = data + (req - wsz);

    if(wsz == m->cap) {
        memcpy(m->buf, src, m->cap);
        m->len = m->cap;
    } else {
        size_t free_space = m->cap - m->len;
        if(wsz > free_space) {
            size_t drop = wsz - free_space;
            memmove(m->buf, m->buf + drop, m->len - drop);
            m->len -= drop;
        }
        memcpy(m->buf + m->len, src, wsz);
        m->len += wsz;
    }
    if(m->len > m->max_used) {
        m->max_used = m->len;
    }
    return wsz;
}

static size_t model_non_cover_write(Model *m, const uint8_t *data, size_t req)
{
    size_t free_space = m->cap - m->len;
    size_t wsz = (req < free_space) ? req : free_space;
    if(wsz == 0) {
        return 0;
    }
    memcpy(m->buf + m->len, data, wsz);
    m->len += wsz;
    if(m->len > m->max_used) {
        m->max_used = m->len;
    }
    return wsz;
}

static size_t model_read(Model *m, uint8_t *out, size_t req)
{
    size_t n = req < m->len ? req : m->len;
    if(n > 0) {
        memcpy(out, m->buf, n);
        memmove(m->buf, m->buf + n, m->len - n);
        m->len -= n;
    }
    return n;
}

static uint32_t g_rng = 0x9E3779B9u;

static uint32_t next_rng(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static void test_randomized_model(void)
{
    static const size_t caps[] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33,
        64, 100, 127, 128, 255, 256, 300
    };
    const int iterations = 2500;

    QFifo fifo;
    uint8_t storage[300];
    uint8_t data[1024];
    uint8_t out[1024];
    uint8_t expected[1024];

    for(size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++) {
        size_t cap = caps[ci];
        Model model;
        model.cap = cap;
        model.len = 0;
        model.max_used = 0;
        memset(model.buf, 0, sizeof(model.buf));

        CHECK(qfifo_init(&fifo, storage, cap, NULL) == 0);

        for(int it = 0; it < iterations; it++) {
            uint32_t r = next_rng();
            unsigned op = r % 8u;
            size_t req = (r >> 8) % (cap * 2u + 5u);
            uint32_t tag = next_rng();

            /* Regenerate deterministic input only for the bytes in use. */
            for(size_t i = 0; i < req; i++) {
                data[i] = (uint8_t)(tag + i * 37u);
            }

            if(op == 0) {
                size_t got = qfifo_write(&fifo, data, req);
                size_t want = model_cover_write(&model, data, req);
                MODEL_CHECK(got == want,
                            "cap=%zu it=%d op=cover req=%zu got=%zu want=%zu",
                            cap, it, req, got, want);
            } else if(op == 1) {
                size_t got = qfifo_write_non_cover(&fifo, data, req);
                size_t want = model_non_cover_write(&model, data, req);
                MODEL_CHECK(got == want,
                            "cap=%zu it=%d op=noncover req=%zu got=%zu want=%zu",
                            cap, it, req, got, want);
            } else if(op == 2) {
                size_t got = qfifo_read(&fifo, out, req);
                size_t want = model_read(&model, expected, req);
                MODEL_CHECK(got == want,
                            "cap=%zu it=%d op=read req=%zu got=%zu want=%zu",
                            cap, it, req, got, want);
                MODEL_CHECK(got == 0 || memcmp(out, expected, got) == 0,
                            "cap=%zu it=%d op=read data mismatch req=%zu got=%zu",
                            cap, it, req, got);
            } else if(op == 3) {
                size_t got = qfifo_peek(&fifo, out, req);
                size_t want = req < model.len ? req : model.len;
                MODEL_CHECK(got == want,
                            "cap=%zu it=%d op=peek req=%zu got=%zu want=%zu",
                            cap, it, req, got, want);
                MODEL_CHECK(got == 0 || memcmp(out, model.buf, got) == 0,
                            "cap=%zu it=%d op=peek data mismatch req=%zu got=%zu",
                            cap, it, req, got);
            } else if(op == 4) {
                qfifo_reset(&fifo);
                model.len = 0;
                model.max_used = 0;
            }

            MODEL_CHECK(qfifo_used(&fifo) == model.len,
                        "cap=%zu it=%d op=%u used=%zu want=%zu",
                        cap, it, op, qfifo_used(&fifo), model.len);
            MODEL_CHECK(qfifo_available(&fifo) == cap - model.len,
                        "cap=%zu it=%d op=%u avail=%zu want=%zu",
                        cap, it, op, qfifo_available(&fifo), cap - model.len);
            MODEL_CHECK(qfifo_max_used(&fifo) == model.max_used,
                        "cap=%zu it=%d op=%u max_used=%zu want=%zu",
                        cap, it, op, qfifo_max_used(&fifo), model.max_used);
        }
    }
}

/* --------------------------------------------------------------------------
 * Test runner
 * -------------------------------------------------------------------------- */

typedef struct {
    const char *name;
    void (*fn)(void);
} TestCase;

static const TestCase k_tests[] = {
    {"init_invalid_args", test_init_invalid_args},
    {"zero_initialized_fifo", test_zero_initialized_fifo},
    {"zero_length_and_null_requests", test_zero_length_and_null_requests},
    {"write_read_all_capacities", test_write_read_all_capacities},
    {"write_non_cover_semantics", test_write_non_cover_semantics},
    {"cover_write_semantics", test_cover_write_semantics},
    {"cover_write_all_capacities", test_cover_write_all_capacities},
    {"wrap_positions", test_wrap_positions},
    {"peek_does_not_consume_and_clamps", test_peek_does_not_consume_and_clamps},
    {"reset_and_max_used", test_reset_and_max_used},
    {"lock_callback_pairing", test_lock_callback_pairing},
    {"non_power_of_two_wrap_boundaries", test_non_power_of_two_wrap_boundaries},
    {"corrupted_index_repair", test_corrupted_index_repair},
    {"randomized_model", test_randomized_model},
};

int main(void)
{
    size_t count = sizeof(k_tests) / sizeof(k_tests[0]);
    int failed_tests = 0;

    for(size_t i = 0; i < count; i++) {
        int checks_before = g_checks;
        int failures_before = g_failures;

        k_tests[i].fn();

        if(g_failures == failures_before) {
            printf("[PASS] %-36s (%d checks)\n", k_tests[i].name,
                   g_checks - checks_before);
        } else {
            failed_tests++;
            printf("[FAIL] %-36s (%d failures in %d checks)\n", k_tests[i].name,
                   g_failures - failures_before, g_checks - checks_before);
        }
    }

    printf("\n%zu tests run, %d checks, %d failed test(s), %d total failures\n",
           count, g_checks, failed_tests, g_failures);
    return failed_tests ? 1 : 0;
}
