// tether-probe · read-only probe of the X-T4 in WIRELESS TETHER SHOOTING FIXED.
// Rung 2, candidate A (D-010). Written by Claude (Anthropic), 19 nov 2026.
//
// What it does: announces itself (PCSS, UDP 51562) to the broadcast address of
// the active interface, waits for the camera's tether call (port 51560), connects,
// then only READS: device info, every device property value, storage ids,
// storage info, object handles, every object info field, events.
// P0 of the home mode gate: the property list is dumped at session open and
// again each time the object count changes (one shot), changed values marked.
// What it never does: download, delete, set a property, send an object.
// The download stubs below return 0 and do nothing.
//
// build (by hand, not part of the cmake target):
//   cc -Wall -Ivendor/libfuji/lib -Ivendor/libfuji/libpict/src src/tether-probe.c \
//      build/vendor/libfuji/libfuji.a build/vendor/libfuji/libpict/libpict.a \
//      build/vendor/libfuji/fp/libfp.a -lm -o build/tether-probe
//      (add -lpthread on other systems; macOS links it by default)
// run:   build/tether-probe [seconds]      (default 180)

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pthread.h>
#include <libpict.h>
#include <fuji.h>
#include <fujiptp.h>
#include <app.h>

#define CLIENT_NAME "libfuji"
#define HANDSHAKE_NAME "fudge"

static volatile sig_atomic_t cancelled = 0;
static void on_sigint(int s) { (void)s; cancelled = 1; }

static void stamp(void) {
	struct timeval tv; gettimeofday(&tv, NULL);
	struct tm tm; localtime_r(&tv.tv_sec, &tm);
	printf("%02d:%02d:%02d  ", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

void ptp_verbose_log(struct PtpRuntime *r, const char *fmt, ...) {
	stamp(); printf("ptp  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
}
void ptp_error_log(struct PtpRuntime *r, const char *fmt, ...) {
	stamp(); printf("err  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
}
void ptp_panic(const char *fmt, ...) {
	printf("abort  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
	putchar('\n'); abort();
}
void plat_dbg(char *fmt, ...) {
	stamp(); printf("dbg  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); putchar('\n');
}
void app_print(struct PtpRuntime *r, char *fmt, ...) {
	stamp(); printf("app  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); putchar('\n');
}
void tester_log(struct PtpRuntime *r, char *fmt, ...) {}
void tester_fail(struct PtpRuntime *r, char *fmt, ...) {}
int fuji_discovery_check_cancel(struct PtpRuntime *r) { return cancelled; }
int app_check_thread_cancel(struct PtpRuntime *r) { return cancelled; }
void app_report_download_speed(struct PtpRuntime *r, long time, size_t size) {}
int plat_update_object_info(struct PtpRuntime *r, int handle, const struct PtpObjectInfo *oi) { return 0; }
void app_update_storage_info(struct PtpRuntime *r) {}
// read-only: these do nothing.
int app_ptp_download_file(struct PtpRuntime *r, struct PtpObjectInfo *oi, int object_id, unsigned int max_chunk_size, int index) { return 0; }
int app_queue_file_for_download(struct PtpRuntime *r, int object_id) {
	stamp(); printf("event    camera offers object %d for download (not taken)\n", object_id);
	return 0;
}
void app_send_cam_name(struct PtpRuntime *r, const char *name) { stamp(); printf("camera   %s\n", name); }


// ---- own PCSS announce, to the broadcast address of the active interface ----
static volatile int announcing = 1;
static char an_local[64], an_bcast[64];

// The local IP the default route uses, and that interface's broadcast address.
static int find_broadcast(void) {
	struct sockaddr_in to = {0};
	to.sin_family = AF_INET; to.sin_port = htons(9); to.sin_addr.s_addr = inet_addr("1.1.1.1");
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return -1;
	if (connect(s, (struct sockaddr *)&to, sizeof(to))) { close(s); return -1; }
	struct sockaddr_in me; socklen_t ml = sizeof(me);
	getsockname(s, (struct sockaddr *)&me, &ml); close(s);
	inet_ntop(AF_INET, &me.sin_addr, an_local, sizeof(an_local));
	struct ifaddrs *ifs = NULL, *i;
	if (getifaddrs(&ifs)) return -1;
	int found = -1;
	for (i = ifs; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
		if (((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr != me.sin_addr.s_addr) continue;
		if (!(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
		inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr, an_bcast, sizeof(an_bcast));
		stamp(); printf("announce %s · %s -> %s:51562 every 1 s\n", i->ifa_name, an_local, an_bcast);
		found = 0; break;
	}
	freeifaddrs(ifs);
	return found;
}

static void *announce_thread(void *arg) {
	(void)arg;
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	int b = 1; setsockopt(s, SOL_SOCKET, SO_BROADCAST, &b, sizeof(b));
	struct sockaddr_in to = {0};
	to.sin_family = AF_INET; to.sin_port = htons(51562); to.sin_addr.s_addr = inet_addr(an_bcast);
	char msg[256];
	snprintf(msg, sizeof(msg), "DISCOVERY * HTTP/1.1\r\nHOST: %s\r\nMX: 5\r\nSERVICE: PCSS/1.0\r\n", an_local);
	int fails = 0;
	while (!cancelled) {
		if (announcing && sendto(s, msg, strlen(msg), 0, (struct sockaddr *)&to, sizeof(to)) < 0 && fails++ < 3) {
			stamp(); printf("announce send failed\n");
		}
		sleep(1);
	}
	close(s);
	return NULL;
}

// ---- device properties, read only (GetDeviceInfo, GetDevicePropValue) ----
#define MAXP 512
static uint16_t pcode[MAXP];
static unsigned plen[MAXP];
static uint8_t pval[MAXP][64];
static int pread_ok[MAXP];
static int np = -1;

static void hex(const uint8_t *d, unsigned n) { for (unsigned k = 0; k < n && k < 64; k++) printf("%02x", d[k]); if (n > 64) printf("..."); }

static int dump_device_info(struct PtpRuntime *r) {
	struct PtpDeviceInfo *di = calloc(1, sizeof(*di));
	int rc = ptp_get_device_info(r, di);
	if (rc) { stamp(); printf("devinfo  refused (%d, code %04x)\n", rc, ptp_get_return_code(r)); free(di); return -1; }
	stamp(); printf("devinfo  %s %s %s · ext \"%s\" · mode %u\n", di->manufacturer, di->model, di->device_version, di->extensions, di->functional_mode);
	stamp(); printf("ops      %u:", di->ops_supported_length);
	for (unsigned k = 0; k < di->ops_supported_length; k++) printf(" %04x", di->ops_supported[k]);
	putchar('\n');
	stamp(); printf("events   %u:", di->events_supported_length);
	for (unsigned k = 0; k < di->events_supported_length; k++) printf(" %04x", di->events_supported[k]);
	putchar('\n');
	np = 0;
	for (unsigned k = 0; k < di->props_supported_length && np < MAXP; k++) pcode[np++] = di->props_supported[k];
	stamp(); printf("props    %d:", np);
	for (int k = 0; k < np; k++) printf(" %04x", pcode[k]);
	putchar('\n');
	free(di);
	return 0;
}

// Reads every property. First call prints all; later calls print all, '*' on a change.
static void dump_props(struct PtpRuntime *r, const char *label) {
	if (np < 0) return;
	stamp(); printf("propdump %s · %d props\n", label, np);
	int changed = 0;
	for (int k = 0; k < np; k++) {
		uint8_t buf[64]; unsigned n = 0; int ok;
		ptp_mutex_lock(r);
		int rc = ptp_get_prop_value(r, pcode[k]);
		ok = rc == 0;
		if (ok) { n = ptp_get_payload_length(r); memcpy(buf, ptp_get_payload(r), n < 64 ? n : 64); }
		unsigned code = ok ? 0 : ptp_get_return_code(r);
		ptp_mutex_unlock(r);
		if (rc && rc != PTP_CHECK_CODE) { stamp(); printf("prop     %04x  lost (%d)\n", pcode[k], rc); return; }
		int diff = label[0] != 'b' && (ok != pread_ok[k] || n != plen[k] || memcmp(buf, pval[k], n < 64 ? n : 64));
		if (diff) changed++;
		stamp(); printf("prop   %c %04x  ", diff ? '*' : ' ', pcode[k]);
		if (ok) { printf("len %3u  ", n); hex(buf, n); } else printf("refused %04x", code);
		putchar('\n');
		pread_ok[k] = ok; plen[k] = n; memcpy(pval[k], buf, n < 64 ? n : 64);
	}
	stamp(); printf("propdump %s · %d changed\n", label, changed);
}

// Print storages and objects. Returns the object count, or -1.
static int list_all(struct PtpRuntime *r, int last_count) {
	struct PtpArray *st = NULL;
	int rc = ptp_get_storage_ids(r, &st);
	if (rc) { stamp(); printf("storage  ids refused (%d, code %04x)\n", rc, ptp_get_return_code(r)); }
	else {
		for (uint32_t i = 0; i < st->length; i++) {
			struct PtpStorageInfo si; memset(&si, 0, sizeof(si));
			uint32_t id = st->data[i];
			rc = ptp_get_storage_info(r, (int)id, &si);
			if (last_count == -2) {
				stamp();
				if (rc) printf("storage  %08x  info refused (%d, code %04x)\n", id, rc, ptp_get_return_code(r));
				else printf("storage  %08x  type %u  access %u  free %llu  \"%s\"\n", id, si.storage_type, si.access_capability, (unsigned long long)si.free_space, si.storage_desc);
			}
		}
		free(st);
	}

	struct PtpArray *a = NULL;
	rc = ptp_get_object_handles(r, -1, 0, 0, &a);
	if (rc) { stamp(); printf("objects  handles refused (%d, code %04x)\n", rc, ptp_get_return_code(r)); return rc == PTP_CHECK_CODE ? 0 : -1; }
	int n = (int)a->length;
	if (n != last_count) {
		stamp(); printf("objects  %d\n", n);
		for (int i = 0; i < n && i < 40; i++) {
			uint32_t h = a->data[i];
			struct PtpObjectInfo oi; memset(&oi, 0, sizeof(oi));
			rc = ptp_get_object_info(r, h, &oi);
			stamp();
			if (rc) printf("object   %08x  info refused (%d, code %04x)\n", h, rc, ptp_get_return_code(r));
			else {
				printf("object   %08x  storage %08x  %-14s %10u  %s  format %04x\n", h, oi.storage_id, oi.filename, oi.compressed_size, oi.date_created, oi.obj_format);
				stamp(); printf("  fields protection %u · thumb fmt %04x size %u %ux%u · img %ux%u depth %u · parent %08x · assoc type %u desc %u · sequence %u · modified \"%s\" · keywords \"%s\"\n",
					oi.protection, oi.thumb_format, oi.thumb_compressed_size, oi.thumb_width, oi.thumb_height,
					oi.img_width, oi.img_height, oi.img_bit_depth, oi.parent_obj, oi.assoc_type, oi.assoc_desc,
					oi.sequence_num, oi.date_modified, oi.keywords);
			}
			if (rc && rc != PTP_CHECK_CODE) { free(a); return -1; }
		}
		if (n > 40) { stamp(); printf("objects  ... %d more not shown\n", n - 40); }
	}
	free(a);
	return n;
}

int main(int argc, char **argv) {
	int secs = argc > 1 ? atoi(argv[1]) : 180;
	setvbuf(stdout, NULL, _IOLBF, 0);
	struct sigaction sa = {0}; sa.sa_handler = on_sigint; sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (find_broadcast()) { stamp(); printf("announce no broadcast address found · the camera may not call\n"); }
	else { pthread_t t; pthread_create(&t, NULL, announce_thread, NULL); pthread_detach(t); }
	stamp(); printf("waiting  for the camera's tether call · ctrl-c to stop\n");
	struct PtpRuntime *r = ptp_new(PTP_USB);

	while (!cancelled) {
		struct DiscoverInfo info = {0};
		int d = fuji_discover_thread(r, &info, CLIENT_NAME);
		if (d == FUJI_D_CANCELED || cancelled) break;
		if (d == FUJI_D_REGISTERED) { stamp(); printf("register %s %s\n", info.camera_name, info.camera_model); continue; }
		if (d != FUJI_D_GO_PTP) { stamp(); printf("retry    discover returned %d\n", d); continue; }

		stamp(); printf("call     transport %d (tether is %d, autosave is %d)  %s:%d  model %s\n",
			info.transport, FUJI_FEATURE_WIRELESS_TETHER, FUJI_FEATURE_AUTOSAVE, info.camera_ip, info.camera_port, info.camera_model);
		if (info.transport != FUJI_FEATURE_WIRELESS_TETHER) { stamp(); printf("ignore   not a tether call\n"); continue; }

		usleep(100000);
		fuji_reset_ptp(r);
		r->connection_type = PTP_IP_USB;
		fuji_get(r)->transport = info.transport;
		strlcpy(fuji_get(r)->ip_address, info.camera_ip, sizeof(fuji_get(r)->ip_address));
		if (ptpip_connect(r, info.camera_ip, info.camera_port, 0)) {
			stamp(); printf("fail     cannot connect to %s:%d\n", info.camera_ip, info.camera_port);
			continue;
		}
		int rc = fuji_setup(r, HANDSHAKE_NAME);
		if (rc) { stamp(); printf("fail     setup (%d, code %04x)\n", rc, ptp_get_return_code(r)); ptpip_device_close(r); continue; }
		announcing = 0;
		stamp(); printf("session  open · read-only · %d s\n", secs);
		if (dump_device_info(r) == 0) dump_props(r, "before");

		time_t end = time(NULL) + secs;
		int count = -2, shots = 0;
		while (!cancelled && time(NULL) < end) {
			int n = list_all(r, count);
			if (n < 0) { stamp(); printf("lost     the camera stopped answering\n"); break; }
			if (count >= 0 && n != count) { char lb[32]; snprintf(lb, sizeof(lb), "after-%d", ++shots); dump_props(r, lb); }
			count = n;
			rc = fuji_get_events(r); // prints property changes through ptp_verbose_log
			if (rc) { stamp(); printf("lost     events (%d)\n", rc); break; }
			sleep(2);
		}
		if (rc != PTP_IO_ERR) ptp_close_session(r);
		ptpip_device_close(r);
		stamp(); printf("closed\n");
		break;
	}
	return 0;
}
