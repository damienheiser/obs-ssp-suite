/*
 * ssp-mdns-announce.cpp — mDNS service responder for SSP output
 *
 * Runs a background thread that responds to mDNS queries for
 * _eagle._tcp.local, advertising this OBS instance as an SSP source.
 *
 * Copyright (c) 2026, Hedonistic, LLC
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#include <atomic>
#include <cstring>
#include <cstdio>
#include <string>
#include <thread>

#define MDNS_IMPLEMENTATION
/* mdns.h is a header-only library; define implementation in one TU */
#include <mdns.h>

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <unistd.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <arpa/inet.h>
#endif

#include "obs-ssp-output.h"
#include "ssp-mdns-announce.h"

#define MDNS_SERVICE_TYPE "_eagle._tcp.local."
#define MDNS_TTL          120

struct mdns_announce_state {
	std::atomic<bool> running{false};
	std::thread thread;
	std::string device_name;
	std::string hostname;
	uint16_t port = 0;
	uint32_t ipv4_addr = 0;
};

static mdns_announce_state g_mdns;

/* Get local hostname */
static std::string get_local_hostname()
{
	char buf[256] = {};
	if (gethostname(buf, sizeof(buf) - 1) == 0) {
		/* Ensure .local suffix for mDNS */
		std::string name(buf);
		if (name.find('.') == std::string::npos)
			name += ".local.";
		else if (name.back() != '.')
			name += ".";
		return name;
	}
	return "obs-ssp.local.";
}

/* Try to find a non-loopback IPv4 address */
static uint32_t get_local_ipv4()
{
#ifdef _WIN32
	/* Simplified: use INADDR_ANY and let mDNS resolve */
	return 0;
#else
	struct ifaddrs *ifaddr = nullptr;
	uint32_t addr = 0;
	if (getifaddrs(&ifaddr) == 0) {
		for (struct ifaddrs *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
			if (!ifa->ifa_addr)
				continue;
			if (ifa->ifa_addr->sa_family != AF_INET)
				continue;
			if (ifa->ifa_flags & IFF_LOOPBACK)
				continue;
			if (!(ifa->ifa_flags & IFF_UP))
				continue;
			auto *sin =
				reinterpret_cast<struct sockaddr_in *>(
					ifa->ifa_addr);
			addr = sin->sin_addr.s_addr;
			break;
		}
		freeifaddrs(ifaddr);
	}
	return addr;
#endif
}

/*
 * mDNS query callback: respond to PTR/SRV/A queries for our service.
 */
static int mdns_service_callback(int sock, const struct sockaddr *from,
				 size_t addrlen, mdns_entry_type_t entry,
				 uint16_t query_id, uint16_t rtype,
				 uint16_t rclass, uint32_t ttl,
				 const void *data, size_t size,
				 size_t name_offset, size_t name_length,
				 size_t record_offset, size_t record_length,
				 void *user_data)
{
	(void)ttl;
	(void)record_offset;
	(void)record_length;

	if (entry != MDNS_ENTRYTYPE_QUESTION)
		return 0;

	char namebuf[256];
	mdns_string_t name = mdns_string_extract(data, size, &name_offset,
						 namebuf, sizeof(namebuf));

	/* Check if this is a query for our service type */
	const char *svc = MDNS_SERVICE_TYPE;
	size_t svc_len = strlen(svc);

	/* Match _eagle._tcp.local or our specific instance */
	bool match = false;
	if (name.length >= svc_len - 1) {
		/* Case-insensitive check for service type anywhere in query */
		for (size_t i = 0; i + svc_len - 1 <= name.length; i++) {
			if (strncasecmp(name.str + i, svc, svc_len - 1) == 0) {
				match = true;
				break;
			}
		}
	}

	if (!match)
		return 0;

	/* Build service instance name: "DeviceName._eagle._tcp.local." */
	char service_instance[512];
	snprintf(service_instance, sizeof(service_instance), "%s.%s",
		 g_mdns.device_name.c_str(), MDNS_SERVICE_TYPE);

	/* Build a TXT record (can be empty for SSP) */
	const char *txt = "";

	uint8_t sendbuf[1024];
	mdns_query_answer(sock, from, addrlen, sendbuf, sizeof(sendbuf),
			  query_id, service_instance,
			  strlen(service_instance), g_mdns.hostname.c_str(),
			  g_mdns.hostname.length(), g_mdns.ipv4_addr, nullptr,
			  g_mdns.port, txt, 0);

	return 0;
}

static void mdns_responder_thread()
{
	struct sockaddr_in saddr;
	memset(&saddr, 0, sizeof(saddr));
	saddr.sin_family = AF_INET;
	saddr.sin_addr.s_addr = INADDR_ANY;
	saddr.sin_port = htons(MDNS_PORT);

	int sock = mdns_socket_open_ipv4(&saddr);
	if (sock < 0) {
		SSP_OUTPUT_LOG(LOG_WARNING,
			       "mDNS: failed to open socket, "
			       "service will not be discoverable");
		return;
	}

	SSP_OUTPUT_LOG(LOG_INFO, "mDNS: announcing '%s' on port %u",
		       g_mdns.device_name.c_str(), g_mdns.port);

	uint8_t buffer[2048];
	while (g_mdns.running.load(std::memory_order_relaxed)) {
		/* Use select/poll with a short timeout so we can check
		 * the running flag periodically */
		fd_set fds;
		FD_ZERO(&fds);
		FD_SET(sock, &fds);

		struct timeval tv;
		tv.tv_sec = 1;
		tv.tv_usec = 0;

		int ret = select(sock + 1, &fds, nullptr, nullptr, &tv);
		if (ret > 0 && FD_ISSET(sock, &fds)) {
			mdns_socket_listen(sock, buffer, sizeof(buffer),
					   mdns_service_callback, nullptr);
		}
	}

	mdns_socket_close(sock);
	SSP_OUTPUT_LOG(LOG_INFO, "mDNS: announcement stopped");
}

void ssp_mdns_announce_start(const char *device_name, uint16_t port)
{
	if (g_mdns.running.load())
		ssp_mdns_announce_stop();

	g_mdns.device_name = device_name ? device_name : "OBS SSP Output";
	g_mdns.port = port;
	g_mdns.hostname = get_local_hostname();
	g_mdns.ipv4_addr = get_local_ipv4();
	g_mdns.running.store(true, std::memory_order_release);
	g_mdns.thread = std::thread(mdns_responder_thread);
}

void ssp_mdns_announce_stop()
{
	if (!g_mdns.running.load())
		return;

	g_mdns.running.store(false, std::memory_order_release);
	if (g_mdns.thread.joinable())
		g_mdns.thread.join();
}
