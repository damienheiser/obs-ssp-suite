/*
 * ssp_spsc_queue.h — Lock-free single-producer single-consumer queue
 *
 * Used for handoff of frame descriptors from the network thread to
 * the consumer thread. Cache-line aligned indices prevent false sharing.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef SSP_SPSC_QUEUE_H
#define SSP_SPSC_QUEUE_H

#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Entry stored in the SPSC queue */
typedef struct ssp_spsc_entry {
	uint64_t pts;
	uint32_t frame_type;    /* SSP_FRAME_TYPE_IDR or SSP_FRAME_TYPE_P */
	uint32_t frame_number;
	uint32_t data_len;
	uint32_t ringbuf_slot;  /* index into ring buffer */
} ssp_spsc_entry_t;

typedef struct ssp_spsc ssp_spsc_t;

/**
 * Create a SPSC queue with the given capacity.
 * Capacity must be a power of 2.
 * Returns NULL on failure.
 */
ssp_spsc_t *ssp_spsc_create(uint32_t capacity);

/**
 * Push an entry (producer side).
 * Returns false if the queue is full.
 */
bool ssp_spsc_push(ssp_spsc_t *q, const ssp_spsc_entry_t *entry);

/**
 * Pop an entry (consumer side).
 * Returns false if the queue is empty.
 */
bool ssp_spsc_pop(ssp_spsc_t *q, ssp_spsc_entry_t *entry);

/**
 * Destroy the queue and free all memory.
 */
void ssp_spsc_destroy(ssp_spsc_t *q);

#ifdef __cplusplus
}
#endif

#endif /* SSP_SPSC_QUEUE_H */
