/*
 * obs-ssp-output-impl.cpp — SSP output implementation
 *
 * Receives already-encoded packets from OBS (H.264/H.265 + AAC) and
 * pushes them to SSP receivers via lib-ssp-server.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <cstring>
#include <cstdlib>
#include <cinttypes>
#include <vector>

#include <obs-module.h>
#include <util/platform.h>

#include "obs-ssp-output.h"
#include "ssp-mdns-announce.h"

/* -----------------------------------------------------------------------
 * AVCC -> Annex B conversion
 *
 * OBS encoders may emit NAL units in AVCC format (4-byte length prefix)
 * rather than Annex B (00 00 00 01 start codes). SSP expects Annex B.
 * ----------------------------------------------------------------------- */

static bool has_annexb_start_code(const uint8_t *data, size_t size)
{
	if (size < 4)
		return false;
	return (data[0] == 0x00 && data[1] == 0x00 &&
		data[2] == 0x00 && data[3] == 0x01);
}

static const uint8_t annexb_start_code[4] = {0x00, 0x00, 0x00, 0x01};

/*
 * Convert AVCC (length-prefixed) NAL data to Annex B (start-code-prefixed).
 * If already Annex B, returns the original data.
 * If conversion is needed, stores result in `out` and returns pointer to it.
 */
static const uint8_t *avcc_to_annexb(const uint8_t *data, size_t size,
				     std::vector<uint8_t> &out,
				     size_t *out_size)
{
	if (has_annexb_start_code(data, size)) {
		*out_size = size;
		return data;
	}

	out.clear();
	out.reserve(size + 64);

	size_t offset = 0;
	while (offset + 4 <= size) {
		uint32_t nal_len = ((uint32_t)data[offset] << 24) |
				   ((uint32_t)data[offset + 1] << 16) |
				   ((uint32_t)data[offset + 2] << 8) |
				   ((uint32_t)data[offset + 3]);
		offset += 4;

		if (nal_len == 0 || offset + nal_len > size)
			break;

		out.insert(out.end(), annexb_start_code,
			   annexb_start_code + 4);
		out.insert(out.end(), data + offset, data + offset + nal_len);
		offset += nal_len;
	}

	if (out.empty()) {
		*out_size = size;
		return data;
	}

	*out_size = out.size();
	return out.data();
}

/* -----------------------------------------------------------------------
 * Output callbacks
 * ----------------------------------------------------------------------- */

static const char *ssp_output_get_name(void *)
{
	return obs_module_text("SSP Output");
}

static void *ssp_output_create(obs_data_t *, obs_output_t *output)
{
	auto *data = new ssp_output_data();
	memset(data, 0, sizeof(*data));
	data->output = output;
	return data;
}

static void ssp_output_destroy(void *p)
{
	auto *data = static_cast<ssp_output_data *>(p);
	if (!data)
		return;

	if (data->server) {
		ssp_server_stop(data->server);
		ssp_server_destroy(data->server);
	}
	delete data;
}

static void ssp_output_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "ssp_port",
				 SSP_OUTPUT_DEFAULT_PORT);
	obs_data_set_default_string(settings, "ssp_device_name",
				    SSP_OUTPUT_DEFAULT_DEVICE_NAME);
	obs_data_set_default_int(settings, "ssp_max_clients",
				 SSP_OUTPUT_DEFAULT_MAX_CLIENTS);
}

static obs_properties_t *ssp_output_properties(void *)
{
	obs_properties_t *props = obs_properties_create();

	obs_properties_add_int(props, "ssp_port", obs_module_text("Port"),
			       1024, 65535, 1);
	obs_properties_add_text(props, "ssp_device_name",
				obs_module_text("Device Name"),
				OBS_TEXT_DEFAULT);
	obs_properties_add_int(props, "ssp_max_clients",
			       obs_module_text("Max Clients"), 1, 32, 1);

	return props;
}

static bool ssp_output_start(void *p)
{
	auto *data = static_cast<ssp_output_data *>(p);
	obs_data_t *settings = obs_output_get_settings(data->output);

	int port = (int)obs_data_get_int(settings, "ssp_port");
	const char *device_name =
		obs_data_get_string(settings, "ssp_device_name");
	int max_clients = (int)obs_data_get_int(settings, "ssp_max_clients");

	if (!device_name || !*device_name)
		device_name = SSP_OUTPUT_DEFAULT_DEVICE_NAME;

	/* Video encoder info */
	obs_encoder_t *venc = obs_output_get_video_encoder(data->output);
	obs_encoder_t *aenc = obs_output_get_audio_encoder(data->output, 0);

	if (!venc || !aenc) {
		SSP_OUTPUT_LOG(LOG_ERROR,
			       "video or audio encoder not available");
		obs_data_release(settings);
		return false;
	}

	/* Populate metadata from encoders */
	memset(&data->metadata, 0, sizeof(data->metadata));

	data->metadata.video.width = obs_encoder_get_width(venc);
	data->metadata.video.height = obs_encoder_get_height(venc);

	/* Determine video codec */
	const char *codec = obs_encoder_get_codec(venc);
	if (codec && strcmp(codec, "prores") == 0)
		data->metadata.video.encoder = SSP_ENCODER_PRORES;
	else if (codec && strcmp(codec, "hevc") == 0)
		data->metadata.video.encoder = SSP_ENCODER_H265;
	else
		data->metadata.video.encoder = SSP_ENCODER_H264;

	/* FPS: timescale/unit */
	video_t *video = obs_encoder_video(venc);
	if (video) {
		const struct video_output_info *voi =
			video_output_get_info(video);
		data->metadata.video.timescale = voi->fps_num;
		data->metadata.video.unit = voi->fps_den;
	} else {
		data->metadata.video.timescale = 30000;
		data->metadata.video.unit = 1001;
	}

	/* GOP: ProRes is all-intra, otherwise get from encoder settings */
	if (data->metadata.video.encoder == SSP_ENCODER_PRORES) {
		data->metadata.video.gop = 1;
	} else {
		obs_data_t *venc_settings = obs_encoder_get_settings(venc);
		if (venc_settings) {
			int gop = (int)obs_data_get_int(venc_settings,
							"keyint_sec");
			if (gop <= 0)
				gop = 2;
			double fps = (double)data->metadata.video.timescale /
				     (double)data->metadata.video.unit;
			data->metadata.video.gop = (uint32_t)(gop * fps);
			obs_data_release(venc_settings);
		} else {
			data->metadata.video.gop = 60;
		}
	}

	/* Audio metadata */
	audio_t *audio = obs_encoder_audio(aenc);
	if (audio) {
		const struct audio_output_info *aoi =
			audio_output_get_info(audio);
		data->metadata.audio.sample_rate = aoi->samples_per_sec;
		data->metadata.audio.channel =
			get_audio_channels(aoi->speakers);
	} else {
		data->metadata.audio.sample_rate = 48000;
		data->metadata.audio.channel = 2;
	}
	data->metadata.audio.encoder = SSP_ENCODER_AAC;
	data->metadata.audio.timescale = data->metadata.audio.sample_rate;
	data->metadata.audio.unit = 1024;
	data->metadata.audio.sample_size = 2048;
	data->metadata.audio.bitrate = 128000;

	/* Create and start server */
	ssp_server_config_t config;
	memset(&config, 0, sizeof(config));
	config.port = (unsigned int)port;
	config.device_name = device_name;
	config.max_clients = (uint32_t)max_clients;

	data->server = ssp_server_create(&config);
	if (!data->server) {
		SSP_OUTPUT_LOG(LOG_ERROR, "failed to create SSP server");
		obs_data_release(settings);
		return false;
	}

	if (ssp_server_start(data->server) != 0) {
		SSP_OUTPUT_LOG(LOG_ERROR, "failed to start SSP server");
		ssp_server_destroy(data->server);
		data->server = nullptr;
		obs_data_release(settings);
		return false;
	}

	/* Push initial metadata */
	ssp_server_push_metadata(data->server, &data->metadata);
	data->metadata_sent = true;
	data->frame_number = 0;
	data->total_bytes = 0;
	data->started = true;

	/* Start mDNS announcement */
	ssp_mdns_announce_start(device_name, (uint16_t)port);

	SSP_OUTPUT_LOG(LOG_INFO,
		       "started SSP output on port %d (%s, %ux%u, %s)", port,
		       device_name, data->metadata.video.width,
		       data->metadata.video.height,
		       data->metadata.video.encoder == SSP_ENCODER_PRORES ? "ProRes"
		       : data->metadata.video.encoder == SSP_ENCODER_H265 ? "H.265"
		       : "H.264");

	/* Signal OBS that encoding can begin */
	obs_output_begin_data_capture(data->output, 0);

	obs_data_release(settings);
	return true;
}

static void ssp_output_stop(void *p, uint64_t)
{
	auto *data = static_cast<ssp_output_data *>(p);
	if (!data->started)
		return;

	data->started = false;

	ssp_mdns_announce_stop();

	if (data->server) {
		ssp_server_stop(data->server);
		ssp_server_destroy(data->server);
		data->server = nullptr;
	}

	data->metadata_sent = false;

	obs_output_end_data_capture(data->output);

	SSP_OUTPUT_LOG(LOG_INFO, "stopped SSP output (%" PRIu64 " bytes sent)",
		       data->total_bytes);
}

static void ssp_output_encoded_packet(void *p, struct encoder_packet *packet)
{
	auto *data = static_cast<ssp_output_data *>(p);
	if (!data->started || !data->server)
		return;

	if (packet->type == OBS_ENCODER_VIDEO) {
		const uint8_t *send_data;
		size_t send_size;
		std::vector<uint8_t> annexb_buf;

		if (data->metadata.video.encoder == SSP_ENCODER_PRORES) {
			/* ProRes: pass through raw frame data */
			send_data = packet->data;
			send_size = packet->size;
		} else {
			/* H.264/H.265: convert AVCC to Annex B if needed */
			send_data = avcc_to_annexb(packet->data, packet->size,
						   annexb_buf, &send_size);
		}

		ssp_video_frame_t frame;
		memset(&frame, 0, sizeof(frame));
		frame.pts = (uint64_t)packet->pts;
		frame.data = send_data;
		frame.data_len = send_size;
		frame.frame_type =
			packet->keyframe ? SSP_FRAME_TYPE_IDR : SSP_FRAME_TYPE_P;
		frame.frame_number = data->frame_number++;

		ssp_server_push_video(data->server, &frame);
		data->total_bytes += send_size;

	} else if (packet->type == OBS_ENCODER_AUDIO) {
		ssp_audio_frame_t frame;
		memset(&frame, 0, sizeof(frame));
		frame.pts = (uint64_t)packet->pts;
		frame.data = packet->data;
		frame.data_len = packet->size;

		ssp_server_push_audio(data->server, &frame);
		data->total_bytes += packet->size;
	}
}

static uint64_t ssp_output_total_bytes(void *p)
{
	auto *data = static_cast<ssp_output_data *>(p);
	return data->total_bytes;
}

/* -----------------------------------------------------------------------
 * Output info registration struct
 * ----------------------------------------------------------------------- */

struct obs_output_info ssp_output_info = {
	.id = SSP_OUTPUT_ID,
	.flags = OBS_OUTPUT_AV | OBS_OUTPUT_ENCODED,
	.get_name = ssp_output_get_name,
	.create = ssp_output_create,
	.destroy = ssp_output_destroy,
	.start = ssp_output_start,
	.stop = ssp_output_stop,
	.encoded_packet = ssp_output_encoded_packet,
	.get_defaults = ssp_output_defaults,
	.get_properties = ssp_output_properties,
	.get_total_bytes = ssp_output_total_bytes,
	.encoded_video_codecs = "h264;hevc;prores",
	.encoded_audio_codecs = "aac",
};
