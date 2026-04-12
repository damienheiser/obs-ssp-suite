/*
 * ssp_spsc_queue.c — Lock-free SPSC queue implementation
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdlib.h>
#include <string.h>
#include <stdalign.h>
#include <stdatomic.h>

#include "ssp/ssp_spsc_queue.h"

#define SSP_CACHE_LINE 64

struct ssp_spsc {
	/* Producer index — isolated on its own cache line */
	alignas(SSP_CACHE_LINE) _Atomic uint32_t write_idx;
	char pad_w[SSP_CACHE_LINE - sizeof(_Atomic uint32_t)];

	/* Consumer index — isolated on its own cache line */
	alignas(SSP_CACHE_LINE) _Atomic uint32_t read_idx;
	char pad_r[SSP_CACHE_LINE - sizeof(_Atomic uint32_t)];

	/* Immutable after creation */
	uint32_t         capacity;
	uint32_t         mask;
	ssp_spsc_entry_t *entries;
};

ssp_spsc_t *ssp_spsc_create(uint32_t capacity)
{
	/* capacity must be power of 2 */
	if (capacity == 0 || (capacity & (capacity - 1)) != 0)
		return NULL;

	ssp_spsc_t *q = (ssp_spsc_t *)calloc(1, sizeof(*q));
	if (!q)
		return NULL;

	q->entries = (ssp_spsc_entry_t *)calloc(capacity, sizeof(ssp_spsc_entry_t));
	if (!q->entries) {
		free(q);
		return NULL;
	}

	q->capacity = capacity;
	q->mask     = capacity - 1;
	atomic_init(&q->write_idx, 0);
	atomic_init(&q->read_idx, 0);

	return q;
}

bool ssp_spsc_push(ssp_spsc_t *q, const ssp_spsc_entry_t *entry)
{
	if (!q || !entry)
		return false;

	uint32_t w = atomic_load_explicit(&q->write_idx, memory_order_relaxed);
	uint32_t r = atomic_load_explicit(&q->read_idx, memory_order_acquire);

	/* Full when write is one full lap ahead of read */
	if (w - r >= q->capacity)
		return false;

	q->entries[w & q->mask] = *entry;

	atomic_store_explicit(&q->write_idx, w + 1, memory_order_release);
	return true;
}

bool ssp_spsc_pop(ssp_spsc_t *q, ssp_spsc_entry_t *entry)
{
	if (!q || !entry)
		return false;

	uint32_t r = atomic_load_explicit(&q->read_idx, memory_order_relaxed);
	uint32_t w = atomic_load_explicit(&q->write_idx, memory_order_acquire);

	if (r == w)
		return false; /* empty */

	*entry = q->entries[r & q->mask];

	atomic_store_explicit(&q->read_idx, r + 1, memory_order_release);
	return true;
}

void ssp_spsc_destroy(ssp_spsc_t *q)
{
	if (!q)
		return;

	free(q->entries);
	free(q);
}
