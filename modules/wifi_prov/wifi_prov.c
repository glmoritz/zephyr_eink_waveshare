#include "wifi_prov.h"
#include "lease_cache.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/dhcpv4_server.h>
#include <zephyr/net/dns_resolve.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/settings/settings.h>

LOG_MODULE_REGISTER(wifi_prov, LOG_LEVEL_DBG);

/* PSRAM, not zeroed at boot: for buffers that are written before they are
 * read and are never the destination of a flash read (those must be in
 * internal DRAM). DRAM is nearly full on this board. */
#define WIFI_PROV_PSRAM(name) __attribute__((section(".ext_ram_noinit.wifi_prov_" name)))

/* Log every DNS server currently registered in the default resolver context.
 * Called after DHCP so the addresses from option 6 are already populated. */
static void log_dns_servers(void)
{
	const struct dns_resolve_context *ctx = dns_resolve_get_default();

	if (!ctx) {
		LOG_WRN("DNS: no default resolver context");
		return;
	}

	char buf[NET_IPV6_ADDR_LEN];
	bool found = false;

	for (int32_t i = 0; i < ARRAY_SIZE(ctx->servers); i++) {
		const struct sockaddr *sa = &ctx->servers[i].dns_server;

		if (sa->sa_family == AF_INET || sa->sa_family == AF_INET6) {
			net_addr_ntop(sa->sa_family,
				      (sa->sa_family == AF_INET)
						? (void *)&net_sin(sa)->sin_addr
						: (void *)&net_sin6(sa)->sin6_addr,
				      buf, sizeof(buf));
			LOG_INF("DNS server [%d]: %s (source: %s)",
				i, buf,
				dns_get_source_str(ctx->servers[i].source));
			found = true;
		}
	}

	if (!found) {
		LOG_WRN("DNS: no servers configured (DHCP option 6 missing?)");
	}
}

static void ensure_dns_context_active(struct net_if *iface)
{
	struct dns_resolve_context *ctx = dns_resolve_get_default();
	struct sockaddr server_addrs[CONFIG_DNS_RESOLVER_MAX_SERVERS];
	const struct sockaddr *servers[CONFIG_DNS_RESOLVER_MAX_SERVERS + 1];
	int32_t ifaces[CONFIG_DNS_RESOLVER_MAX_SERVERS + 1];
	int32_t count = 0;
	int32_t rc;

	if (!ctx || !iface) {
		return;
	}

	if (ctx->state == DNS_RESOLVE_CONTEXT_ACTIVE) {
		return;
	}

	for (int32_t i = 0; i < ARRAY_SIZE(ctx->servers) && count < CONFIG_DNS_RESOLVER_MAX_SERVERS; i++) {
		const struct sockaddr *server = &ctx->servers[i].dns_server;

		if (server->sa_family != AF_INET && server->sa_family != AF_INET6) {
			continue;
		}

		memcpy(&server_addrs[count], server, sizeof(struct sockaddr));
		servers[count] = &server_addrs[count];
		ifaces[count] = ctx->servers[i].if_index > 0 ?
			ctx->servers[i].if_index : net_if_get_by_iface(iface);
		count++;
	}

	if (count == 0) {
		LOG_WRN("DNS: resolver inactive and no learned servers to reactivate it");
		return;
	}

	servers[count] = NULL;
	ifaces[count] = 0;

	rc = dns_resolve_close(ctx);
	if (rc < 0) {
		LOG_WRN("DNS: close before reconfigure returned %d", rc);
	}

	rc = dns_resolve_reconfigure_with_interfaces(ctx, NULL, servers, ifaces,
		DNS_SOURCE_UNKNOWN);
	if (rc < 0) {
		LOG_ERR("DNS: failed to reactivate resolver context: %d", rc);
		return;
	}

	LOG_INF("DNS: resolver context reactivated with %d server(s) on iface %d",
		count, net_if_get_by_iface(iface));
}

/* =========================================================================
 * Saved networks (settings-backed)
 *
 * Up to CONFIG_WIFI_PROV_SAVED_NETWORKS networks, most recently used first:
 * entry 0 is the one tried first at boot. Stored as one blob, "wifi/list".
 *
 * "wifi/ssid" + "wifi/pass" are the single-network keys of firmware up to
 * 0.5.0. They are read once to seed the list, and kept equal to entry 0 on
 * every change, so an OTA revert or downgrade still finds a network.
 *
 * All buffers are .bss: flash reads need an internal-DRAM destination (an
 * RTC/PSRAM destination fails with ESP_ERR_NO_MEM, see lease_cache.c).
 * ========================================================================= */

#define SAVED_MAX CONFIG_WIFI_PROV_SAVED_NETWORKS

struct saved_net {
	char ssid[33];
	char pass[65];
};

static struct saved_net saved[SAVED_MAX];
static char legacy_ssid[33];
static char legacy_pass[65];
/* Portal thread (add/forget), supervisor (promote), device UI (erase). */
static K_MUTEX_DEFINE(saved_mutex);

static int wifi_settings_set(const char *key, size_t len,
			    settings_read_cb read_cb, void *cb_arg)
{
	char *dst = NULL;
	size_t dst_len = 0;
	ssize_t r;

	if (!strcmp(key, "list")) {
		/* A blob written with another SAVED_MAX: keep the whole
		 * entries that fit, drop the rest. */
		r = read_cb(cb_arg, saved, MIN(len, sizeof(saved)));
		if (r < 0) {
			return (int32_t)r;
		}
		for (size_t i = (size_t)r / sizeof(saved[0]); i < SAVED_MAX; i++) {
			memset(&saved[i], 0, sizeof(saved[i]));
		}
		for (size_t i = 0; i < SAVED_MAX; i++) {
			saved[i].ssid[sizeof(saved[i].ssid) - 1] = '\0';
			saved[i].pass[sizeof(saved[i].pass) - 1] = '\0';
		}
		return 0;
	}
	if (!strcmp(key, "ssid")) {
		dst = legacy_ssid;
		dst_len = sizeof(legacy_ssid);
	} else if (!strcmp(key, "pass")) {
		dst = legacy_pass;
		dst_len = sizeof(legacy_pass);
	} else {
		return 0;
	}

	r = read_cb(cb_arg, dst, dst_len - 1);
	if (r < 0) {
		return (int32_t)r;
	}

	dst[r] = '\0';
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(wifi_prov_store, "wifi", NULL,
			       wifi_settings_set, NULL, NULL);

static int saved_count(void)
{
	int n = 0;

	while ((n < SAVED_MAX) && (saved[n].ssid[0] != '\0')) {
		n++;
	}
	return n;
}

static bool have_saved(void)
{
	return saved[0].ssid[0] != '\0';
}

static int saved_find(const char *ssid)
{
	for (int i = 0; i < saved_count(); i++) {
		if (strcmp(saved[i].ssid, ssid) == 0) {
			return i;
		}
	}
	return -1;
}

/* Copy entry i out (the list may change under the caller otherwise). */
static bool saved_get(int i, struct saved_net *out)
{
	bool ok = false;

	k_mutex_lock(&saved_mutex, K_FOREVER);
	if ((i >= 0) && (i < saved_count())) {
		*out = saved[i];
		ok = true;
	}
	k_mutex_unlock(&saved_mutex);
	return ok;
}

/* Caller holds saved_mutex. */
static void saved_persist(void)
{
	int32_t rc = settings_save_one("wifi/list", saved, sizeof(saved));

	if (rc) {
		LOG_ERR("save wifi/list: %d", rc);
	}

	/* Keep the pre-0.6 keys equal to entry 0 (see above). */
	if (have_saved()) {
		(void)settings_save_one("wifi/ssid", saved[0].ssid,
					strlen(saved[0].ssid) + 1);
		(void)settings_save_one("wifi/pass", saved[0].pass,
					strlen(saved[0].pass) + 1);
	} else {
		(void)settings_delete("wifi/ssid");
		(void)settings_delete("wifi/pass");
	}
}

/* Move entry i to the front, shifting the ones before it down.
 * Caller holds saved_mutex. */
static void saved_move_front(int i, const struct saved_net *e)
{
	for (int k = i; k > 0; k--) {
		saved[k] = saved[k - 1];
	}
	saved[0] = *e;
}

static int creds_init_storage(void)
{
	memset(saved, 0, sizeof(saved));
	memset(legacy_ssid, 0, sizeof(legacy_ssid));
	memset(legacy_pass, 0, sizeof(legacy_pass));

	int rc = settings_load_subtree("wifi");

	if (!have_saved() && legacy_ssid[0]) {
		/* First boot after the update: seed the list in RAM. It is
		 * written on its first change. */
		strncpy(saved[0].ssid, legacy_ssid, sizeof(saved[0].ssid) - 1);
		strncpy(saved[0].pass, legacy_pass, sizeof(saved[0].pass) - 1);
	}
	LOG_INF("%d saved network(s)", saved_count());
	return rc;
}

/* Save a network as the most recent one: new, or an existing name with a
 * possibly new password. The oldest drops off a full list. */
static void saved_add(const char *ssid, const char *pass)
{
	struct saved_net e = {0};

	strncpy(e.ssid, ssid, sizeof(e.ssid) - 1);
	strncpy(e.pass, pass, sizeof(e.pass) - 1);

	k_mutex_lock(&saved_mutex, K_FOREVER);
	int i = saved_find(e.ssid);

	if (i < 0) {
		i = MIN(saved_count(), SAVED_MAX - 1);
		if (saved[i].ssid[0]) {
			LOG_INF("Forgetting %s (list full)", saved[i].ssid);
		}
	}
	saved_move_front(i, &e);
	saved_persist();
	k_mutex_unlock(&saved_mutex);
	LOG_INF("Saved network %s", e.ssid);
}

/* After a successful connection: that network is tried first next boot.
 * Writes flash only when the order changes (i.e. the device moved). */
static void saved_promote(const char *ssid)
{
	k_mutex_lock(&saved_mutex, K_FOREVER);
	int i = saved_find(ssid);

	if (i > 0) {
		struct saved_net e = saved[i];

		saved_move_front(i, &e);
		saved_persist();
	}
	k_mutex_unlock(&saved_mutex);
}

static void saved_remove(int i)
{
	k_mutex_lock(&saved_mutex, K_FOREVER);
	int n = saved_count();

	if ((i >= 0) && (i < n)) {
		LOG_INF("Forgetting %s", saved[i].ssid);
		for (int k = i; k < n - 1; k++) {
			saved[k] = saved[k + 1];
		}
		memset(&saved[n - 1], 0, sizeof(saved[n - 1]));
		saved_persist();
	}
	k_mutex_unlock(&saved_mutex);
}

static void creds_erase(void)
{
	k_mutex_lock(&saved_mutex, K_FOREVER);
	memset(saved, 0, sizeof(saved));
	(void)settings_delete("wifi/list");
	(void)settings_delete("wifi/ssid");
	(void)settings_delete("wifi/pass");
	k_mutex_unlock(&saved_mutex);
	LOG_INF("All saved networks erased");
}

/* =========================================================================
 * State management
 * ========================================================================= */

static wifi_prov_cb_t state_cb;
static enum wifi_prov_state prov_state = WIFI_PROV_IDLE;

static char ip_str[NET_IPV4_ADDR_LEN];
static char ip6_str[NET_IPV6_ADDR_LEN];
static char ssid_cur[33];

static void set_state(enum wifi_prov_state s, const char *info)
{
	prov_state = s;
	if (state_cb) {
		state_cb(s, info ? info : "");
	}
}

/* =========================================================================
 * Net management event callbacks
 * ========================================================================= */

#define NET_EVENT_WIFI_MASK                                                    \
	(NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT |    \
	 NET_EVENT_WIFI_AP_ENABLE_RESULT | NET_EVENT_WIFI_AP_STA_CONNECTED |   \
	 NET_EVENT_WIFI_AP_STA_DISCONNECTED | NET_EVENT_WIFI_SCAN_RESULT |    \
	 NET_EVENT_WIFI_SCAN_DONE)

static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback ipv4_cb;
static struct net_mgmt_event_callback ipv6_cb;

static K_SEM_DEFINE(sem_wifi_connected, 0, 1);
static K_SEM_DEFINE(sem_ip_ready, 0, 1);
static K_SEM_DEFINE(sem_ip6_ready, 0, 1);

static void set_default_iface(struct net_if *iface, const char *reason)
{
	if (!iface) {
		return;
	}

	if (net_if_get_default() == iface) {
		return;
	}

	net_if_set_default(iface);
	LOG_INF("Default iface -> %d (%s)",
		net_if_get_by_iface(iface), reason);
}

/* =========================================================================
 * STA auto-reconnect
 *
 * Without this, a router reboot is terminal: the disconnect event cleared
 * SYS_FLAG_WIFI_READY and tore down the TLS session, but sta_connect() was
 * only ever called from the one-shot boot/portal paths, so nothing re-issued
 * NET_REQUEST_WIFI_CONNECT. The LLSS thread then blocked forever on
 * SYS_FLAG_WIFI_READY while the UI promised "reconectando...".
 *
 * The WiFi supervisor thread (end of this file) owns every radio transition
 * after the first boot attempt:
 * - saved network unreachable: retry it, 2 s doubling to 60 s between
 *   attempts. A router reboot, or a power cut that brings the device up before
 *   the router, must not end in setup mode, so the setup AP only opens after
 *   CONFIG_WIFI_PROV_AP_AFTER_S without a connection;
 * - setup AP up: every CONFIG_WIFI_PROV_AP_RETRY_S, if nobody is on the AP,
 *   close it and try the saved network once (the radio can't run AP + STA
 *   together), reopening the AP if that fails. A unit stranded in setup mode
 *   comes back on its own when its network returns.
 *
 * A thread, not the system workqueue, because sta_connect() blocks for up to
 * ~60 s (association + DHCP/SLAAC waits). It reuses sta_connect() wholesale so
 * the state transitions, default-iface selection and IP waits stay in exactly
 * one place.
 * ========================================================================= */

#define RECONNECT_BASE_S 2U
#define RECONNECT_MAX_S  60U

/* Credentials cached from the last sta_connect() so the reconnect thread never
 * has to touch NVS (flash reads need an internal-DRAM destination — see memory
 * note project_nvs_rtc_buffer_nomem). .bss, not PSRAM. */
static char sta_ssid[33];
static char sta_pass[65];

static atomic_t sta_link_up = ATOMIC_INIT(0);
static K_SEM_DEFINE(sem_reconnect, 0, 1);

/* Set for the whole setup-AP session, including its saved-network checks:
 * STA-side events then leave the state alone and don't kick a reconnect,
 * because the supervisor is driving the radio. */
static atomic_t ap_mode = ATOMIC_INIT(0);
/* The AP is up because the saved network failed (vs first setup / manual). */
static atomic_t ap_recovery = ATOMIC_INIT(0);
/* Manual or first-setup request for the AP, consumed by the supervisor. */
static atomic_t ap_requested = ATOMIC_INIT(0);
/* Phones/laptops currently on the setup AP: don't pull it from under them. */
static atomic_t ap_clients = ATOMIC_INIT(0);
/* The app found no service through the joined network (wifi_prov_network_
 * unusable): the supervisor tries the other saved networks in sight. */
static atomic_t switch_requested = ATOMIC_INIT(0);

/* sta_connect() drives shared state (ssid_cur, ip_str, the association/IP
 * semaphores), so the boot path and the reconnect thread must not run it
 * concurrently — a disconnect arriving during the boot connect would otherwise
 * have both in flight at once. */
static K_MUTEX_DEFINE(sta_connect_mutex);

static int sta_connect(const char *ssid, const char *pass);

/* =========================================================================
 * Scan
 *
 * Results feed the setup page (the strongest few, as choices) and the choice
 * of saved network to join. The ESP32 driver puts the radio in STA mode to
 * scan (CONFIG_ESP32_WIFI_AP_STA_MODE is off), which would take the setup AP
 * down, so scans run only while the AP is closed: before it opens and during
 * its periodic checks. The page shows the result of the last one.
 * ========================================================================= */

#define SCAN_KEEP CONFIG_WIFI_PROV_SCAN_KEEP

struct scan_ap {
	char ssid[33];
	int8_t rssi;
	bool secured;
};

/* Filled by the event handler during a scan... */
static struct scan_ap scan_tmp[SCAN_KEEP] WIFI_PROV_PSRAM("scan_tmp");
static int scan_tmp_n;
/* ...and published here when it ends. Read by the portal thread, which only
 * runs while no scan can (the AP is up). */
static struct scan_ap scan_list[SCAN_KEEP] WIFI_PROV_PSRAM("scan_list");
static int scan_n;

static struct k_spinlock scan_lock;
static atomic_t scan_active = ATOMIC_INIT(0);
static K_SEM_DEFINE(sem_scan_done, 0, 1);

/* Keep the SCAN_KEEP strongest distinct SSIDs, strongest first. A network
 * with several access points shows once, at its best signal. */
static void scan_insert(const struct wifi_scan_result *r)
{
	if ((r->ssid_length == 0U) || (r->ssid_length > 32U)) {
		return; /* hidden network */
	}

	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	int at = -1;

	for (int i = 0; i < scan_tmp_n; i++) {
		if ((strlen(scan_tmp[i].ssid) == r->ssid_length) &&
		    (memcmp(scan_tmp[i].ssid, r->ssid, r->ssid_length) == 0)) {
			at = i;
			break;
		}
	}
	if (at >= 0) {
		if (r->rssi <= scan_tmp[at].rssi) {
			k_spin_unlock(&scan_lock, key);
			return;
		}
		/* Stronger AP of a listed network: take it out, reinsert. */
		for (int k = at; k < scan_tmp_n - 1; k++) {
			scan_tmp[k] = scan_tmp[k + 1];
		}
		scan_tmp_n--;
	}

	int pos = scan_tmp_n;

	while ((pos > 0) && (scan_tmp[pos - 1].rssi < r->rssi)) {
		pos--;
	}
	if (pos < SCAN_KEEP) {
		int last = MIN(scan_tmp_n, SCAN_KEEP - 1);

		for (int k = last; k > pos; k--) {
			scan_tmp[k] = scan_tmp[k - 1];
		}
		memset(&scan_tmp[pos], 0, sizeof(scan_tmp[pos]));
		memcpy(scan_tmp[pos].ssid, r->ssid, r->ssid_length);
		scan_tmp[pos].rssi = r->rssi;
		scan_tmp[pos].secured = (r->security != WIFI_SECURITY_TYPE_NONE);
		if (scan_tmp_n < SCAN_KEEP) {
			scan_tmp_n++;
		}
	}
	k_spin_unlock(&scan_lock, key);
}

static bool scan_has(const char *ssid)
{
	for (int i = 0; i < scan_n; i++) {
		if (strcmp(scan_list[i].ssid, ssid) == 0) {
			return true;
		}
	}
	return false;
}

static void wifi_event_handler(struct net_mgmt_event_callback *cb,
				uint64_t mgmt_event, struct net_if *iface)
{
	switch (mgmt_event) {
	case NET_EVENT_WIFI_CONNECT_RESULT: {
		const struct wifi_status *st =
			(const struct wifi_status *)cb->info;
		if (st && st->status == 0) {
			LOG_INF("WiFi STA connected: %s", ssid_cur);
			atomic_set(&sta_link_up, 1);
		} else {
			LOG_WRN("WiFi connection failed: %d",
				st ? st->status : -1);
			atomic_set(&sta_link_up, 0);
		}
		k_sem_give(&sem_wifi_connected);
		break;
	}
	case NET_EVENT_WIFI_DISCONNECT_RESULT:
		LOG_WRN("WiFi STA disconnected");
		atomic_set(&sta_link_up, 0);
		/* During the setup-AP session the supervisor owns the radio
		 * (it disconnects the STA itself, and its saved-network checks
		 * can fail): leave the state and the reconnect alone. */
		if (atomic_get(&ap_mode)) {
			break;
		}
		set_state(WIFI_PROV_DISCONNECTED, ssid_cur);
		if (have_saved()) {
			k_sem_give(&sem_reconnect);
		}
		break;
	case NET_EVENT_WIFI_AP_ENABLE_RESULT:
		LOG_INF("WiFi AP enabled: %s", ssid_cur);
		set_state(WIFI_PROV_AP_ACTIVE, ssid_cur);
		break;
	case NET_EVENT_WIFI_AP_STA_CONNECTED:
		atomic_inc(&ap_clients);
		LOG_INF("Client connected to AP (%d)", (int)atomic_get(&ap_clients));
		break;
	case NET_EVENT_WIFI_AP_STA_DISCONNECTED:
		if (atomic_get(&ap_clients) > 0) {
			atomic_dec(&ap_clients);
		}
		LOG_INF("Client left AP (%d)", (int)atomic_get(&ap_clients));
		break;
	case NET_EVENT_WIFI_SCAN_RESULT:
		if (atomic_get(&scan_active) && (cb->info != NULL)) {
			scan_insert((const struct wifi_scan_result *)cb->info);
		}
		break;
	case NET_EVENT_WIFI_SCAN_DONE:
		k_sem_give(&sem_scan_done);
		break;
	default:
		break;
	}
}

/* Publish the app-level CONNECTED state (which sets SYS_FLAG_WIFI_READY via the
 * state callback and releases the LLSS thread) the moment we hold a usable IP
 * while associated. Holding an IP — not the bare L2 association — is the real
 * "the process can go on" edge, and it may arrive by ANY path: boot sta_connect,
 * a reconnect retry, or a DHCP lease that lands *after* sta_connect already gave
 * up its bounded IP wait. Resilient to the address family the network offers:
 * v4-only, v6-only or dual-stack — whichever we have is published. Server
 * reachability is a separate, higher layer tested by the LLSS thread using
 * whatever connectivity exists at request time.
 *
 * Runs from the net_mgmt callback context (same as the ipv6 re-fire it
 * replaces). Guarded so it never fires for the provisioning-AP iface's own
 * address, nor before the STA link is actually associated. */
/* A global IPv6 address is still in DAD and none is usable yet. Connecting
 * then breaks: Zephyr's TCP takes "::" as the local address of a connection
 * to a global IPv6 destination and keeps it, so it never matches the
 * SYN-ACKs and times out (CONNECT_TIMEOUT, 10 s). The kept DHCP lease made
 * IPv4 fast enough to land inside DAD. Same readiness rule as conn_mgr. */
static bool sta_ipv6_in_dad(void)
{
	struct net_if *iface = net_if_get_wifi_sta();
	struct net_if *pref_iface;

	if (iface == NULL) {
		return false;
	}
	pref_iface = iface;
	return (net_if_ipv6_get_global_addr(NET_ADDR_TENTATIVE, &iface) != NULL) &&
	       (net_if_ipv6_get_global_addr(NET_ADDR_PREFERRED, &pref_iface) == NULL);
}

static void sta_publish_connected(void)
{
	char combined[NET_IPV4_ADDR_LEN + 3 + NET_IPV6_ADDR_LEN];

	if (!atomic_get(&sta_link_up) || atomic_get(&ap_mode)) {
		return;
	}
	if (!ip_str[0] && !ip6_str[0]) {
		return;
	}
	if (sta_ipv6_in_dad()) {
		/* ipv6_event_handler publishes at the DAD result. */
		LOG_INF("IPv6 address in DAD: holding CONNECTED until it ends");
		return;
	}

	if (ip_str[0] && ip6_str[0]) {
		snprintf(combined, sizeof(combined), "%s / %s", ip_str, ip6_str);
	} else {
		snprintf(combined, sizeof(combined), "%s",
			 ip_str[0] ? ip_str : ip6_str);
	}

	set_state(WIFI_PROV_CONNECTED, combined);
}

static void ipv4_event_handler(struct net_mgmt_event_callback *cb,
				uint64_t mgmt_event, struct net_if *iface)
{
	ARG_UNUSED(cb);

	if (mgmt_event != NET_EVENT_IPV4_ADDR_ADD) {
		return;
	}

	struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;

	if (ipv4 && ipv4->unicast[0].ipv4.is_used) {
		set_default_iface(iface, "IPv4 address ready");
		net_addr_ntop(AF_INET,
			      &ipv4->unicast[0].ipv4.address.in_addr,
			      ip_str, sizeof(ip_str));
		LOG_INF("Got IPv4: %s", ip_str);
		ensure_dns_context_active(iface);
		k_sem_give(&sem_ip_ready);
		sta_publish_connected();
	}
}

static void ipv6_event_handler(struct net_mgmt_event_callback *cb,
				uint64_t mgmt_event, struct net_if *iface)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(mgmt_event); /* ADDR_ADD, DAD_SUCCEED or DAD_FAILED */

	struct net_if_ipv6 *ipv6 = iface->config.ip.ipv6;

	if (!ipv6) {
		return;
	}

	/* Walk unicast addresses looking for a preferred global address:
	 * a tentative one (in DAD) cannot be a source address yet. */
	for (int32_t i = 0; i < NET_IF_MAX_IPV6_ADDR; i++) {
		if (!ipv6->unicast[i].is_used ||
		    (ipv6->unicast[i].addr_state != NET_ADDR_PREFERRED)) {
			continue;
		}
		const struct in6_addr *a =
			&ipv6->unicast[i].address.in6_addr;

		if (!net_ipv6_is_global_addr(a)) {
			continue; /* skip link-local / loopback */
		}

		set_default_iface(iface, "IPv6 global address ready");
		net_addr_ntop(AF_INET6, a, ip6_str, sizeof(ip6_str));
		LOG_INF("Got IPv6 (SLAAC): %s", ip6_str);

		k_sem_give(&sem_ip6_ready);

		/* Publishes CONNECTED on the first usable IP and also refreshes
		 * the UI string when IPv6 arrives late on an already-up link. */
		sta_publish_connected();
		return;
	}

	/* No usable global address: DAD still running (wait for its result)
	 * or failed (the address is gone, so IPv4 goes ahead alone). */
	sta_publish_connected();
}

/* =========================================================================
 * STA connection
 * ========================================================================= */

static int sta_connect(const char *ssid, const char *pass)
{
	struct net_if *iface = net_if_get_wifi_sta();

	if (!iface) {
		iface = net_if_get_default();
	}

	set_default_iface(iface, "STA connect start");
	/* After a deep sleep: let DHCP ask for the address it had (INIT-REBOOT,
	 * no start delay) instead of starting over with a DISCOVER. */
	lease_cache_before_connect(iface, ssid);

	strncpy(ssid_cur, ssid, sizeof(ssid_cur) - 1);
	set_state(WIFI_PROV_CONNECTING, ssid);

	/* The network being tried, for the logs and the setup screen. */
	strncpy(sta_ssid, ssid, sizeof(sta_ssid) - 1);
	sta_ssid[sizeof(sta_ssid) - 1] = '\0';
	strncpy(sta_pass, pass ? pass : "", sizeof(sta_pass) - 1);
	sta_pass[sizeof(sta_pass) - 1] = '\0';

	k_sem_reset(&sem_wifi_connected);
	k_sem_reset(&sem_ip_ready);
	k_sem_reset(&sem_ip6_ready);
	ip_str[0]  = '\0';
	ip6_str[0] = '\0';

	struct wifi_connect_req_params params = {
		.ssid = (const uint8_t *)ssid,
		.ssid_length = strlen(ssid),
		.security = (pass && strlen(pass) > 0)
				    ? WIFI_SECURITY_TYPE_PSK
				    : WIFI_SECURITY_TYPE_NONE,
		.channel = WIFI_CHANNEL_ANY,
		.band = WIFI_FREQ_BAND_2_4_GHZ,
		.mfp = WIFI_MFP_OPTIONAL,
	};

	if (params.security == WIFI_SECURITY_TYPE_PSK) {
		params.psk = (const uint8_t *)pass;
		params.psk_length = strlen(pass);
	}

	int32_t ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params,
			   sizeof(params));
	if (ret) {
		LOG_ERR("NET_REQUEST_WIFI_CONNECT: %d", ret);
		return ret;
	}

	if (k_sem_take(&sem_wifi_connected, K_SECONDS(30)) != 0) {
		LOG_WRN("WiFi association timeout");
		return -ETIMEDOUT;
	}

	/* The CONNECT_RESULT handler gives sem_wifi_connected on failure too.
	 * The ESP32 driver does not retry by itself (ESP32_WIFI_STA_RECONNECT
	 * is off in the board conf), so after a failed result no address can
	 * arrive: return now
	 * and let the caller retry, instead of sitting out the 25 s IP wait.
	 * That wait cost 25 s on every cold boot, whose first attempt fails. */
	if (!atomic_get(&sta_link_up)) {
		return -ECONNREFUSED;
	}

	/* Wait until we have *at least one* family of address — IPv4 via DHCP
	 * or IPv6 via SLAAC, whichever arrives first.  Network might be
	 * IPv4-only, IPv6-only, or dual-stack; we don't know in advance and
	 * we don't want to insist on the missing one.  After the first family
	 * is up, we give the second a short grace window but proceed either
	 * way. */
	struct k_poll_event ip_events[2];

	k_poll_event_init(&ip_events[0], K_POLL_TYPE_SEM_AVAILABLE,
			  K_POLL_MODE_NOTIFY_ONLY, &sem_ip_ready);
	k_poll_event_init(&ip_events[1], K_POLL_TYPE_SEM_AVAILABLE,
			  K_POLL_MODE_NOTIFY_ONLY, &sem_ip6_ready);

	LOG_INF("Waiting for first IP (v4 or v6) up to 25 s...");
	if (k_poll(ip_events, ARRAY_SIZE(ip_events), K_SECONDS(25)) < 0) {
		LOG_WRN("No IP after 25 s — aborting");
		return -ETIMEDOUT;
	}

	bool got_v4 = (ip_events[0].state == K_POLL_STATE_SEM_AVAILABLE);
	bool got_v6 = (ip_events[1].state == K_POLL_STATE_SEM_AVAILABLE);

	if (got_v4) {
		k_sem_take(&sem_ip_ready, K_NO_WAIT);
	}
	if (got_v6) {
		k_sem_take(&sem_ip6_ready, K_NO_WAIT);
	}

	/* Go with what is there: the other family may come later, and the
	 * LLSS client only connects over a family that has an address. */
	LOG_INF("Got %s", got_v4 ? (got_v6 ? "v4+v6" : "v4") : "v6");

	log_dns_servers();

	/* Build status string from whichever address strings are populated. */
	char combined[NET_IPV4_ADDR_LEN + 3 + NET_IPV6_ADDR_LEN];

	if (ip_str[0] && ip6_str[0]) {
		snprintf(combined, sizeof(combined), "%s / %s", ip_str, ip6_str);
	} else if (ip_str[0]) {
		snprintf(combined, sizeof(combined), "%s", ip_str);
	} else if (ip6_str[0]) {
		snprintf(combined, sizeof(combined), "%s", ip6_str);
	} else {
		/* Defensive — k_poll said something fired but neither address
		 * string is populated.  Could happen if the event handler set
		 * a sem before writing the string; treat as failure. */
		LOG_WRN("IP event fired but no address string set");
		return -ENONET;
	}

	set_state(WIFI_PROV_CONNECTED, combined);
	return 0;
}

/* Drop a STA association (or a half-finished attempt) before trying another
 * network: the driver refuses a connect while it is connecting/connected. */
static void sta_drop_link(void)
{
	if (atomic_get(&sta_link_up)) {
		struct net_if *sta = net_if_get_wifi_sta();

		(void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT,
			       sta ? sta : net_if_get_default(), NULL, 0);
		atomic_set(&sta_link_up, 0);
	}
}

/* Scan and publish the result in scan_list. The STA must not be in use and
 * the AP must be down (the scan switches the radio to STA mode). Callers
 * hold sta_connect_mutex. On failure scan_list keeps the previous result. */
static int wifi_scan(void)
{
	struct net_if *iface = net_if_get_wifi_sta();
	struct wifi_scan_params params = {
		.scan_type = WIFI_SCAN_TYPE_ACTIVE,
	};
	k_spinlock_key_t key;

	if (!iface) {
		iface = net_if_get_default();
	}

	key = k_spin_lock(&scan_lock);
	scan_tmp_n = 0;
	k_spin_unlock(&scan_lock, key);
	k_sem_reset(&sem_scan_done);
	atomic_set(&scan_active, 1);

	int rc = net_mgmt(NET_REQUEST_WIFI_SCAN, iface, &params, sizeof(params));

	if (rc) {
		/* Right after a disconnect the driver may still be leaving
		 * the network and refuse to scan: once more, a second later. */
		k_msleep(1000);
		rc = net_mgmt(NET_REQUEST_WIFI_SCAN, iface, &params, sizeof(params));
	}
	if (rc) {
		atomic_set(&scan_active, 0);
		LOG_WRN("Scan request failed: %d", rc);
		return rc;
	}
	if (k_sem_take(&sem_scan_done,
		       K_MSEC(CONFIG_WIFI_PROV_SCAN_TIMEOUT_MS)) != 0) {
		LOG_WRN("Scan did not finish; using what arrived");
	}
	atomic_set(&scan_active, 0);

	key = k_spin_lock(&scan_lock);
	memcpy(scan_list, scan_tmp, sizeof(scan_list));
	scan_n = scan_tmp_n;
	k_spin_unlock(&scan_lock, key);

	LOG_INF("Scan: %d network(s)%s%s", scan_n, scan_n ? ", strongest " : "",
		scan_n ? scan_list[0].ssid : "");
	return 0;
}

/* Join one of the saved networks. Caller holds sta_connect_mutex.
 *
 * try_last_first: try entry 0 (the network last joined) before scanning. That
 * is the boot and router-reboot case, and costs no scan when it works.
 * skip: an SSID just tried and failed, not to retry (may be NULL).
 *
 * Then scan, and try the saved networks in sight, strongest first, then the
 * other saved ones (a hidden network never shows in a scan). The network
 * that works becomes entry 0. */
static int sta_connect_saved(bool try_last_first, const char *skip,
			     bool sight_only)
{
	/* Static: one caller at a time (sta_connect_mutex), and the stacks
	 * this runs on (main, supervisor) are small. */
	static struct saved_net e WIFI_PROV_PSRAM("cand_e");
	static struct saved_net cand[SAVED_MAX] WIFI_PROV_PSRAM("cand");
	int rc = -ENOENT;
	char tried[33] = "";

	if (try_last_first && saved_get(0, &e)) {
		rc = sta_connect(e.ssid, e.pass);
		if (rc == 0) {
			return 0;
		}
		strncpy(tried, e.ssid, sizeof(tried) - 1);
	}

	sta_drop_link();
	(void)wifi_scan();

	/* Order: in sight by signal, then the rest in list order. */
	int order[SAVED_MAX];
	int n = 0;
	bool used[SAVED_MAX] = {false};

	k_mutex_lock(&saved_mutex, K_FOREVER);
	int count = saved_count();

	for (int s = 0; s < scan_n; s++) {
		int i = saved_find(scan_list[s].ssid);

		if ((i >= 0) && !used[i]) {
			used[i] = true;
			order[n++] = i;
		}
	}
	int in_sight = n;

	for (int i = 0; i < count; i++) {
		if (!used[i]) {
			order[n++] = i;
		}
	}
	/* Copy out the entries: the indices are only valid under the lock. */
	for (int k = 0; k < n; k++) {
		cand[k] = saved[order[k]];
	}
	k_mutex_unlock(&saved_mutex);

	LOG_INF("%d of %d saved network(s) in sight", in_sight, count);

	if (sight_only) {
		n = in_sight;
	}
	for (int k = 0; k < n; k++) {
		if ((strcmp(cand[k].ssid, tried) == 0) ||
		    ((skip != NULL) && (strcmp(cand[k].ssid, skip) == 0))) {
			continue;
		}
		sta_drop_link();
		rc = sta_connect(cand[k].ssid, cand[k].pass);
		if (rc == 0) {
			saved_promote(cand[k].ssid);
			return 0;
		}
	}
	/* Leave sta_ssid naming the most recent network for the setup screen. */
	if (saved_get(0, &e)) {
		strncpy(sta_ssid, e.ssid, sizeof(sta_ssid) - 1);
	}
	return rc;
}


/* =========================================================================
 * AP mode + DHCP server
 * ========================================================================= */

#define AP_IP_STR   WIFI_PROV_AP_IP
#define AP_MASK_STR "255.255.255.0"
#define AP_POOL_STR "192.168.4.11"

static int ap_enable(const char *ssid)
{
	struct net_if *iface = net_if_get_wifi_sap();

	if (!iface) {
		iface = net_if_get_default();
	}

	struct in_addr addr, mask, pool;

	net_addr_pton(AF_INET, AP_IP_STR, &addr);
	net_addr_pton(AF_INET, AP_MASK_STR, &mask);
	net_addr_pton(AF_INET, AP_POOL_STR, &pool);

	/* Without AP+STA the AP shares the STA's iface, which holds a single
	 * IPv4 address. Leaving a network on our own request (sta_drop_link)
	 * doesn't stop the DHCP client in the driver, so the lease stayed on
	 * it: 192.168.4.1 didn't fit, the DHCP server refused a pool outside
	 * the iface's subnet, and phones joined the setup AP with no address.
	 * Give the lease back first; the driver restarts DHCP on the next
	 * STA connect. */
	net_dhcpv4_stop(iface);

	if (net_if_ipv4_addr_add(iface, &addr, NET_ADDR_MANUAL, 0) == NULL) {
		LOG_ERR("AP: could not set " AP_IP_STR);
		return -ENOMEM;
	}
	net_if_ipv4_set_gw(iface, &addr);
	net_if_ipv4_set_netmask_by_addr(iface, &addr, &mask);

	strncpy(ssid_cur, ssid, sizeof(ssid_cur) - 1);

	struct wifi_connect_req_params ap_params = {
		.ssid = (const uint8_t *)ssid,
		.ssid_length = strlen(ssid),
		.security = WIFI_SECURITY_TYPE_NONE,
		.channel = 1,
		.band = WIFI_FREQ_BAND_2_4_GHZ,
	};

	int32_t ret = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, iface, &ap_params,
			   sizeof(ap_params));
	if (ret) {
		LOG_ERR("NET_REQUEST_WIFI_AP_ENABLE: %d", ret);
		return ret;
	}

	set_default_iface(iface, "AP provisioning start");
	ret = net_dhcpv4_server_start(iface, &pool);
	if (ret != 0) {
		LOG_ERR("AP: DHCP server did not start: %d", ret);
	}
	return 0;
}

static void ap_disable(void)
{
	struct net_if *iface = net_if_get_wifi_sap();

	if (!iface) {
		iface = net_if_get_default();
	}

	net_dhcpv4_server_stop(iface);
	net_mgmt(NET_REQUEST_WIFI_AP_DISABLE, iface, NULL, 0);

	/* Drop the manually-bound 192.168.4.1 so a later ap_enable() can
	 * net_if_ipv4_addr_add() it again without a duplicate-add failure
	 * that leaves the SAP iface without a usable IPv4 stack.  Silently
	 * tolerate "not there" — we may be called from a state where the
	 * binding was already removed (or never existed). */
	struct in_addr addr;

	if (net_addr_pton(AF_INET, AP_IP_STR, &addr) == 0) {
		(void)net_if_ipv4_addr_rm(iface, &addr);
	}

	k_msleep(500);
}

/* =========================================================================
 * Captive portal HTTP server (raw TCP, port 80)
 * ========================================================================= */

/* The setup page, built per request: the strongest networks from the last
 * scan as choices, a field for any other name, the password, and the saved
 * networks with a button to forget each. Portuguese with accents: the phone
 * renders it, not the panel. */

static const char HTTP_OK_HTML[] =
	"HTTP/1.1 200 OK\r\n"
	"Content-Type: text/html; charset=utf-8\r\n"
	"Cache-Control: no-store\r\n"
	"Connection: close\r\n"
	"\r\n";

static const char PAGE_HEAD[] =
	"<!DOCTYPE html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	"<title>Configurar Wi-Fi</title><style>"
	"body{font-family:sans-serif;max-width:420px;margin:24px auto;padding:0 16px;"
	"background:#f5f5f5;color:#222}"
	"h1{font-size:1.4em}h2{font-size:1.1em;margin-top:28px}"
	".net{display:flex;align-items:center;gap:10px;background:#fff;border:1px solid #ccc;"
	"border-radius:6px;padding:12px;margin:6px 0;font-size:1.05em}"
	".net input[type=radio]{width:20px;height:20px;margin:0}"
	".net .n{flex:1;overflow-wrap:anywhere}.sig{color:#555;letter-spacing:-2px}"
	"input[type=text],input[type=password]{width:100%;padding:10px;margin:6px 0;"
	"box-sizing:border-box;border:1px solid #ccc;border-radius:4px;font-size:1em}"
	"button{width:100%;padding:12px;background:#2196F3;color:#fff;border:none;"
	"border-radius:4px;font-size:1em;margin-top:10px}"
	".err{background:#fdecea;border:1px solid #e57373;padding:10px;border-radius:6px}"
	".muted{color:#666;font-size:.9em}"
	".saved{display:flex;align-items:center;gap:10px;background:#fff;border:1px solid #ccc;"
	"border-radius:6px;padding:8px 12px;margin:6px 0}"
	".saved span{flex:1;overflow-wrap:anywhere}"
	".saved button{width:auto;margin:0;padding:6px 12px;background:#e53935}"
	"</style></head><body><h1>Configurar Wi-Fi</h1>";

static const char OK_HEAD[] =
	"<!DOCTYPE html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	"<title>Salvo</title></head>"
	"<body style=\"font-family:sans-serif;max-width:420px;margin:24px auto;padding:0 16px\">"
	"<h1>Salvo!</h1><p>Conectando em <b>";

static const char REDIRECT_RESPONSE[] =
	"HTTP/1.1 302 Found\r\n"
	"Location: http://" WIFI_PROV_AP_IP "/\r\n"
	"Connection: close\r\n"
	"\r\n";

/* The device's own setup AP name, "LLSS-" + the last 3 MAC bytes. */
static char ap_ssid_buf[33];

static volatile bool portal_got_creds;
/* "Sair" on the page: close the AP and rejoin a saved network now, instead
 * of at the next periodic check (e.g. after only forgetting a network). */
static volatile bool portal_leave;
static char portal_ssid[33];
static char portal_pass[65];
/* A network chosen on the page that was in sight but refused the
 * connection (most likely a wrong password); shown on the page. */
static char portal_fail_ssid[33];

/* Buffered writer for the response (portal thread only). */
static char out_buf[512] WIFI_PROV_PSRAM("out_buf");
static size_t out_len;
static int out_fd = -1;

static void out_flush(void)
{
	size_t off = 0;

	while (off < out_len) {
		ssize_t r = zsock_send(out_fd, out_buf + off, out_len - off, 0);

		if (r <= 0) {
			break;
		}
		off += (size_t)r;
	}
	out_len = 0;
}

static void out_str(const char *str)
{
	while (*str != '\0') {
		if (out_len == sizeof(out_buf)) {
			out_flush();
		}
		out_buf[out_len++] = *str++;
	}
}

/* Text from the air (SSIDs) goes through here: any nearby AP can name
 * itself "<script>...". */
static void out_esc(const char *str)
{
	char one[2] = {0, 0};

	for (; *str != '\0'; str++) {
		switch (*str) {
		case '&':  out_str("&amp;");  break;
		case '<':  out_str("&lt;");   break;
		case '>':  out_str("&gt;");   break;
		case '"':  out_str("&quot;"); break;
		case '\'': out_str("&#39;");  break;
		default:
			one[0] = *str;
			out_str(one);
			break;
		}
	}
}

static const char *signal_bars(int8_t rssi)
{
	if (rssi >= -55) {
		return "\xe2\x96\x82\xe2\x96\x84\xe2\x96\x86\xe2\x96\x88"; /* ▂▄▆█ */
	}
	if (rssi >= -67) {
		return "\xe2\x96\x82\xe2\x96\x84\xe2\x96\x86";
	}
	if (rssi >= -78) {
		return "\xe2\x96\x82\xe2\x96\x84";
	}
	return "\xe2\x96\x82";
}

static void send_form(int client)
{
	char num[24];
	int shown = MIN(scan_n, CONFIG_WIFI_PROV_SCAN_SHOW);

	out_fd = client;
	out_len = 0;
	out_str(HTTP_OK_HTML);
	out_str(PAGE_HEAD);

	if (portal_fail_ssid[0] != '\0') {
		out_str("<p class=\"err\">N\xc3\xa3o foi poss\xc3\xadvel conectar em <b>");
		out_esc(portal_fail_ssid);
		out_str("</b>. Confira a senha e tente de novo.</p>");
	}

	out_str("<form method=\"POST\" action=\"/wifi\"><p>Escolha a rede:</p>");
	for (int i = 0; i < shown; i++) {
		out_str("<label class=\"net\"><input type=\"radio\" name=\"ssid\" required value=\"");
		out_esc(scan_list[i].ssid);
		out_str("\"><span class=\"n\">");
		out_esc(scan_list[i].ssid);
		out_str("</span><span class=\"sig\">");
		out_str(signal_bars(scan_list[i].rssi));
		out_str("</span>");
		out_str(scan_list[i].secured ? "\xf0\x9f\x94\x92" : ""); /* 🔒 */
		out_str("</label>");
	}
	if (shown == 0) {
		out_str("<p class=\"muted\">Nenhuma rede encontrada por perto. "
			"Digite o nome abaixo.</p>");
	}
	out_str("<label class=\"net\"><input type=\"radio\" name=\"ssid\" required value=\"\"");
	out_str((shown == 0) ? " checked" : "");
	out_str("><span class=\"n\">Outra rede (digite o nome):"
		"<input type=\"text\" name=\"other\" maxlength=\"32\" autocomplete=\"off\" "
		"autocapitalize=\"none\"></span></label>"
		"<label>Senha:</label>"
		"<input name=\"password\" type=\"password\" maxlength=\"64\">"
		"<button type=\"submit\">Salvar e conectar</button></form>");

	int n = saved_count();

	snprintf(num, sizeof(num), " (%d de %d)", n, SAVED_MAX);
	out_str("<h2>Redes salvas");
	out_str(num);
	out_str("</h2>");
	if (n == 0) {
		out_str("<p class=\"muted\">Nenhuma ainda.</p>");
	}
	for (int i = 0; i < n; i++) {
		struct saved_net e;

		if (!saved_get(i, &e)) {
			break;
		}
		snprintf(num, sizeof(num), "%d", i);
		out_str("<form class=\"saved\" method=\"POST\" action=\"/forget\"><span>");
		out_esc(e.ssid);
		out_str("</span><input type=\"hidden\" name=\"i\" value=\"");
		out_str(num);
		out_str("\"><button type=\"submit\">Esquecer</button></form>");
	}
	out_str("<p class=\"muted\">O dispositivo lembra at\xc3\xa9 ");
	snprintf(num, sizeof(num), "%d", SAVED_MAX);
	out_str(num);
	out_str(" redes e entra sozinho na que estiver por perto. Com a lista cheia, "
		"salvar uma nova esquece a mais antiga. D\xc3\xa1 para salvar uma rede "
		"que n\xc3\xa3o est\xc3\xa1 por perto (a da escola, por exemplo): "
		"ela fica guardada para quando chegar l\xc3\xa1.</p>");
	if (n > 0) {
		out_str("<form method=\"POST\" action=\"/leave\">"
			"<button type=\"submit\" style=\"background:#555\">"
			"Sair e voltar \xc3\xa0s redes salvas</button></form>");
	}
	out_str("</body></html>");
	out_flush();
}

static void send_saved(int client, const char *ssid)
{
	out_fd = client;
	out_len = 0;
	out_str(HTTP_OK_HTML);
	out_str(OK_HEAD);
	out_esc(ssid);
	out_str("</b>. Esta rede (");
	out_esc(ap_ssid_buf);
	out_str(") vai fechar.</p><p>Se a rede n\xc3\xa3o estiver por perto, ela fica "
		"salva e o dispositivo volta para uma das outras redes salvas.</p>"
		"</body></html>");
	out_flush();
}

static void url_decode(char *str)
{
	char *d = str;

	while (*str) {
		if (*str == '+') {
			*d++ = ' ';
			str++;
		} else if (*str == '%' && isxdigit((uint8_t)str[1]) &&
			   isxdigit((uint8_t)str[2])) {
			char hex[3] = {str[1], str[2], '\0'};
			*d++ = (char)strtol(hex, NULL, 16);
			str += 3;
		} else {
			*d++ = *str++;
		}
	}
	*d = '\0';
}

/* Value of one urlencoded form field ("" if absent). Decoded before it is
 * cut to size: an encoded value is up to three times longer. */
static void form_field(const char *body, const char *key, char *out, size_t out_sz)
{
	static char enc[3 * 64 + 1] WIFI_PROV_PSRAM("enc");
	size_t klen = strlen(key);
	const char *p = body;

	out[0] = '\0';
	while ((p != NULL) && (*p != '\0')) {
		const char *amp = strchr(p, '&');
		size_t tlen = (amp != NULL) ? (size_t)(amp - p) : strlen(p);

		if ((tlen > klen) && (p[klen] == '=') && (strncmp(p, key, klen) == 0)) {
			size_t vlen = MIN(tlen - klen - 1U, sizeof(enc) - 1U);

			memcpy(enc, p + klen + 1U, vlen);
			enc[vlen] = '\0';
			url_decode(enc);
			strncpy(out, enc, out_sz - 1U);
			out[out_sz - 1U] = '\0';
			return;
		}
		p = (amp != NULL) ? amp + 1 : NULL;
	}
}

#define PORTAL_STACK_SIZE 4096
#define PORTAL_PRIORITY   5
#define HTTP_BUF_SIZE     1536

static K_THREAD_STACK_DEFINE(portal_stack, PORTAL_STACK_SIZE);
static struct k_thread portal_thread_data;
static volatile bool portal_running;
static char http_buf[HTTP_BUF_SIZE] WIFI_PROV_PSRAM("http_buf");

/* Read one request: headers, then as much body as Content-Length says (a
 * phone's POST headers alone can fill most of a TCP segment). Returns the
 * length read, 0 if nothing. */
static size_t read_request(int client)
{
	size_t len = 0;

	while (len < sizeof(http_buf) - 1U) {
		ssize_t r = zsock_recv(client, http_buf + len,
				       sizeof(http_buf) - 1U - len, 0);

		if (r <= 0) {
			break;
		}
		len += (size_t)r;
		http_buf[len] = '\0';

		char *hdr_end = strstr(http_buf, "\r\n\r\n");

		if (hdr_end == NULL) {
			continue;
		}
		char *cl = strstr(http_buf, "Content-Length:");

		if (cl == NULL) {
			cl = strstr(http_buf, "content-length:");
		}
		if ((cl == NULL) || (cl > hdr_end)) {
			break; /* no body */
		}
		size_t want = (size_t)(hdr_end + 4 - http_buf) +
			      (size_t)strtoul(cl + 15, NULL, 10);

		if (len >= want) {
			break;
		}
	}
	return len;
}

static void captive_portal_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	int32_t srv, client;
	struct sockaddr_in srv_addr;

	srv = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (srv < 0) {
		LOG_ERR("socket() failed: %d", errno);
		return;
	}

	int32_t opt = 1;
	zsock_setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

	memset(&srv_addr, 0, sizeof(srv_addr));
	srv_addr.sin_family = AF_INET;
	srv_addr.sin_port = htons(80);
	srv_addr.sin_addr.s_addr = INADDR_ANY;

	if (zsock_bind(srv, (struct sockaddr *)&srv_addr, sizeof(srv_addr)) < 0) {
		LOG_ERR("bind() failed: %d", errno);
		zsock_close(srv);
		return;
	}

	zsock_listen(srv, 3);
	LOG_INF("Captive portal listening on :80");

	while (portal_running) {
		/* Wait for a connection at most 1 s, so portal_stop() is seen
		 * promptly. SO_RCVTIMEO does not bound zsock_accept() here: the
		 * thread blocked in accept() for good and portal_stop() never
		 * returned. Closing srv from the other thread would unblock it,
		 * but cross-thread close races in the socket layer. */
		struct zsock_pollfd pfd = {.fd = srv, .events = ZSOCK_POLLIN};
		int pr = zsock_poll(&pfd, 1, 1000);

		if (pr <= 0) {
			if (pr < 0) {
				LOG_ERR("portal poll() err: %d", errno);
				k_msleep(1000);
			}
			continue;
		}

		struct sockaddr_in client_addr;
		socklen_t client_len = sizeof(client_addr);
		client = zsock_accept(srv, (struct sockaddr *)&client_addr,
				      &client_len);
		if (client < 0) {
			LOG_ERR("accept() err: %d", errno);
			continue;
		}

		struct zsock_timeval tv = {.tv_sec = 3, .tv_usec = 0};

		zsock_setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

		if (read_request(client) == 0U) {
			zsock_close(client);
			continue;
		}

		bool is_post_wifi = (strncmp(http_buf, "POST /wifi", 10) == 0);
		bool is_post_forget = (strncmp(http_buf, "POST /forget", 12) == 0);
		bool is_post_leave = (strncmp(http_buf, "POST /leave", 11) == 0);
		bool is_get_root = (strncmp(http_buf, "GET / ", 6) == 0) ||
				   (strncmp(http_buf, "GET /\r", 6) == 0);
		char *body = strstr(http_buf, "\r\n\r\n");

		body = (body != NULL) ? body + 4 : NULL;

		if (is_post_wifi && (body != NULL)) {
			char ssid[33], pass[65];

			form_field(body, "ssid", ssid, sizeof(ssid));
			if (ssid[0] == '\0') {
				form_field(body, "other", ssid, sizeof(ssid));
			}
			form_field(body, "password", pass, sizeof(pass));

			if (ssid[0] != '\0') {
				send_saved(client, ssid);
				zsock_close(client);
				/* Not saved yet: the supervisor saves it once it
				 * connects, or if it is not in sight (kept for
				 * another place). A failed attempt must not touch
				 * the list: typing a wrong password for a saved
				 * network would replace the right one. */
				strncpy(portal_ssid, ssid, sizeof(portal_ssid) - 1);
				strncpy(portal_pass, pass, sizeof(portal_pass) - 1);
				portal_got_creds = true;
				portal_running = false;
				zsock_close(srv);
				return;
			}
			send_form(client);
		} else if (is_post_leave && have_saved()) {
			out_fd = client;
			out_len = 0;
			out_str(HTTP_OK_HTML);
			out_str("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
				"<meta name=\"viewport\" content=\"width=device-width,"
				"initial-scale=1\"></head><body style=\"font-family:"
				"sans-serif;margin:24px\"><h1>Ok!</h1><p>Esta rede vai "
				"fechar e o dispositivo volta para as redes salvas.</p>"
				"</body></html>");
			out_flush();
			zsock_close(client);
			portal_leave = true;
			portal_running = false;
			zsock_close(srv);
			return;
		} else if (is_post_forget && (body != NULL)) {
			char idx[4];

			form_field(body, "i", idx, sizeof(idx));
			if (idx[0] != '\0') {
				saved_remove((int)strtol(idx, NULL, 10));
			}
			zsock_send(client, REDIRECT_RESPONSE,
				   strlen(REDIRECT_RESPONSE), 0);
		} else if (is_get_root) {
			send_form(client);
		} else {
			zsock_send(client, REDIRECT_RESPONSE,
				   strlen(REDIRECT_RESPONSE), 0);
		}

		zsock_close(client);
	}

	zsock_close(srv);
}

static bool portal_thread_started;

static void portal_start(void)
{
	/* If we've spun up the portal thread before, the previous instance
	 * will have set portal_running=false and returned by the time we get
	 * here.  Wait for it to fully exit before reusing the same
	 * portal_thread_data / portal_stack — k_thread_create on a struct that
	 * isn't yet in DEAD state is undefined behaviour. */
	if (portal_thread_started) {
		k_thread_join(&portal_thread_data, K_FOREVER);
	}

	portal_running = true;
	portal_got_creds = false;
	portal_leave = false;

	k_thread_create(&portal_thread_data, portal_stack, PORTAL_STACK_SIZE,
			captive_portal_thread, NULL, NULL, NULL,
			PORTAL_PRIORITY, 0, K_NO_WAIT);
	k_thread_name_set(&portal_thread_data, "captive_portal");
	portal_thread_started = true;
}

/* Stop the portal (if running) and wait for its thread to exit, so a
 * credential submitted at the last moment is seen in portal_got_creds. */
static void portal_stop(void)
{
	portal_running = false;
	/* Exits within ~1 s (poll timeout), or ~3 s if it is serving a
	 * request. portal_start() joins it again before reusing the thread. */
	if (portal_thread_started &&
	    k_thread_join(&portal_thread_data, K_SECONDS(10)) != 0) {
		LOG_ERR("captive portal thread did not stop");
	}
}

/* =========================================================================
 * WiFi supervisor (see "STA auto-reconnect" above)
 * ========================================================================= */

#define AP_AFTER_MS ((int64_t)CONFIG_WIFI_PROV_AP_AFTER_S * MSEC_PER_SEC)
#define AP_RETRY_MS ((int64_t)CONFIG_WIFI_PROV_AP_RETRY_S * MSEC_PER_SEC)

static void ap_ssid_init(void)
{
	struct net_if *iface = net_if_get_wifi_sap();

	if (!iface) {
		iface = net_if_get_default();
	}

	struct net_linkaddr *ll = net_if_get_link_addr(iface);

	snprintf(ap_ssid_buf, sizeof(ap_ssid_buf), "LLSS-%02X%02X%02X",
		 ll->addr[3], ll->addr[4], ll->addr[5]);
}

/* Run the setup AP until the device is connected again: through the portal
 * (new credentials) or because a periodic check finds a saved network.
 * Loops instead of recursing: an earlier design re-entered the AP path
 * recursively on each failure and leaked a stack frame per retry. */
static void run_setup_ap(bool recovery)
{
	atomic_set(&ap_requested, 0);
	atomic_set(&ap_recovery, recovery ? 1 : 0);
	atomic_set(&ap_mode, 1);
	portal_fail_ssid[0] = '\0';
	ap_ssid_init();

	/* No AP+STA concurrency on this build: drop the STA link first, and
	 * scan now, while the AP is down, for the page's list of networks. */
	k_mutex_lock(&sta_connect_mutex, K_FOREVER);
	sta_drop_link();
	(void)wifi_scan();
	k_mutex_unlock(&sta_connect_mutex);

	while (true) {
		LOG_INF("Starting AP: %s%s", ap_ssid_buf,
			atomic_get(&ap_recovery) ? " (saved network unreachable)" : "");

		if (ap_enable(ap_ssid_buf) != 0) {
			LOG_ERR("ap_enable failed — retrying in 3s");
			k_msleep(3000);
			continue;
		}
		atomic_set(&ap_clients, 0);
		portal_start();

		const int64_t check_at = k_uptime_get() + AP_RETRY_MS;

		while (!portal_got_creds && !portal_leave) {
			/* Periodic check of the saved networks: only when there
			 * are some, and never while someone is on the page. */
			if (have_saved() && k_uptime_get() >= check_at &&
			    atomic_get(&ap_clients) == 0) {
				break;
			}
			k_msleep(200);
		}

		portal_stop();
		ap_disable();

		int rc;
		bool reopen_now = false;

		k_mutex_lock(&sta_connect_mutex, K_FOREVER);
		if (portal_got_creds) {
			bool in_sight = scan_has(portal_ssid);

			LOG_INF("Setup AP: trying new network %s%s", portal_ssid,
				in_sight ? "" : " (not in the last scan)");
			rc = sta_connect(portal_ssid, portal_pass);
			if ((rc != 0) && in_sight) {
				/* The first attempt right after the AP closes
				 * can fail on a network in plain sight (seen:
				 * "AP not found" on the strongest one). */
				LOG_WRN("%s failed (%d), once more", portal_ssid, rc);
				sta_drop_link();
				k_msleep(1000);
				rc = sta_connect(portal_ssid, portal_pass);
			}
			if (rc == 0) {
				saved_add(portal_ssid, portal_pass);
				portal_fail_ssid[0] = '\0';
			} else if (in_sight) {
				/* In sight but refused twice: most likely a
				 * wrong password, and the person is still at
				 * the page. Not saved; reopen now and say so. */
				strncpy(portal_fail_ssid, portal_ssid,
					sizeof(portal_fail_ssid) - 1);
				reopen_now = true;
			} else {
				/* Not in sight: kept for another place (the
				 * school's network entered at home). Join one
				 * of the other saved networks meanwhile. */
				saved_add(portal_ssid, portal_pass);
				sta_drop_link();
				rc = sta_connect_saved(false, portal_ssid, false);
			}
		} else {
			LOG_INF("Setup AP: %s, looking for a saved network",
				portal_leave ? "left from the page" : "periodic check");
			rc = sta_connect_saved(false, NULL, false);
		}
		if (rc != 0) {
			sta_drop_link();
		}
		k_mutex_unlock(&sta_connect_mutex);

		if (rc == 0) {
			LOG_INF("Connected; setup AP closed");
			portal_fail_ssid[0] = '\0';
			atomic_set(&ap_recovery, 0);
			atomic_set(&ap_mode, 0);
			return;
		}

		LOG_WRN("%s — reopening setup AP", reopen_now ?
			"new network refused the connection" :
			"no saved network reachable");
		atomic_set(&ap_recovery, 1);
	}
}

/* Keep retrying the saved networks; open the setup AP after AP_AFTER_MS. */
static void sta_keep_trying(void)
{
	const int64_t down_since = k_uptime_get();
	uint32_t backoff_s = RECONNECT_BASE_S;

	/* Until FULLY connected (association + a usable IP, i.e. prov_state ==
	 * CONNECTED), not merely associated: the STA can associate and then get
	 * a slow/failed DHCP, so sta_connect() returns an error while
	 * sta_link_up is already 1. */
	while (prov_state != WIFI_PROV_CONNECTED) {
		LOG_WRN("WiFi not fully up — retrying in %u s", backoff_s);
		/* Interruptible sleep: a setup-AP request gives the semaphore. */
		(void)k_sem_take(&sem_reconnect, K_SECONDS(backoff_s));

		if (atomic_get(&ap_requested)) {
			run_setup_ap(false);
			return;
		}
		if (prov_state == WIFI_PROV_CONNECTED) {
			return; /* recovered on its own (driver roam) */
		}
		if (!have_saved()) {
			return; /* forgotten meanwhile */
		}
		if (k_uptime_get() - down_since >= AP_AFTER_MS) {
			LOG_WRN("No WiFi for %d s — opening the setup AP",
				CONFIG_WIFI_PROV_AP_AFTER_S);
			run_setup_ap(true);
			return;
		}

		k_mutex_lock(&sta_connect_mutex, K_FOREVER);
		int rc = sta_connect_saved(true, NULL, false);

		k_mutex_unlock(&sta_connect_mutex);
		if (rc == 0) {
			LOG_INF("WiFi reconnected to %s", sta_ssid);
			return;
		}

		backoff_s = MIN(backoff_s * 2U, RECONNECT_MAX_S);
	}
}

/* The joined network gives no service (no internet, a login page): try the
 * other saved networks in sight; with none, or none joined, go back to the one
 * we left, so the device never ends up with no network at all. */
static void sta_switch_network(void)
{
	char left[sizeof(sta_ssid)];

	if ((prov_state != WIFI_PROV_CONNECTED) || (saved_count() < 2)) {
		return;
	}

	k_mutex_lock(&sta_connect_mutex, K_FOREVER);
	strncpy(left, sta_ssid, sizeof(left) - 1);
	left[sizeof(left) - 1] = '\0';
	LOG_WRN("No service through %s — trying the other saved networks", left);

	int rc = sta_connect_saved(false, left, true);

	if (rc != 0) {
		LOG_WRN("No other saved network joined — back to %s", left);
		sta_drop_link();
		rc = sta_connect_saved(true, NULL, false);
	}
	k_mutex_unlock(&sta_connect_mutex);

	if (rc == 0) {
		LOG_INF("Now on %s", sta_ssid);
	}
	/* On failure the disconnect event has already queued sta_keep_trying. */
}

static void wifi_supervisor_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);

	while (true) {
		k_sem_take(&sem_reconnect, K_FOREVER);

		if (atomic_get(&ap_requested)) {
			run_setup_ap(false);
		} else if (atomic_cas(&switch_requested, 1, 0)) {
			sta_switch_network();
		} else if (have_saved() && prov_state != WIFI_PROV_CONNECTED) {
			sta_keep_trying();
		}
	}
}

K_THREAD_DEFINE(wifi_supervisor_tid, 3072, wifi_supervisor_thread,
		NULL, NULL, NULL, 11, 0, 0);

/* =========================================================================
 * Public API
 * ========================================================================= */

void wifi_prov_init(wifi_prov_cb_t cb)
{
	state_cb = cb;
	if (creds_init_storage() != 0) {
		LOG_WRN("Failed to load stored WiFi credentials");
	}

	net_mgmt_init_event_callback(&wifi_cb, wifi_event_handler,
				     NET_EVENT_WIFI_MASK);
	net_mgmt_add_event_callback(&wifi_cb);

	net_mgmt_init_event_callback(&ipv4_cb, ipv4_event_handler,
				     NET_EVENT_IPV4_ADDR_ADD);
	net_mgmt_add_event_callback(&ipv4_cb);

	net_mgmt_init_event_callback(&ipv6_cb, ipv6_event_handler,
				     NET_EVENT_IPV6_ADDR_ADD | NET_EVENT_IPV6_DAD_SUCCEED |
				     NET_EVENT_IPV6_DAD_FAILED);
	net_mgmt_add_event_callback(&ipv6_cb);
}

void wifi_prov_start(void)
{
	if (!have_saved()) {
		LOG_INF("No saved network — entering AP config mode");
		wifi_prov_start_ap();
		return;
	}

	/* The network joined last first (no scan when it works: the common
	 * boot), then the others by scan. */
	LOG_INF("%d saved network(s), trying %s first", saved_count(),
		saved[0].ssid);
	k_mutex_lock(&sta_connect_mutex, K_FOREVER);
	int rc = sta_connect_saved(true, NULL, false);

	k_mutex_unlock(&sta_connect_mutex);
	if (rc == 0) {
		return;
	}

	/* Not the setup AP yet: the router may simply be slower to boot than
	 * we are. The supervisor keeps trying and opens the AP after
	 * CONFIG_WIFI_PROV_AP_AFTER_S. */
	LOG_WRN("No saved network joined at boot — retrying; setup AP after %d s without WiFi",
		CONFIG_WIFI_PROV_AP_AFTER_S);
	k_sem_give(&sem_reconnect);
}

void wifi_prov_network_unusable(void)
{
	if (atomic_get(&ap_mode) || (prov_state != WIFI_PROV_CONNECTED)) {
		return;
	}
	atomic_set(&switch_requested, 1);
	k_sem_give(&sem_reconnect);
}

void wifi_prov_start_ap(void)
{
	if (atomic_get(&ap_mode)) {
		return;
	}
	atomic_set(&ap_requested, 1);
	k_sem_give(&sem_reconnect);
}

enum wifi_prov_state wifi_prov_get_state(void) { return prov_state; }
const char *wifi_prov_get_ip(void)             { return ip_str; }
const char *wifi_prov_get_ssid(void)           { return ssid_cur; }
void wifi_prov_clear_credentials(void)         { creds_erase(); }
const char *wifi_prov_get_saved_ssid(void)     { return saved[0].ssid; }
int wifi_prov_saved_count(void)                { return saved_count(); }
const char *wifi_prov_get_ap_ssid(void)        { return ap_ssid_buf; }
bool wifi_prov_ap_is_recovery(void)            { return atomic_get(&ap_recovery) != 0; }
