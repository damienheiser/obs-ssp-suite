/*
 * ssp_ringbuf.h — Fixed-slot ring buffer for zero-copy packet reception
 *
 * Eliminates per-packet malloc/free by pre-allocating a fixed number of
 * equally-sized slots. Slots are acquired by the producer (network recv)
 * and released by the consumer (frame callback user) via atomic refcount.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef SSP_RINGBUF_H
#define SSP_RINGBUF_H

#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ssp_ringbuf ssp_ringbuf_t;

/**
 * Create a ring buffer with `slot_count` slots, each `slot_size` bytes.
 * slot_count must be a power of 2.
 * Returns NULL on failure.
 */
ssp_ringbuf_t *ssp_ringbuf_create(size_t slot_size, uint32_t slot_count);

/**
 * Acquire a free slot for writing.
 * Returns pointer to the slot's data area, or NULL if all slots are in use.
 * The slot index is written to *out_slot_idx.
 */
uint8_t *ssp_ringbuf_acquire(ssp_ringbuf_t *rb, uint32_t *out_slot_idx);

/**
 * Release a slot back to the pool after the consumer is done.
 */
void ssp_ringbuf_release(ssp_ringbuf_t *rb, uint32_t slot_idx);

/**
 * Get a pointer to a slot's data area by index.
 */
uint8_t *ssp_ringbuf_slot_ptr(ssp_ringbuf_t *rb, uint32_t slot_idx);

/**
 * Destroy the ring buffer and free all memory.
 */
void ssp_ringbuf_destroy(ssp_ringbuf_t *rb);

#ifdef __cplusplus
}
#endif

#endif /* SSP_RINGBUF_H */
