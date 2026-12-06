// tether · P1 of the home mode gate. See tether.h.
// Written by Claude (Anthropic), 20 nov 2026.
#include "tether.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <ftw.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet/if_ether.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <spawn.h>
#include <sys/wait.h>

long long tether_date(const char *s) {
	struct tm tm = {0};
	if (!s || strlen(s) < 15 || s[8] != 'T') return -1;
	if (sscanf(s, "%4d%2d%2dT%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
			&tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) return -1;
	tm.tm_year -= 1900;
	tm.tm_mon -= 1;
	tm.tm_isdst = -1;
	return (long long)mktime(&tm);
}

// ---------- the delete rule ----------

int tether_may_delete(int tether_session, uint32_t storage_id, const char *st) {
	if (!tether_session) return 0;
	if (storage_id != TETHER_STORE_STILL && storage_id != TETHER_STORE_LIVE) return 0;
	if (!st) return 0;
	return !strcmp(st, "saved") || !strcmp(st, "guess") || !strcmp(st, "left") || !strcmp(st, "seeded");
}

// ---------- naming ----------

static int is_raf(const char *n) {
	const char *d = strrchr(n, '.');
	return d && !strcasecmp(d, ".raf");
}

static void upper_ext(const char *memname, char *out, size_t len) {
	const char *d = strrchr(memname, '.');
	size_t k = 0;
	if (d) for (; d[k] && k + 1 < len; k++) out[k] = (char)toupper((unsigned char)d[k]);
	out[k] = '\0';
}

int tether_card_number(const char *name) {
	if (strncmp(name, "DSCF", 4) != 0) return -1;
	for (int i = 4; i < 8; i++) if (!isdigit((unsigned char)name[i])) return -1;
	if (name[8] != '.' || name[9] == '\0') return -1;
	return atoi(name + 4) % 10000;
}

const char *tether_name_batch(const struct MemObj *o, int n, long counter, long offset,
		long prev_counter, struct TName *out) {
	if (n <= 0) return NULL;
	// shots: a RAF and a non-RAF with the same capture date, one after the other, are one shot
	int shots = 0;
	for (int i = 0; i < n; i++) {
		int join = i > 0 && out[i - 1].shot == shots - 1 && !strcmp(o[i].date, o[i - 1].date)
			&& is_raf(o[i].name) != is_raf(o[i - 1].name)
			&& (i < 2 || out[i - 2].shot != out[i - 1].shot); // the shot before holds one copy
		out[i].shot = join ? shots - 1 : shots++;
	}
	const char *why = NULL;
	for (int i = 1; i < n && !why; i++)
		if (tether_date(o[i].date) < tether_date(o[i - 1].date)) why = "order";
	if (!why && counter < 0) why = "counter";
	if (!why && prev_counter >= 0 && counter - prev_counter != shots) why = "jump";
	int counts_ok = !why;
	for (int i = 0; i < n; i++) out[i].count = counts_ok ? counter - (shots - 1 - out[i].shot) : -1;
	if (!why && offset < 0) why = "offset";
	if (!why) for (int i = 0; i < n && !why; i++) {
		long num = out[i].count - offset;
		if (num < 1 || num > 9999) why = "folder";
	}
	for (int i = 0; i < n; i++) {
		char ext[16];
		upper_ext(o[i].name, ext, sizeof(ext));
		out[i].unnamed = why != NULL;
		if (why) snprintf(out[i].name, sizeof(out[i].name), "TETHER-%s-%u%s", o[i].date, o[i].handle, ext);
		else snprintf(out[i].name, sizeof(out[i].name), "DSCF%04ld%s", out[i].count - offset, ext);
	}
	return why;
}

// ---------- the offset file ----------

long tether_offset_read(const char *path) {
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[64] = {0};
	long v = -1;
	if (fgets(line, sizeof(line), f)) {
		char *end;
		errno = 0;
		long x = strtol(line, &end, 10);
		while (*end == ' ' || *end == '\r' || *end == '\n') end++;
		if (!errno && end != line && *end == '\0' && x >= 0) v = x;
	}
	fclose(f);
	return v;
}

int tether_offset_write(const char *path, long offset) {
	char tmp[1100];
	snprintf(tmp, sizeof(tmp), "%s.new-%d", path, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	char line[32];
	int len = snprintf(line, sizeof(line), "%ld\n", offset);
	int ok = write(fd, line, (size_t)len) == len && fsync(fd) == 0;
	close(fd);
	if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
	return 0;
}

// ---------- tether.tsv ----------

int tether_log_append(const char *path, const char *name, unsigned long long size, const char *date,
		long counter, long offset, long handle, const char *status) {
	char now[16], line[400];
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(now, sizeof(now), "%Y%m%dT%H%M%S", &tm);
	char hs[24] = "-";
	if (handle >= 0) snprintf(hs, sizeof(hs), "%ld", handle);
	int len = snprintf(line, sizeof(line), "%s\t%llu\t%s\t%ld\t%ld\t%s\t%s\t%s\n",
		name, size, date[0] ? date : "-", counter, offset, hs, status, now);
	if (len <= 0 || len >= (int)sizeof(line)) { errno = ENAMETOOLONG; return -1; }
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	struct stat st;
	off_t before = fstat(fd, &st) == 0 ? st.st_size : -1;
	ssize_t w = write(fd, line, (size_t)len);
	int ok = w == len && fsync(fd) == 0;
	if (!ok && before >= 0) (void)!ftruncate(fd, before); // cut back a short write
	close(fd);
	return ok ? 0 : -1;
}

// ---------- calibration ----------

void tether_cal_free(struct TetherCal *c) { free(c->e); memset(c, 0, sizeof(*c)); }

static int cal_push(struct TetherCal *c, const struct TEntry *x) {
	if ((c->n & 63) == 0) {
		struct TEntry *g = realloc(c->e, (c->n + 64) * sizeof(*g));
		if (!g) return -1;
		c->e = g;
	}
	c->e[c->n++] = *x;
	return 0;
}

int tether_cal_load(struct TetherCal *c, const char *tsv_path) {
	memset(c, 0, sizeof(*c));
	c->best_when = -1;
	FILE *f = fopen(tsv_path, "r");
	if (!f) return errno == ENOENT ? 0 : -1;
	char line[600];
	while (fgets(line, sizeof(line), f)) {
		size_t L = strlen(line);
		if (L == 0 || line[L - 1] != '\n') continue; // a cut last line is ignored
		line[--L] = '\0';
		if (L && line[L - 1] == '\r') line[--L] = '\0';
		char *fld[8], *save = NULL;
		int k = 0;
		for (char *t = strtok_r(line, "\t", &save); t && k < 8; t = strtok_r(NULL, "\t", &save)) fld[k++] = t;
		if (k != 8) continue;
		struct TEntry x = {0};
		strlcpy(x.name, fld[0], sizeof(x.name));
		x.size = strtoull(fld[1], NULL, 10);
		x.when = tether_date(fld[2]);
		x.count = strtol(fld[3], NULL, 10);
		x.offset = strtol(fld[4], NULL, 10);
		strlcpy(x.status, fld[6], sizeof(x.status));
		if (cal_push(c, &x) != 0) { fclose(f); return -1; }
	}
	fclose(f);
	return 0;
}

static int is_copy_line(const struct TEntry *e) {
	return !strcmp(e->status, "guess") || !strcmp(e->status, "left") || !strcmp(e->status, "unnamed");
}

int tether_cal_see(struct TetherCal *c, const char *tsv_path, const char *card_name,
		unsigned long long size, const char *date) {
	int m = tether_card_number(card_name);
	long long when = tether_date(date);
	if (m < 1 || when < 0) return 0;
	for (size_t i = 0; i < c->n; i++) {
		struct TEntry *e = &c->e[i];
		if (!is_copy_line(e) || e->count < 0 || e->size != size || e->when < 0) continue;
		long long d = e->when - when;
		if (d < -TETHER_DATE_SLACK || d > TETHER_DATE_SLACK) continue;
		long off = e->count - m;
		c->matched++;
		if (when > c->best_when) { c->best_when = when; c->best_offset = off; strlcpy(c->best_card, card_name, sizeof(c->best_card)); }
		if (e->offset == off && tether_card_number(e->name) == m) {
			int done = 0;
			for (size_t k = 0; k < c->n; k++)
				if (!strcmp(c->e[k].status, "confirmed") && c->e[k].size == size && !strcmp(c->e[k].name, card_name)) done = 1;
			if (!done) {
				char ds[16];
				strlcpy(ds, date, sizeof(ds));
				if (tether_log_append(tsv_path, card_name, size, ds, e->count, off, -1, "confirmed") == 0) {
					struct TEntry y = *e;
					strlcpy(y.name, card_name, sizeof(y.name));
					strlcpy(y.status, "confirmed", sizeof(y.status));
					cal_push(c, &y);
					c->confirmed++;
					printf("confirm  %s · counter %ld · offset %ld\n", card_name, e->count, off);
				}
			}
		} else {
			printf("mismatch %s · tether name %s · counter %ld · offset then %ld, card says %ld\n",
				card_name, e->name, e->count, e->offset, off);
		}
		return 1;
	}
	return 0;
}

int tether_cal_finish(struct TetherCal *c, const char *tsv_path, const char *offset_path, long *old_off, long *new_off) {
	long cur = tether_offset_read(offset_path);
	if (old_off) *old_off = cur;
	if (new_off) *new_off = cur;
	if (c->matched == 0 || c->best_when < 0) return 0;
	if (c->best_offset == cur) return 0;
	if (tether_offset_write(offset_path, c->best_offset) != 0) return -1;
	if (new_off) *new_off = c->best_offset;
	char ds[16];
	struct tm tm;
	time_t t = (time_t)c->best_when;
	localtime_r(&t, &tm);
	strftime(ds, sizeof(ds), "%Y%m%dT%H%M%S", &tm);
	tether_log_append(tsv_path, c->best_card, 0, ds, c->best_offset + tether_card_number(c->best_card),
		c->best_offset, -1, "recalibrated");
	return 1;
}

static struct TetherCal *walk_cal;
static const char *walk_tsv;
static int cal_one(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	(void)ftw;
	if (type != FTW_F || !S_ISREG(st->st_mode)) return 0;
	const char *b = strrchr(path, '/');
	b = b ? b + 1 : path;
	if (b[0] == '.') return 0;
	char ds[16];
	struct tm tm;
	time_t t = st->st_mtime;
	localtime_r(&t, &tm);
	strftime(ds, sizeof(ds), "%Y%m%dT%H%M%S", &tm);
	tether_cal_see(walk_cal, walk_tsv, b, (unsigned long long)st->st_size, ds);
	return 0;
}

int tether_cal_card(struct TetherCal *c, const char *tsv_path, const char *card) {
	char dcim[1100];
	snprintf(dcim, sizeof(dcim), "%s/DCIM", card);
	walk_cal = c;
	walk_tsv = tsv_path;
	return nftw(dcim, cal_one, 8, FTW_PHYS);
}

// ---------- announce ----------

int pcss_message(char *out, size_t len, const char *local_ip) {
	return snprintf(out, len, "DISCOVERY * HTTP/1.1\r\nHOST: %s\r\nMX: 5\r\nSERVICE: PCSS/1.0\r\n", local_ip);
}

int pcss_send(int sock, const char *dst_ip, int port, const char *msg) {
	struct sockaddr_in to = {0};
	to.sin_family = AF_INET;
	to.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, dst_ip, &to.sin_addr) != 1) return -1;
	return sendto(sock, msg, strlen(msg), 0, (struct sockaddr *)&to, sizeof(to)) < 0 ? -1 : 0;
}

#define SA_STEP(sa) ((sa)->sa_len ? (((sa)->sa_len + sizeof(uint32_t) - 1) & ~(sizeof(uint32_t) - 1)) : sizeof(uint32_t))

static void *route_dump(int flags, size_t *len) {
	int mib[6] = { CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, flags };
	if (sysctl(mib, 6, NULL, len, NULL, 0) != 0 || *len == 0) return NULL;
	*len += 1024;
	void *buf = malloc(*len);
	if (buf && sysctl(mib, 6, buf, len, NULL, 0) != 0) { free(buf); return NULL; }
	return buf;
}

// The default route's gateway, from the routing table (read only).
static int default_gw(struct in_addr *gw) {
	size_t len = 0;
	char *buf = route_dump(RTF_GATEWAY, &len);
	if (!buf) return -1;
	int found = -1;
	for (char *p = buf; p < buf + len && found; ) {
		struct rt_msghdr *rtm = (struct rt_msghdr *)p;
		if (rtm->rtm_msglen == 0) break;
		struct sockaddr *sa = (struct sockaddr *)(rtm + 1);
		struct sockaddr *dst = NULL, *gwa = NULL, *mask = NULL;
		for (int i = 0; i < RTAX_MAX; i++) {
			if (!(rtm->rtm_addrs & (1 << i))) continue;
			if (i == RTAX_DST) dst = sa;
			if (i == RTAX_GATEWAY) gwa = sa;
			if (i == RTAX_NETMASK) mask = sa;
			sa = (struct sockaddr *)((char *)sa + SA_STEP(sa));
		}
		int is_default = dst && dst->sa_family == AF_INET && ((struct sockaddr_in *)dst)->sin_addr.s_addr == 0
			&& (!mask || mask->sa_len == 0 || ((struct sockaddr_in *)mask)->sin_addr.s_addr == 0);
		if (is_default && gwa && gwa->sa_family == AF_INET) { *gw = ((struct sockaddr_in *)gwa)->sin_addr; found = 0; }
		p += rtm->rtm_msglen;
	}
	free(buf);
	return found;
}

// "aa:bb:cc:dd:ee:ff" or "0:1a:2:..." -> two digits each, lower case. 0, or -1 if not a mac.
static int norm_mac(const char *in, char out[24]) {
	unsigned v[6];
	char tail;
	if (sscanf(in, "%x:%x:%x:%x:%x:%x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &tail) != 6) return -1;
	for (int i = 0; i < 6; i++) if (v[i] > 255) return -1;
	snprintf(out, 24, "%02x:%02x:%02x:%02x:%02x:%02x", v[0], v[1], v[2], v[3], v[4], v[5]);
	return 0;
}

// The gateway's hardware address. The kernel ARP table is not open to this program
// (measured 20 nov 2026: the RTF_LLINFO dump is empty), so it asks /usr/sbin/arp,
// no shell, read only: "? (192.0.2.1) at aa:bb:cc:dd:ee:ff on en0 ...".
static int arp_mac(struct in_addr ip, char out[24]) {
	char ips[64];
	inet_ntop(AF_INET, &ip, ips, sizeof(ips));
	int pfd[2];
	if (pipe(pfd) != 0) return -1;
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, pfd[1], STDOUT_FILENO);
	posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addclose(&fa, pfd[0]);
	char *argv[] = { "/usr/sbin/arp", "-n", ips, NULL };
	char *envp[] = { NULL };
	pid_t pid;
	int rc = posix_spawn(&pid, argv[0], &fa, NULL, argv, envp);
	posix_spawn_file_actions_destroy(&fa);
	close(pfd[1]);
	if (rc != 0) { close(pfd[0]); return -1; }
	char buf[512];
	size_t got = 0;
	ssize_t r;
	while (got + 1 < sizeof(buf) && (r = read(pfd[0], buf + got, sizeof(buf) - 1 - got)) > 0) got += (size_t)r;
	buf[got] = '\0';
	close(pfd[0]);
	int st;
	waitpid(pid, &st, 0);
	char *at = strstr(buf, " at ");
	if (!at) return -1;
	char mac[32] = {0};
	if (sscanf(at + 4, "%31s", mac) != 1) return -1;
	return norm_mac(mac, out);
}

int net_info(struct NetInfo *ni) {
	memset(ni, 0, sizeof(*ni));
	// the local address the default route uses (a UDP connect sends nothing)
	struct sockaddr_in to = {0};
	to.sin_family = AF_INET;
	to.sin_port = htons(9);
	inet_pton(AF_INET, "1.1.1.1", &to.sin_addr);
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return -1;
	if (connect(s, (struct sockaddr *)&to, sizeof(to)) != 0) { close(s); return -1; }
	struct sockaddr_in me;
	socklen_t ml = sizeof(me);
	getsockname(s, (struct sockaddr *)&me, &ml);
	close(s);
	inet_ntop(AF_INET, &me.sin_addr, ni->local, sizeof(ni->local));

	struct ifaddrs *ifs = NULL;
	if (getifaddrs(&ifs) != 0) return -1;
	int found = -1;
	for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
		if (((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr != me.sin_addr.s_addr) continue;
		if (!(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
		inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr, ni->bcast, sizeof(ni->bcast));
		strlcpy(ni->ifname, i->ifa_name, sizeof(ni->ifname));
		found = 0;
		break;
	}
	freeifaddrs(ifs);
	if (found) return -1;
	struct in_addr gw;
	if (default_gw(&gw) == 0) {
		inet_ntop(AF_INET, &gw, ni->gw, sizeof(ni->gw));
		arp_mac(gw, ni->gw_mac);
	}
	return 0;
}

int home_matches(const char *home_path, const char *gw_mac) {
	if (!gw_mac || !gw_mac[0]) return 0;
	FILE *f = fopen(home_path, "r");
	if (!f) return 0;
	char line[64] = {0};
	int ok = 0;
	if (fgets(line, sizeof(line), f)) {
		line[strcspn(line, " \t\r\n")] = '\0';
		char h[24], g[24];
		ok = norm_mac(line, h) == 0 && norm_mac(gw_mac, g) == 0 && !strcmp(h, g);
	}
	fclose(f);
	return ok;
}
