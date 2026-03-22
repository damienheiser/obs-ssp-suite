/*
 * obs-ssp-output.h — OBS SSP Output Plugin
 *
 * Sends encoded video/audio from OBS Studio to SSP receivers
 * over the network using the SSP (Simple Stream Protocol).
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef OBS_SSP_OUTPUT_H
#define OBS_SSP_OUTPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <obs.h>
#include <ssp/ssp.h>
#include <ssp/ssp_server.h>

#ifdef __cplusplus
}
#endif

#define SSP_OUTPUT_LOG(level, msg, ...) \
	blog(level, "[obs-ssp-output] " msg, ##__VA_ARGS__)

#define SSP_OUTPUT_ID         "ssp_output"
#define SSP_OUTPUT_DEFAULT_PORT       9999
#define SSP_OUTPUT_DEFAULT_MAX_CLIENTS 4
#define SSP_OUTPUT_DEFAULT_DEVICE_NAME "OBS SSP Output"

struct ssp_output_data {
	obs_output_t *output;
	ssp_server_t *server;
	ssp_metadata_t metadata;
	bool metadata_sent;
	bool started;
	uint64_t total_bytes;
	uint32_t frame_number;
};

extern struct obs_output_info ssp_output_info;

#endif /* OBS_SSP_OUTPUT_H */
