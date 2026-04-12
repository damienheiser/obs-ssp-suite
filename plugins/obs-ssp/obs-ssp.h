/*
obs-ssp
 Copyright (C) 2019-2020 Yibai Zhang
 Copyright (C) 2026 Hedonistic, LLC

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; If not, see <https://www.gnu.org/licenses/>
*/

#ifndef OBS_SSP_H
#define OBS_SSP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <obs.h>

#ifdef __cplusplus
}
#endif

/* Plugin identity */
#ifndef PLUGIN_NAME
#define PLUGIN_NAME "obs-ssp"
#endif
#ifndef PLUGIN_VERSION
#define PLUGIN_VERSION "2.0.0"
#endif

#define ssp_blog(level, msg, ...) \
	blog(level, "[obs-ssp] " msg, ##__VA_ARGS__)

/* Z CAM mDNS discovery domain */
#define ZCAM_QUERY_DOMAIN "_eagle._tcp.local"

/* SSP encoder constants (match wire protocol values) */
#define VIDEO_ENCODER_H264   96
#define VIDEO_ENCODER_H265   265
#define VIDEO_ENCODER_PRORES 422
#define AUDIO_ENCODER_AAC   37
#define AUDIO_ENCODER_PCM   23

#endif /* OBS_SSP_H */
