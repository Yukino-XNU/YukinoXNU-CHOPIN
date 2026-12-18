/* SPDX-License-Identifier: MIT */
/*
 * Platform-independent PearlAudio.driver logic, host-tested by
 * build/tests/pearl_audio_hal_test.c:
 *  - float -> s16 conversion (clamped, rounded),
 *  - a single-producer/single-consumer frame ring between the HAL IO thread
 *    (producer, must never block) and the /dev/redwood-audio writer thread,
 *  - the zero-timestamp clock of a free-running 48 kHz device.
 */
#pragma once
#include <stdatomic.h>
#include <stdint.h>

#define PEARL_HAL_RATE 48000U
#define PEARL_HAL_CHANNELS 2U
#define PEARL_HAL_RING_FRAMES 8192U /* 170 ms; power of two */
#define PEARL_HAL_PERIOD_FRAMES 16384U /* zero-timestamp period */

_Static_assert((PEARL_HAL_RING_FRAMES & (PEARL_HAL_RING_FRAMES - 1U)) == 0,
               "ring size must be a power of two");

static inline int16_t pearl_hal_s16(float v)
{
    if (!(v == v)) /* NaN */
        return 0;
    if (v >= 1.0f)
        return 32767;
    if (v <= -1.0f)
        return -32768;
    float s = v * 32767.0f;
    return (int16_t)(s < 0.0f ? s - 0.5f : s + 0.5f);
}

struct pearl_hal_ring {
    _Atomic uint32_t head; /* frames written by the producer */
    _Atomic uint32_t tail; /* frames consumed by the writer */
    _Atomic uint32_t dropped;
    int16_t pcm[PEARL_HAL_RING_FRAMES * PEARL_HAL_CHANNELS];
};

static inline void pearl_hal_ring_reset(struct pearl_hal_ring *r)
{
    atomic_store_explicit(&r->head, 0, memory_order_relaxed);
    atomic_store_explicit(&r->tail, 0, memory_order_relaxed);
    atomic_store_explicit(&r->dropped, 0, memory_order_relaxed);
}

/* Producer: converts `frames` interleaved float stereo frames. Frames that do
 * not fit are dropped (counted), never waited for. Returns frames stored. */
static inline uint32_t pearl_hal_ring_push(struct pearl_hal_ring *r,
                                           const float *in, uint32_t frames)
{
    uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t space = PEARL_HAL_RING_FRAMES - (head - tail);
    uint32_t n = frames < space ? frames : space;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t at = ((head + i) & (PEARL_HAL_RING_FRAMES - 1U)) * PEARL_HAL_CHANNELS;
        r->pcm[at] = pearl_hal_s16(in[2U * i]);
        r->pcm[at + 1U] = pearl_hal_s16(in[2U * i + 1U]);
    }
    atomic_store_explicit(&r->head, head + n, memory_order_release);
    if (n < frames)
        atomic_fetch_add_explicit(&r->dropped, frames - n, memory_order_relaxed);
    return n;
}

/* Consumer: copies up to `max` frames (contiguous in `out`). Returns frames. */
static inline uint32_t pearl_hal_ring_pop(struct pearl_hal_ring *r, int16_t *out,
                                          uint32_t max)
{
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t n = head - tail;
    if (n > max)
        n = max;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t at = ((tail + i) & (PEARL_HAL_RING_FRAMES - 1U)) * PEARL_HAL_CHANNELS;
        out[2U * i] = r->pcm[at];
        out[2U * i + 1U] = r->pcm[at + 1U];
    }
    atomic_store_explicit(&r->tail, tail + n, memory_order_release);
    return n;
}

/* Free-running device clock (the NullAudio scheme): one zero timestamp per
 * PEARL_HAL_PERIOD_FRAMES. `ticks_per_period` is host ticks per period. */
struct pearl_hal_clock {
    uint64_t anchor;  /* host time at StartIO */
    uint64_t periods; /* zero timestamps handed out so far */
    double ticks_per_period;
};

static inline void pearl_hal_clock_zero(struct pearl_hal_clock *c, uint64_t now,
                                        double *sample_time, uint64_t *host_time)
{
    double next = (double)c->anchor + (double)(c->periods + 1U) * c->ticks_per_period;
    if (next <= (double)now)
        c->periods++;
    *sample_time = (double)c->periods * (double)PEARL_HAL_PERIOD_FRAMES;
    *host_time = c->anchor + (uint64_t)((double)c->periods * c->ticks_per_period);
}
