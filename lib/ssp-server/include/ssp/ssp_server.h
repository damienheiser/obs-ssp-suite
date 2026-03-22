/*
 * ssp_server.h — Public API for the SSP (Simple Stream Protocol) server
 *
 * Sends video/audio/metadata to SSP clients (e.g. Z CAM firmware receivers).
 * Wire-compatible with the SSP client library and Z CAM cameras.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef SSP_SSP_SERVER_H
#define SSP_SSP_SERVER_H

#include <stdint.h>
#include <stddef.h>
#include <ssp/ssp.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ssp_server ssp_server_t;

typedef struct {
	unsigned int port;                 /* TCP listen port (default SSP_DEFAULT_PORT) */
	const char  *device_name;          /* Announced in INIT packet (max 127 chars) */
	uint32_t     max_clients;          /* Max simultaneous receivers (0 = unlimited up to 64) */
	uint32_t     heartbeat_timeout_ms; /* Drop client after no heartbeat (default 10000) */
} ssp_server_config_t;

typedef struct {
	void (*on_client_connected)(uint32_t client_id, void *userdata);
	void (*on_client_disconnected)(uint32_t client_id, void *userdata);
	void (*on_stream_requested)(uint32_t client_id, uint32_t stream_style,
	                            void *userdata);
	void *userdata;
} ssp_server_callbacks_t;

/* Lifecycle */
ssp_server_t *ssp_server_create(const ssp_server_config_t *config);
void          ssp_server_destroy(ssp_server_t *server);
int           ssp_server_set_callbacks(ssp_server_t *server,
                                       const ssp_server_callbacks_t *cb);

/**
 * Start listening for SSP clients (spawns accept thread).
 * Returns 0 on success, -1 on failure.
 */
int  ssp_server_start(ssp_server_t *server);

/**
 * Stop listening and disconnect all clients.
 */
void ssp_server_stop(ssp_server_t *server);

/**
 * Push data to all connected clients that have requested a stream.
 * Thread-safe; can be called from any thread.
 * Returns number of clients successfully sent to.
 */
int ssp_server_push_metadata(ssp_server_t *server, const ssp_metadata_t *meta);
int ssp_server_push_video(ssp_server_t *server, const ssp_video_frame_t *frame);
int ssp_server_push_audio(ssp_server_t *server, const ssp_audio_frame_t *frame);

/** Query number of currently connected clients. */
uint32_t ssp_server_client_count(const ssp_server_t *server);

#ifdef __cplusplus
}
#endif

#endif /* SSP_SSP_SERVER_H */
