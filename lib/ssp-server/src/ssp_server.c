/*
 * ssp_server.c — SSP (Simple Stream Protocol) server library
 *
 * Accepts SSP client connections and pushes video/audio/metadata frames.
 * Wire-compatible with Z CAM firmware SSP receivers.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Required before any includes for pthread_rwlock_t on some platforms */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>

#include "ssp/ssp_server.h"

/*
 * We include ssp_platform.h from the sibling ssp library for socket
 * abstractions.  The CMake target adds the correct include paths.
 */
#include "ssp_platform.h"

#include <openssl/evp.h>
#include <openssl/rand.h>

/* ═══════════════════════════════════════════════════════════════════════════
 * Internal logging
 * ═══════════════════════════════════════════════════════════════════════════ */

#ifndef SSP_LOG_FILE
#define SSP_LOG_FILE stderr
#endif

#define ssp_log(...) \
	do { \
		fprintf(SSP_LOG_FILE, "[ssp-server] %s:%d ", \
		        __FILE__, __LINE__); \
		fprintf(SSP_LOG_FILE, __VA_ARGS__); \
		fprintf(SSP_LOG_FILE, "\n"); \
	} while (0)

/* ═══════════════════════════════════════════════════════════════════════════
 * Wire Protocol Constants
 * ═══════════════════════════════════════════════════════════════════════════ */

#define SSP_PKT_INIT           0x64
#define SSP_PKT_METADATA       0x6E
#define SSP_PKT_VIDEO          0x6F
#define SSP_PKT_AUDIO          0x70
#define SSP_PKT_HANDSHAKE      0xC8
#define SSP_PKT_STREAM_START   0xCA
#define SSP_PKT_OK             0x01
#define SSP_PKT_ERROR          0x02
#define SSP_PKT_HEARTBEAT      0xCB

#define SSP_MAX_CLIENTS        64
#define SSP_CHALLENGE_LEN      20
#define SSP_AUTH_TOKEN_LEN     20
#define SSP_HANDSHAKE_RAW_LEN  44
#define SSP_INIT_PKT_LEN       63
#define SSP_METADATA_PKT_LEN   77

#define DEFAULT_HEARTBEAT_TIMEOUT_MS 10000
#define CLIENT_POLL_INTERVAL_MS      1000
#define SEND_TIMEOUT_SEC             2

/* Authentication constants (from libssp-py reverse engineering) */
static const char SSP_USERNAME[] = "zcam-live-user";

/* Pre-computed: SHA1("zcam-live-password") */
static const uint8_t PASSWORD_HASH[20] = {
	0x41, 0x67, 0x7f, 0x4a, 0x21, 0x55, 0xc6, 0x05,
	0x61, 0xed, 0xe4, 0xa1, 0x68, 0x42, 0xd0, 0x1a,
	0xd1, 0x0e, 0x73, 0xf5
};

/* Pre-computed: SHA1(SHA1("zcam-live-password")) */
static const uint8_t PASSWORD_HASH_HASH[20] = {
	0x0d, 0xc5, 0x27, 0x59, 0x89, 0x82, 0xf9, 0x5b,
	0x58, 0x1e, 0x61, 0x64, 0xd3, 0xe3, 0x7b, 0x65,
	0x69, 0x52, 0x1e, 0xef
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Byte Helpers
 * ═══════════════════════════════════════════════════════════════════════════ */

static inline uint16_t read_be16(const uint8_t *p)
{
	return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static inline uint32_t read_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline uint64_t read_be64(const uint8_t *p)
{
	return ((uint64_t)read_be32(p) << 32) | read_be32(p + 4);
}

static inline void write_be16(uint8_t *p, uint16_t v)
{
	p[0] = (v >> 8) & 0xFF;
	p[1] = v & 0xFF;
}

static inline void write_be32(uint8_t *p, uint32_t v)
{
	p[0] = (v >> 24) & 0xFF;
	p[1] = (v >> 16) & 0xFF;
	p[2] = (v >> 8)  & 0xFF;
	p[3] = v & 0xFF;
}

static inline void write_be64(uint8_t *p, uint64_t v)
{
	write_be32(p, (uint32_t)(v >> 32));
	write_be32(p + 4, (uint32_t)(v & 0xFFFFFFFF));
}

/* Swap endianness in 4-byte groups (from libssp-py auth algorithm) */
static void swap_endian_4(uint8_t *buf, size_t len)
{
	for (size_t i = 0; i + 3 < len; i += 4) {
		uint8_t t;
		t = buf[i]; buf[i] = buf[i+3]; buf[i+3] = t;
		t = buf[i+1]; buf[i+1] = buf[i+2]; buf[i+2] = t;
	}
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Per-Client State
 * ═══════════════════════════════════════════════════════════════════════════ */

typedef struct ssp_server_client {
	ssp_socket_t     sock;
	pthread_t        thread;
	uint32_t         client_id;
	uint32_t         stream_style;
	volatile bool    active;        /* slot is in use */
	volatile bool    streaming;     /* client has sent STREAM_START */
	volatile bool    stopping;      /* being disconnected */
	int64_t          last_heartbeat;
	struct ssp_server *server;      /* back-pointer */
} ssp_server_client_t;

/* ═══════════════════════════════════════════════════════════════════════════
 * Server State
 * ═══════════════════════════════════════════════════════════════════════════ */

struct ssp_server {
	/* Configuration */
	unsigned int         port;
	char                 device_name[128];
	uint32_t             max_clients;
	uint32_t             heartbeat_timeout_ms;

	/* Callbacks */
	ssp_server_callbacks_t callbacks;

	/* Listener */
	ssp_socket_t         listen_sock;
	pthread_t            accept_thread;
	volatile bool        running;

	/* Client slots */
	ssp_server_client_t  clients[SSP_MAX_CLIENTS];
	pthread_rwlock_t     clients_lock;
	uint32_t             next_client_id;
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Network I/O (socket-level, no ssp_client_t dependency)
 * ═══════════════════════════════════════════════════════════════════════════ */

static int sock_recv_exact(ssp_socket_t sock, void *buf, size_t n)
{
	uint8_t *p = (uint8_t *)buf;
	size_t remaining = n;

	while (remaining > 0) {
		ssize_t r = recv(sock, (char *)p, remaining, 0);
		if (r <= 0) {
			if (r == 0)
				return -1; /* peer closed */
			if (ssp_errno_intr())
				continue;
			return -1;
		}
		p += r;
		remaining -= (size_t)r;
	}
	return 0;
}

static int sock_send_exact(ssp_socket_t sock, const void *buf, size_t n)
{
	const uint8_t *p = (const uint8_t *)buf;
	size_t remaining = n;

	while (remaining > 0) {
		ssize_t w = send(sock, (const char *)p, remaining,
		                 SSP_MSG_NOSIGNAL);
		if (w <= 0) {
			if (w < 0 && ssp_errno_intr())
				continue;
			return -1;
		}
		p += w;
		remaining -= (size_t)w;
	}
	return 0;
}

/**
 * Send a length-prefixed SSP packet: [4-byte BE32 length][payload]
 */
static int sock_send_packet(ssp_socket_t sock, const void *data, uint32_t len)
{
	uint8_t len_buf[4];
	write_be32(len_buf, len);
	if (sock_send_exact(sock, len_buf, 4) < 0)
		return -1;
	if (len > 0 && sock_send_exact(sock, data, len) < 0)
		return -1;
	return 0;
}

/**
 * Receive a length-prefixed SSP packet. Caller must free returned buffer.
 */
static uint8_t *sock_recv_packet(ssp_socket_t sock, uint32_t *out_len)
{
	uint8_t len_buf[4];
	if (sock_recv_exact(sock, len_buf, 4) < 0)
		return NULL;

	uint32_t pkt_len = read_be32(len_buf);
	if (pkt_len == 0 || pkt_len > SSP_RECV_BUF_SIZE) {
		ssp_log("invalid packet length: %u", pkt_len);
		return NULL;
	}

	uint8_t *data = (uint8_t *)malloc(pkt_len);
	if (!data)
		return NULL;

	if (sock_recv_exact(sock, data, pkt_len) < 0) {
		free(data);
		return NULL;
	}

	*out_len = pkt_len;
	return data;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Authentication
 *
 * Server side: generate challenge, compute expected token, compare.
 * token = SHA1(password) XOR swap_endian(SHA1(challenge || SHA1(SHA1(password))))
 * ═══════════════════════════════════════════════════════════════════════════ */

static void compute_auth_token(const uint8_t *challenge, size_t challenge_len,
                               uint8_t *token_out)
{
	uint8_t digest[20];
	unsigned int digest_len = 0;

	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	EVP_DigestInit_ex(ctx, EVP_sha1(), NULL);
	EVP_DigestUpdate(ctx, challenge, challenge_len);
	EVP_DigestUpdate(ctx, PASSWORD_HASH_HASH, sizeof(PASSWORD_HASH_HASH));
	EVP_DigestFinal_ex(ctx, digest, &digest_len);
	EVP_MD_CTX_free(ctx);

	swap_endian_4(digest, 20);

	for (int i = 0; i < 20; i++)
		token_out[i] = PASSWORD_HASH[i] ^ digest[i];
}

/* ═══════════════════════════════════════════════════════════════════════════
 * INIT Packet Construction (Server -> Client)
 *
 * Offset  Size  Description
 * 0       1     Type (0x64)
 * 1-7     7     Version/flags
 * 8       var   Device name (null-terminated)
 * 43      20    Challenge bytes
 * Total: 63 bytes (typical)
 * ═══════════════════════════════════════════════════════════════════════════ */

static int send_init_packet(ssp_socket_t sock, const char *device_name,
                            uint8_t *challenge_out)
{
	uint8_t pkt[SSP_INIT_PKT_LEN];
	memset(pkt, 0, sizeof(pkt));

	/* Type */
	pkt[0] = SSP_PKT_INIT;

	/* Version/flags: matches Z CAM firmware pattern */
	pkt[1] = 0x00;
	pkt[2] = 0x01;
	pkt[3] = 0x00;
	pkt[4] = 0x00;
	pkt[5] = 0x00;
	pkt[6] = 0x00;
	pkt[7] = 0x00;

	/* Device name at offset 8, null-terminated, max 34 bytes to not
	 * overflow into challenge at offset 43 */
	size_t name_len = strlen(device_name);
	if (name_len > 34)
		name_len = 34;
	memcpy(pkt + 8, device_name, name_len);
	/* Already zeroed, so null terminator is implicit */

	/* Random challenge at offset 43, 20 bytes */
	if (RAND_bytes(pkt + 43, SSP_CHALLENGE_LEN) != 1) {
		ssp_log("RAND_bytes failed for challenge generation");
		return -1;
	}
	memcpy(challenge_out, pkt + 43, SSP_CHALLENGE_LEN);

	return sock_send_packet(sock, pkt, SSP_INIT_PKT_LEN);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Handshake Validation (receive client handshake, verify auth)
 *
 * Client sends 44 bytes raw (NOT length-prefixed):
 * Offset  Size  Description
 * 0-1     2     Padding (0x00 0x00)
 * 2-3     2     Payload length (0x00 0x28 = 40)
 * 4       1     Type (0xC8)
 * 5-6     2     Flags (0x00 0x00)
 * 7-21    15    Username "zcam-live-user\0"
 * 22-23   2     Token length (0x00 0x14 = 20)
 * 24-43   20    Auth token
 * ═══════════════════════════════════════════════════════════════════════════ */

static int recv_and_validate_handshake(ssp_socket_t sock,
                                       const uint8_t *challenge)
{
	uint8_t hs[SSP_HANDSHAKE_RAW_LEN];

	/* Client sends handshake NOT length-prefixed, raw 44 bytes */
	if (sock_recv_exact(sock, hs, SSP_HANDSHAKE_RAW_LEN) < 0) {
		ssp_log("failed to receive handshake from client");
		return -1;
	}

	/* Validate type byte */
	if (hs[4] != SSP_PKT_HANDSHAKE) {
		ssp_log("expected HANDSHAKE (0x%02x), got 0x%02x",
		        SSP_PKT_HANDSHAKE, hs[4]);
		return -1;
	}

	/* Validate username */
	if (memcmp(hs + 7, SSP_USERNAME, strlen(SSP_USERNAME)) != 0) {
		ssp_log("handshake: invalid username");
		return -1;
	}

	/* Extract token length */
	uint16_t token_len = read_be16(hs + 22);
	if (token_len != SSP_AUTH_TOKEN_LEN) {
		ssp_log("handshake: unexpected token length %u", token_len);
		return -1;
	}

	/* Compute expected token and compare */
	uint8_t expected_token[SSP_AUTH_TOKEN_LEN];
	compute_auth_token(challenge, SSP_CHALLENGE_LEN, expected_token);

	if (memcmp(hs + 24, expected_token, SSP_AUTH_TOKEN_LEN) != 0) {
		ssp_log("handshake: auth token mismatch");
		return -1;
	}

	return 0;
}

/**
 * Send handshake response: OK (0x01) or ERROR (0x02)
 */
static int send_handshake_response(ssp_socket_t sock, bool ok)
{
	uint8_t resp[1] = { ok ? SSP_PKT_OK : SSP_PKT_ERROR };
	return sock_send_packet(sock, resp, 1);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * STREAM_START Reception
 *
 * Length-prefixed, 9-byte payload:
 * Offset  Size  Description
 * 0       1     Type (0xCA)
 * 1-4     4     Stream style (BE32)
 * 5-8     4     Reserved
 * ═══════════════════════════════════════════════════════════════════════════ */

static int recv_stream_start(ssp_socket_t sock, uint32_t *stream_style_out)
{
	uint32_t pkt_len;
	uint8_t *pkt = sock_recv_packet(sock, &pkt_len);
	if (!pkt) {
		ssp_log("failed to receive STREAM_START");
		return -1;
	}

	if (pkt_len < 5 || pkt[0] != SSP_PKT_STREAM_START) {
		ssp_log("expected STREAM_START (0x%02x), got 0x%02x len=%u",
		        SSP_PKT_STREAM_START, pkt[0], pkt_len);
		free(pkt);
		return -1;
	}

	*stream_style_out = read_be32(pkt + 1);
	free(pkt);
	return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Wire Format Construction for Push
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Build metadata wire packet (0x6E).
 * Returns malloc'd buffer; caller frees. Sets *out_len.
 */
static uint8_t *build_metadata_packet(const ssp_metadata_t *meta,
                                      uint32_t *out_len)
{
	*out_len = SSP_METADATA_PKT_LEN;
	uint8_t *pkt = (uint8_t *)calloc(1, SSP_METADATA_PKT_LEN);
	if (!pkt)
		return NULL;

	pkt[0] = SSP_PKT_METADATA;

	/* Version/flags */
	pkt[1] = 0x00;
	pkt[2] = 0x01;
	pkt[3] = 0x00;
	pkt[4] = 0x00;

	/* Field count: 17 */
	write_be32(pkt + 5, 17);

	/* 17 BE32 fields starting at offset 9 */
	size_t off = 9;
	write_be32(pkt + off, meta->video.timescale);  off += 4; /* 0 */
	write_be32(pkt + off, meta->video.unit);        off += 4; /* 1 */
	write_be32(pkt + off, meta->video.width);       off += 4; /* 2 */
	write_be32(pkt + off, meta->video.height);      off += 4; /* 3 */
	write_be32(pkt + off, meta->video.gop);         off += 4; /* 4 */
	write_be32(pkt + off, 0);                       off += 4; /* 5 reserved */
	write_be32(pkt + off, meta->audio.sample_rate); off += 4; /* 6 */
	write_be32(pkt + off, meta->audio.unit);        off += 4; /* 7 */
	write_be32(pkt + off, meta->audio.timescale);   off += 4; /* 8 */
	write_be32(pkt + off, meta->audio.sample_size); off += 4; /* 9 */
	write_be32(pkt + off, meta->audio.channel);     off += 4; /* 10 */
	write_be32(pkt + off, meta->audio.bitrate);     off += 4; /* 11 */
	write_be32(pkt + off, (uint32_t)meta->base.pts_is_wall_clock);
	                                                 off += 4; /* 12 */
	write_be32(pkt + off, meta->video.encoder);     off += 4; /* 13 */
	write_be32(pkt + off, meta->audio.encoder);     off += 4; /* 14 */
	write_be32(pkt + off, meta->base.timecode);     off += 4; /* 15 */
	write_be32(pkt + off, (uint32_t)meta->base.tc_drop_frame);
	                                                           /* 16 */

	return pkt;
}

/**
 * Build video wire packet (0x6F).
 * Returns malloc'd buffer; caller frees. Sets *out_len.
 */
static uint8_t *build_video_packet(const ssp_video_frame_t *frame,
                                   uint32_t *out_len)
{
	/* 1 type + 8 pts + 4 frame_type + 4 frame_number + data */
	uint32_t hdr_len = 1 + 8 + 4 + 4;
	uint32_t total = hdr_len + (uint32_t)frame->data_len;

	uint8_t *pkt = (uint8_t *)malloc(total);
	if (!pkt)
		return NULL;

	pkt[0] = SSP_PKT_VIDEO;
	write_be64(pkt + 1, frame->pts);
	write_be32(pkt + 9, frame->frame_type);
	write_be32(pkt + 13, frame->frame_number);

	if (frame->data_len > 0 && frame->data)
		memcpy(pkt + hdr_len, frame->data, frame->data_len);

	*out_len = total;
	return pkt;
}

/**
 * Build audio wire packet (0x70).
 * Returns malloc'd buffer; caller frees. Sets *out_len.
 */
static uint8_t *build_audio_packet(const ssp_audio_frame_t *frame,
                                   uint32_t *out_len)
{
	/* 1 type + 8 pts + data */
	uint32_t hdr_len = 1 + 8;
	uint32_t total = hdr_len + (uint32_t)frame->data_len;

	uint8_t *pkt = (uint8_t *)malloc(total);
	if (!pkt)
		return NULL;

	pkt[0] = SSP_PKT_AUDIO;
	write_be64(pkt + 1, frame->pts);

	if (frame->data_len > 0 && frame->data)
		memcpy(pkt + hdr_len, frame->data, frame->data_len);

	*out_len = total;
	return pkt;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Client Slot Management
 * ═══════════════════════════════════════════════════════════════════════════ */

static void disconnect_client(ssp_server_t *server, ssp_server_client_t *cl)
{
	(void)server;

	if (!cl->active)
		return;

	cl->stopping = true;
	cl->streaming = false;

	if (cl->sock != SSP_INVALID_SOCKET) {
		/* Shutdown triggers recv() to return in the handler thread */
		shutdown(cl->sock, 2); /* SHUT_RDWR */
		ssp_close(cl->sock);
		cl->sock = SSP_INVALID_SOCKET;
	}
}

static int find_free_slot(ssp_server_t *server)
{
	uint32_t limit = server->max_clients > 0 && server->max_clients < SSP_MAX_CLIENTS
	                 ? server->max_clients : SSP_MAX_CLIENTS;

	for (uint32_t i = 0; i < limit; i++) {
		if (!server->clients[i].active)
			return (int)i;
	}
	return -1;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Per-Client Handler Thread
 * ═══════════════════════════════════════════════════════════════════════════ */

static void *client_handler_thread(void *arg)
{
	ssp_server_client_t *cl = (ssp_server_client_t *)arg;
	ssp_server_t *server = cl->server;
	uint32_t client_id = cl->client_id;

	ssp_log("client %u: handler started", client_id);

	/* 1. Send INIT packet with challenge */
	uint8_t challenge[SSP_CHALLENGE_LEN];
	if (send_init_packet(cl->sock, server->device_name, challenge) < 0) {
		ssp_log("client %u: failed to send INIT", client_id);
		goto cleanup;
	}
	ssp_log("client %u: sent INIT", client_id);

	/* 2. Receive and validate HANDSHAKE */
	if (recv_and_validate_handshake(cl->sock, challenge) < 0) {
		ssp_log("client %u: handshake failed", client_id);
		send_handshake_response(cl->sock, false);
		goto cleanup;
	}
	ssp_log("client %u: handshake OK", client_id);

	/* 3. Send OK response */
	if (send_handshake_response(cl->sock, true) < 0) {
		ssp_log("client %u: failed to send OK", client_id);
		goto cleanup;
	}

	/* 4. Wait for STREAM_START */
	uint32_t stream_style = 0;
	if (recv_stream_start(cl->sock, &stream_style) < 0) {
		ssp_log("client %u: failed to receive STREAM_START", client_id);
		goto cleanup;
	}

	cl->stream_style = stream_style;
	cl->last_heartbeat = ssp_clock_ms();
	cl->streaming = true;

	ssp_log("client %u: streaming started (style=%u)", client_id, stream_style);

	/* Notify callback */
	if (server->callbacks.on_stream_requested)
		server->callbacks.on_stream_requested(client_id, stream_style,
		                                      server->callbacks.userdata);

	/* 5. Heartbeat monitoring loop */
	while (server->running && cl->active && !cl->stopping) {
		ssp_pollfd_t pfd;
		memset(&pfd, 0, sizeof(pfd));
		pfd.fd = cl->sock;
		pfd.events = SSP_POLLIN;

		int ret = ssp_poll(&pfd, 1, CLIENT_POLL_INTERVAL_MS);

		if (ret < 0) {
			if (ssp_errno_intr())
				continue;
			ssp_log("client %u: poll error", client_id);
			break;
		}

		/* Check heartbeat timeout */
		int64_t now = ssp_clock_ms();
		if (now - cl->last_heartbeat > (int64_t)server->heartbeat_timeout_ms) {
			ssp_log("client %u: heartbeat timeout", client_id);
			break;
		}

		if (ret == 0)
			continue;

		if (pfd.revents & (SSP_POLLERR | SSP_POLLHUP)) {
			ssp_log("client %u: connection error/hangup", client_id);
			break;
		}

		if (!(pfd.revents & SSP_POLLIN))
			continue;

		/* Read incoming packet (heartbeat or other) */
		uint32_t pkt_len;
		uint8_t *pkt = sock_recv_packet(cl->sock, &pkt_len);
		if (!pkt) {
			ssp_log("client %u: recv failed", client_id);
			break;
		}

		if (pkt_len > 0 && pkt[0] == SSP_PKT_HEARTBEAT) {
			cl->last_heartbeat = ssp_clock_ms();
		} else {
			ssp_log("client %u: received pkt type 0x%02x (ignored)",
			        client_id, pkt_len > 0 ? pkt[0] : 0);
		}

		free(pkt);
	}

cleanup:
	ssp_log("client %u: disconnecting", client_id);

	/* Mark as not streaming first */
	cl->streaming = false;

	/* Close socket if still open */
	if (cl->sock != SSP_INVALID_SOCKET) {
		ssp_close(cl->sock);
		cl->sock = SSP_INVALID_SOCKET;
	}

	/* Notify disconnect callback */
	if (server->callbacks.on_client_disconnected)
		server->callbacks.on_client_disconnected(client_id,
		                                         server->callbacks.userdata);

	/* Release slot under write lock */
	pthread_rwlock_wrlock(&server->clients_lock);
	cl->active = false;
	pthread_rwlock_unlock(&server->clients_lock);

	ssp_log("client %u: handler exited", client_id);
	return NULL;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Accept Thread
 * ═══════════════════════════════════════════════════════════════════════════ */

static void *accept_thread_func(void *arg)
{
	ssp_server_t *server = (ssp_server_t *)arg;

	ssp_log("accept thread started on port %u", server->port);

	while (server->running) {
		/* Poll for incoming connections with timeout so we can check
		 * the running flag periodically */
		ssp_pollfd_t pfd;
		memset(&pfd, 0, sizeof(pfd));
		pfd.fd = server->listen_sock;
		pfd.events = SSP_POLLIN;

		int ret = ssp_poll(&pfd, 1, CLIENT_POLL_INTERVAL_MS);
		if (ret < 0) {
			if (ssp_errno_intr())
				continue;
			ssp_log("accept poll error: %d", ssp_errno());
			break;
		}
		if (ret == 0)
			continue;

		struct sockaddr_in client_addr;
		socklen_t addr_len = sizeof(client_addr);
		ssp_socket_t client_sock = accept(server->listen_sock,
		                                  (struct sockaddr *)&client_addr,
		                                  &addr_len);
		if (client_sock == SSP_INVALID_SOCKET) {
			if (ssp_errno_intr() || !server->running)
				continue;
			ssp_log("accept error: %d", ssp_errno());
			continue;
		}

		/* TCP_NODELAY */
		int flag = 1;
		setsockopt(client_sock, IPPROTO_TCP, TCP_NODELAY,
		           (const char *)&flag, sizeof(flag));

#ifdef TCP_QUICKACK
		/* Disable delayed ACKs for lower latency (Linux-specific) */
		int quickack = 1;
		setsockopt(client_sock, IPPROTO_TCP, TCP_QUICKACK,
		           &quickack, sizeof(quickack));
#endif

		/* Increase send buffer for burst throughput */
		int sndbuf = SSP_RECV_BUF_SIZE;
		setsockopt(client_sock, SOL_SOCKET, SO_SNDBUF,
		           (const char *)&sndbuf, sizeof(sndbuf));

		/* Send timeout to prevent blocking forever on slow clients */
#ifdef _WIN32
		DWORD tv = SEND_TIMEOUT_SEC * 1000;
#else
		struct timeval tv = {.tv_sec = SEND_TIMEOUT_SEC, .tv_usec = 0};
#endif
		setsockopt(client_sock, SOL_SOCKET, SO_SNDTIMEO,
		           (const char *)&tv, sizeof(tv));

		/* Find a free slot */
		pthread_rwlock_wrlock(&server->clients_lock);
		int slot = find_free_slot(server);
		if (slot < 0) {
			pthread_rwlock_unlock(&server->clients_lock);
			ssp_log("max clients reached, rejecting connection");
			ssp_close(client_sock);
			continue;
		}

		ssp_server_client_t *cl = &server->clients[slot];
		memset(cl, 0, sizeof(*cl));
		cl->sock = client_sock;
		cl->client_id = server->next_client_id++;
		cl->server = server;
		cl->active = true;
		cl->streaming = false;
		cl->stopping = false;
		cl->last_heartbeat = ssp_clock_ms();

		uint32_t cid = cl->client_id;
		pthread_rwlock_unlock(&server->clients_lock);

		ssp_log("client %u: accepted (slot %d)", cid, slot);

		/* Notify callback */
		if (server->callbacks.on_client_connected)
			server->callbacks.on_client_connected(cid,
			                                      server->callbacks.userdata);

		/* Spawn per-client handler thread */
		if (pthread_create(&cl->thread, NULL, client_handler_thread, cl) != 0) {
			ssp_log("client %u: failed to create handler thread", cid);
			pthread_rwlock_wrlock(&server->clients_lock);
			cl->active = false;
			ssp_close(cl->sock);
			cl->sock = SSP_INVALID_SOCKET;
			pthread_rwlock_unlock(&server->clients_lock);
			continue;
		}

		pthread_detach(cl->thread);
	}

	ssp_log("accept thread exiting");
	return NULL;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════════════ */

ssp_server_t *ssp_server_create(const ssp_server_config_t *config)
{
	if (!config)
		return NULL;

	ssp_server_t *s = (ssp_server_t *)calloc(1, sizeof(ssp_server_t));
	if (!s)
		return NULL;

	s->port = config->port > 0 ? config->port : SSP_DEFAULT_PORT;

	if (config->device_name) {
		strncpy(s->device_name, config->device_name,
		        sizeof(s->device_name) - 1);
	} else {
		strncpy(s->device_name, "ssp-server", sizeof(s->device_name) - 1);
	}
	s->device_name[sizeof(s->device_name) - 1] = '\0';

	s->max_clients = config->max_clients > 0 && config->max_clients <= SSP_MAX_CLIENTS
	                 ? config->max_clients : 32;

	s->heartbeat_timeout_ms = config->heartbeat_timeout_ms > 0
	                          ? config->heartbeat_timeout_ms
	                          : DEFAULT_HEARTBEAT_TIMEOUT_MS;

	s->listen_sock = SSP_INVALID_SOCKET;
	s->running = false;
	s->next_client_id = 1;

	pthread_rwlock_init(&s->clients_lock, NULL);

	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		s->clients[i].active = false;
		s->clients[i].sock = SSP_INVALID_SOCKET;
	}

	return s;
}

void ssp_server_destroy(ssp_server_t *server)
{
	if (!server)
		return;

	if (server->running)
		ssp_server_stop(server);

	pthread_rwlock_destroy(&server->clients_lock);
	free(server);
}

int ssp_server_set_callbacks(ssp_server_t *server,
                             const ssp_server_callbacks_t *cb)
{
	if (!server || !cb)
		return -1;
	server->callbacks = *cb;
	return 0;
}

int ssp_server_start(ssp_server_t *server)
{
	if (!server || server->running)
		return -1;

	ssp_platform_init();

	/* Create listen socket */
	ssp_socket_t sock = socket(AF_INET, SOCK_STREAM, 0);
	if (sock == SSP_INVALID_SOCKET) {
		ssp_log("socket() failed: %d", ssp_errno());
		return -1;
	}

	/* Allow address reuse */
	int optval = 1;
	setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
	           (const char *)&optval, sizeof(optval));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons((uint16_t)server->port);

	if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		ssp_log("bind to port %u failed: %d", server->port, ssp_errno());
		ssp_close(sock);
		return -1;
	}

	if (listen(sock, 8) < 0) {
		ssp_log("listen failed: %d", ssp_errno());
		ssp_close(sock);
		return -1;
	}

	server->listen_sock = sock;
	server->running = true;

	if (pthread_create(&server->accept_thread, NULL,
	                   accept_thread_func, server) != 0) {
		ssp_log("failed to create accept thread");
		server->running = false;
		ssp_close(sock);
		server->listen_sock = SSP_INVALID_SOCKET;
		return -1;
	}

	ssp_log("server started on port %u (max_clients=%u, hb_timeout=%ums)",
	        server->port, server->max_clients, server->heartbeat_timeout_ms);
	return 0;
}

void ssp_server_stop(ssp_server_t *server)
{
	if (!server || !server->running)
		return;

	ssp_log("stopping server");
	server->running = false;

	/* Close listen socket to unblock accept() */
	if (server->listen_sock != SSP_INVALID_SOCKET) {
		ssp_close(server->listen_sock);
		server->listen_sock = SSP_INVALID_SOCKET;
	}

	/* Wait for accept thread */
	pthread_join(server->accept_thread, NULL);

	/* Disconnect all clients */
	pthread_rwlock_wrlock(&server->clients_lock);
	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		if (server->clients[i].active)
			disconnect_client(server, &server->clients[i]);
	}
	pthread_rwlock_unlock(&server->clients_lock);

	/*
	 * Give handler threads a moment to notice the shutdown and exit.
	 * They are detached, so we cannot join them, but disconnect_client
	 * shuts down the socket which unblocks their recv/poll.
	 */
	struct timespec ts = {.tv_sec = 0, .tv_nsec = 100000000}; /* 100ms */
	nanosleep(&ts, NULL);

	ssp_platform_cleanup();
	ssp_log("server stopped");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Push Functions
 *
 * These iterate the client list under a read lock and send to each
 * streaming client. If a send fails, the client is marked for disconnect.
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Send a pre-built wire packet to a single client.
 * Returns 0 on success, -1 on failure (client should be disconnected).
 */
static int push_to_client(ssp_server_client_t *cl, const uint8_t *pkt,
                          uint32_t pkt_len)
{
	if (!cl->active || !cl->streaming || cl->stopping)
		return -1;

	if (sock_send_packet(cl->sock, pkt, pkt_len) < 0) {
		ssp_log("client %u: send failed, marking for disconnect",
		        cl->client_id);
		cl->stopping = true;
		return -1;
	}
	return 0;
}

int ssp_server_push_metadata(ssp_server_t *server, const ssp_metadata_t *meta)
{
	if (!server || !meta)
		return -1;

	uint32_t pkt_len;
	uint8_t *pkt = build_metadata_packet(meta, &pkt_len);
	if (!pkt)
		return -1;

	int sent = 0;

	pthread_rwlock_rdlock(&server->clients_lock);
	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		ssp_server_client_t *cl = &server->clients[i];
		if (push_to_client(cl, pkt, pkt_len) == 0)
			sent++;
	}
	pthread_rwlock_unlock(&server->clients_lock);

	free(pkt);
	return sent;
}

int ssp_server_push_video(ssp_server_t *server, const ssp_video_frame_t *frame)
{
	if (!server || !frame)
		return -1;

	uint32_t pkt_len;
	uint8_t *pkt = build_video_packet(frame, &pkt_len);
	if (!pkt)
		return -1;

	int sent = 0;

	pthread_rwlock_rdlock(&server->clients_lock);
	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		ssp_server_client_t *cl = &server->clients[i];
		if (push_to_client(cl, pkt, pkt_len) == 0)
			sent++;
	}
	pthread_rwlock_unlock(&server->clients_lock);

	free(pkt);
	return sent;
}

int ssp_server_push_audio(ssp_server_t *server, const ssp_audio_frame_t *frame)
{
	if (!server || !frame)
		return -1;

	uint32_t pkt_len;
	uint8_t *pkt = build_audio_packet(frame, &pkt_len);
	if (!pkt)
		return -1;

	int sent = 0;

	pthread_rwlock_rdlock(&server->clients_lock);
	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		ssp_server_client_t *cl = &server->clients[i];
		if (push_to_client(cl, pkt, pkt_len) == 0)
			sent++;
	}
	pthread_rwlock_unlock(&server->clients_lock);

	free(pkt);
	return sent;
}

uint32_t ssp_server_client_count(const ssp_server_t *server)
{
	if (!server)
		return 0;

	uint32_t count = 0;

	/*
	 * Cast away const for the rwlock — pthread_rwlock_rdlock is logically
	 * const but the API takes a non-const pointer.
	 */
	pthread_rwlock_rdlock((pthread_rwlock_t *)&server->clients_lock);
	for (int i = 0; i < SSP_MAX_CLIENTS; i++) {
		if (server->clients[i].active)
			count++;
	}
	pthread_rwlock_unlock((pthread_rwlock_t *)&server->clients_lock);

	return count;
}
