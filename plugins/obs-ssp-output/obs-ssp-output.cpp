/*
 * obs-ssp-output.cpp — Module entry point for the OBS SSP Output Plugin
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <obs-module.h>
#include "obs-ssp-output.h"

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR("Hedonistic, LLC")
OBS_MODULE_USE_DEFAULT_LOCALE("obs-ssp-output", "en-US")

bool obs_module_load(void)
{
	SSP_OUTPUT_LOG(LOG_INFO, "loading obs-ssp-output plugin");
	obs_register_output(&ssp_output_info);
	return true;
}

void obs_module_unload(void)
{
	SSP_OUTPUT_LOG(LOG_INFO, "unloading obs-ssp-output plugin");
}

const char *obs_module_name(void)
{
	return "obs-ssp-output";
}

const char *obs_module_description(void)
{
	return "SSP (Simple Stream Protocol) output for OBS Studio";
}
