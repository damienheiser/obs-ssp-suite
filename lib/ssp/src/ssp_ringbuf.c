/*
 * ssp_ringbuf.c — Fixed-slot ring buffer implementation
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#include "ssp/ssp_ringbuf.h"

struct ssp_ringbuf {
	uint8_t         *data;       /* contiguous allocation for all slots */
	_Atomic uint32_t *refcounts; /* per-slot atomic refcount: 0=free, 1=in-use */
	size_t           slot_size;
	uint32_t         slot_count;
	uint32_t         mask;       /* slot_count - 1 for fast modulo */
	uint32_t         scan_pos;   /* hint for next free slot search */
};

ssp_ringbuf_t *ssp_ringbuf_create(size_t slot_size, uint32_t slot_count)
{
	/* slot_count must be power of 2 */
	if (slot_count == 0 || (slot_count & (slot_count - 1)) != 0)
		return NULL;
	if (slot_size == 0)
		return NULL;

	ssp_ringbuf_t *rb = (ssp_ringbuf_t *)calloc(1, sizeof(*rb));
	if (!rb)
		return NULL;

	rb->data = (uint8_t *)malloc(slot_size * slot_count);
	if (!rb->data) {
		free(rb);
		return NULL;
	}

	rb->refcounts = (_Atomic uint32_t *)calloc(slot_count,
	                                           sizeof(_Atomic uint32_t));
	if (!rb->refcounts) {
		free(rb->data);
		free(rb);
		return NULL;
	}

	rb->slot_size  = slot_size;
	rb->slot_count = slot_count;
	rb->mask       = slot_count - 1;
	rb->scan_pos   = 0;

	return rb;
}

uint8_t *ssp_ringbuf_acquire(ssp_ringbuf_t *rb, uint32_t *out_slot_idx)
{
	if (!rb || !out_slot_idx)
		return NULL;

	/* Scan from hint position looking for a free slot */
	for (uint32_t i = 0; i < rb->slot_count; i++) {
		uint32_t idx = (rb->scan_pos + i) & rb->mask;
		uint32_t expected = 0;
		if (atomic_compare_exchange_strong_explicit(
			    &rb->refcounts[idx], &expected, 1,
			    memory_order_acquire, memory_order_relaxed)) {
			rb->scan_pos = (idx + 1) & rb->mask;
			*out_slot_idx = idx;
			return rb->data + (size_t)idx * rb->slot_size;
		}
	}

	return NULL; /* all slots in use */
}

void ssp_ringbuf_release(ssp_ringbuf_t *rb, uint32_t slot_idx)
{
	if (!rb || slot_idx >= rb->slot_count)
		return;

	atomic_store_explicit(&rb->refcounts[slot_idx], 0, memory_order_release);
}

uint8_t *ssp_ringbuf_slot_ptr(ssp_ringbuf_t *rb, uint32_t slot_idx)
{
	if (!rb || slot_idx >= rb->slot_count)
		return NULL;

	return rb->data + (size_t)slot_idx * rb->slot_size;
}

void ssp_ringbuf_destroy(ssp_ringbuf_t *rb)
{
	if (!rb)
		return;

	free(rb->refcounts);
	free(rb->data);
	free(rb);
}
