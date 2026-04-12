/*
 * ssp-mdns-announce.h — mDNS service announcement for SSP output
 *
 * Announces the SSP output as an _eagle._tcp.local service so that
 * SSP receivers (Z CAM ecosystem) can discover it automatically.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SSP_MDNS_ANNOUNCE_H
#define SSP_MDNS_ANNOUNCE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ssp_mdns_announce_start(const char *device_name, uint16_t port);
void ssp_mdns_announce_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* SSP_MDNS_ANNOUNCE_H */
