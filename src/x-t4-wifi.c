// x-t4-wifi · receive photos from a Fujifilm X-T4 in PC AUTO SAVE mode
// and save them into ~/Pictures/x-t4-inbox/.
//
// Built on libfuji (MIT, petabyt). Written by Claude (Anthropic), 19 nov 2026.
//
// Rules this file keeps:
// - only creates new files in the inbox. never deletes, moves or overwrites one.
//   (the one file it removes is its own half-written temp file.)
// - a file whose key (name + size + capture date) is in the ledger: skip.
//   same name + same size already in the inbox: skip.
//   same name, other size: write beside it as NAME-1.EXT, NAME-2.EXT ...
// - RAF stays on the card (D-009): a `left` line, no download.
// - never deletes, formats or changes anything on the camera. never sets 0xD228.
// - keeps the camera's file name and file date.
// - no root. `--daemon` is for the user launch agent x-t4-wifi.collect (D-008).
// - send-on (D-017, places.c): each saved file is copied to the places in send-on.conf,
//   checked by sha256. never overwrites there. the inbox copy stays.
// - card check (D-018, places.c): reads a card, never writes, deletes or renames on it.
// - tether (P1, D-016, D-020, tether.c): the camera in WIRELESS TETHER SHOOTING FIXED.
//   each memory copy is saved under the card name (0xD154 shot counter - offset),
//   then cleared from camera MEMORY only, after its ledger line is on disk.
//   one function calls ptp_delete_object: clear_copy(). the card is never touched.

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <ftw.h>
#include <dirent.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <pthread.h>
#include <libpict.h>
#include <fuji.h>
#include <fujiptp.h>
#include <app.h>
#include "ledger.h"
#include "places.h"
#include "cloud.h"
#include "tether.h"
#include "version.h" // made by cmake from the VERSION file

extern char **environ;

// The camera is registered to a computer named "libfuji" (19 nov 2026).
// Changing this name means the camera must be registered again.
#define CLIENT_NAME "libfuji"
// Name sent in the PTP/IP handshake. Same as the proven test run.
#define HANDSHAKE_NAME "fudge"

#define PYTHON "/usr/bin/python3"
#define OSASCRIPT "/usr/bin/osascript"

static int verbose = 0;
static int probe_step = 0;
static int probe_from = 0, probe_to = 0;
static volatile sig_atomic_t cancelled = 0;

// daemon watchdog (gate fix 14): a session with no progress for 5 min exits; launchd restarts.
// fuji_setup's wait-for-access loop has no timeout and does not look at SIGTERM.
// a tether session: no reply from the camera for 60 s ends it (P1).
#define WATCHDOG_SECS 300
#define TETHER_WATCHDOG_SECS 60
static int watchdog_on = 0;
static unsigned watchdog_secs = WATCHDOG_SECS;
static void kick(void) { if (watchdog_on) alarm(watchdog_secs); }
static void on_alarm(int sig) {
	(void)sig;
	static const char msg[] = "watchdog no progress · exit 1\n";
	(void)!write(STDOUT_FILENO, msg, sizeof(msg) - 1);
	_exit(1);
}

// ---------- log hooks libfuji and libpict call ----------

void ptp_verbose_log(struct PtpRuntime *r, const char *fmt, ...) {
	if (!verbose) return;
	printf("ptp  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
}
void ptp_error_log(struct PtpRuntime *r, const char *fmt, ...) {
	if (!verbose) return;
	printf("err  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
	putchar('\n');
}
void ptp_panic(const char *fmt, ...) {
	fprintf(stderr, "abort  ");
	va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a);
	fputc('\n', stderr);
	abort();
}
void plat_dbg(char *fmt, ...) {
	if (!verbose) return;
	printf("dbg  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
	putchar('\n');
}
void app_print(struct PtpRuntime *r, char *fmt, ...) {
	if (!verbose) return;
	printf("app  ");
	va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
	putchar('\n');
}
void tester_log(struct PtpRuntime *r, char *fmt, ...) {}
void tester_fail(struct PtpRuntime *r, char *fmt, ...) {}

int fuji_discovery_check_cancel(struct PtpRuntime *r) { return cancelled; }
int app_check_thread_cancel(struct PtpRuntime *r) { return cancelled; }
void app_report_download_speed(struct PtpRuntime *r, long time, size_t size) {}
int plat_update_object_info(struct PtpRuntime *r, int handle, const struct PtpObjectInfo *oi) { return 0; }
void app_update_storage_info(struct PtpRuntime *r) {}
// Only used by tether modes. This tool refuses those modes.
int app_ptp_download_file(struct PtpRuntime *r, struct PtpObjectInfo *oi, int object_id, unsigned int max_chunk_size, int index) { return 0; }
int app_queue_file_for_download(struct PtpRuntime *r, int object_id) { return 0; }
void app_send_cam_name(struct PtpRuntime *r, const char *name) {
	printf("camera   %s\n", name);
}

// ---------- helpers ----------

static double now_s(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void stamp(char out[24]) {
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, 24, "%Y-%m-%d %H:%M:%S", &tm);
}

static void on_signal(int sig) { (void)sig; cancelled = 1; }

// PTP date "YYYYMMDDThhmmss" (camera local time) -> time_t. -1 if not readable.
static time_t ptp_date(const char *s) {
	struct tm tm = {0};
	if (strlen(s) < 15 || s[8] != 'T') return -1;
	if (sscanf(s, "%4d%2d%2dT%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
			&tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) return -1;
	tm.tm_year -= 1900;
	tm.tm_mon -= 1;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

// Run a program with argv, no shell. Output goes where ours goes. Our ledger and
// lock fds are O_CLOEXEC, so the child gets neither. After 120 s: SIGKILL.
// Returns its exit code or -1.
#define CHILD_SECS 120
static int run_child(char *const argv[]) {
	fflush(stdout);
	pid_t pid;
	if (posix_spawn(&pid, argv[0], NULL, NULL, argv, environ) != 0) return -1;
	int st = 0;
	for (int waited_ms = 0; ; waited_ms += 200) {
		pid_t w = waitpid(pid, &st, WNOHANG);
		if (w == pid) break;
		if (w < 0 && errno != EINTR) return -1;
		if (waited_ms >= CHILD_SECS * 1000) {
			kill(pid, SIGKILL);
			while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
			printf("fail     %s killed after %d s\n", argv[0], CHILD_SECS);
			return -1;
		}
		usleep(200 * 1000);
	}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

struct Sink {
	int fd;
	unsigned long long written;
	int io_error;
};

static int sink_add(void *arg, void *buf, unsigned int len, unsigned int offset, unsigned int total) {
	struct Sink *s = arg;
	if (offset != s->written) { s->io_error = 1; return -1; }
	const uint8_t *p = buf;
	unsigned int left = len;
	while (left) {
		ssize_t w = write(s->fd, p, left);
		if (w < 0) { if (errno == EINTR) continue; s->io_error = 1; return -1; }
		p += w; left -= (unsigned int)w;
	}
	s->written += len;
	kick();
	if (verbose) printf("         %llu / %u\n", s->written, total);
	return 0;
}

// ---------- the job ----------

struct Totals {
	int offered, in_range, saved, skipped, failed, not_photo, left;
	int unnamed, cleared; // tether: saved without a certain name · memory copies cleared
	unsigned long long bytes;
	double secs_in_transfer;
};

struct Job {
	const char *dir;
	int list_only;
	char cut[LEDGER_DATE_LEN];
	struct Ledger *ledger; // fd -1 when read-only (list mode)
	struct Totals t;
	int ledger_fail;                // an append failed: the session ends as failed
	char newest[LEDGER_DATE_LEN];   // newest capture date seen in the walk
	int tether;                     // 1: a tether session (the only kind that may clear a memory copy)
	struct TetherCal *cal;          // PC AUTO SAVE: card files seen, to check the tether offset
};

// tether state files (P1)
struct TetherPaths { char offset[1024], tsv[1024], home[1024]; };
static struct TetherPaths tpaths;

// 0, or -1 when the ledger line could not be written (the session then ends as failed).
static int note(struct Job *j, const char *name, unsigned long long size, const char *date, const char *status) {
	if (j->list_only || j->ledger->fd < 0) return 0;
	if (ledger_find(j->ledger, name, size, date) >= 0) return 0;
	if (ledger_append(j->ledger, name, size, date, status) != 0) {
		printf("fail     ledger write %s (%s)\n", name, strerror(errno));
		j->ledger_fail = 1;
		j->t.failed++;
		return -1;
	}
	return 0;
}

// Choose the target path. Returns 0 = write to path, 1 = skip (same name + size).
static int pick_target(const char *dir, const char *name, unsigned int size, char *out, size_t outlen, int *suffixed) {
	struct stat st;
	*suffixed = 0;
	snprintf(out, outlen, "%s/%s", dir, name);
	if (lstat(out, &st) != 0) return 0;
	if (S_ISREG(st.st_mode) && (unsigned long long)st.st_size == size) return 1;

	const char *dot = strrchr(name, '.');
	size_t stem = dot ? (size_t)(dot - name) : strlen(name);
	const char *ext = dot ? dot : "";
	for (int i = 1; i < 1000; i++) {
		snprintf(out, outlen, "%s/%.*s-%d%s", dir, (int)stem, name, i, ext);
		if (lstat(out, &st) != 0) { *suffixed = 1; return 0; }
		if (S_ISREG(st.st_mode) && (unsigned long long)st.st_size == size) return 1;
	}
	return -1;
}

// Saves one camera file into the inbox as `name` (PC AUTO SAVE: the camera's name;
// tether: the card name from the counter), ledger status `status` once it is whole.
static int save_one_as(struct PtpRuntime *r, int handle, const struct PtpObjectInfo *oi, struct Job *j,
		const char *name, const char *status) {
	struct Totals *t = &j->t;
	char path[1024];
	int suffixed = 0;
	int pick = pick_target(j->dir, name, oi->compressed_size, path, sizeof(path), &suffixed);
	if (pick == 1) {
		printf("skip     %-14s %10u  in inbox\n", name, oi->compressed_size);
		t->skipped++;
		return note(j, name, oi->compressed_size, oi->date_created, "seeded");
	}
	if (pick < 0) {
		printf("fail     %-14s no free name\n", name);
		t->failed++;
		return 0;
	}

	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s/.x-t4-wifi-%d-%08x.part", j->dir, (int)getpid(), arc4random());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd < 0) {
		printf("fail     %-14s cannot create temp file (%s)\n", name, strerror(errno));
		t->failed++;
		return 0;
	}

	struct Sink s = { .fd = fd };
	double t0 = now_s();
	int rc = fuji_download_file(r, handle, sink_add, &s);
	double dt = now_s() - t0;

	int ok = (rc == 0 && !s.io_error && s.written == oi->compressed_size);
	if (ok && fsync(fd) != 0) ok = 0;

	time_t when = ptp_date(oi->date_created);
	if (ok && when != -1) {
		struct timeval tv[2] = { { when, 0 }, { when, 0 } };
		futimes(fd, tv);
	}
	close(fd);

	if (ok) {
		// link() never replaces an existing file. EEXIST means someone made it meanwhile.
		if (link(tmp, path) != 0) {
			printf("fail     %-14s cannot place file (%s)\n", name, strerror(errno));
			ok = 0;
		}
	}
	unlink(tmp); // our own temp name only

	if (!ok) {
		printf("fail     %-14s got %llu of %u bytes (rc %d)\n", name, s.written, oi->compressed_size, rc);
		t->failed++;
		// a PTP I/O error ends the session
		return (rc == PTP_IO_ERR || rc == PTP_CANCELLED) ? rc : 0;
	}

	t->saved++;
	t->bytes += s.written;
	t->secs_in_transfer += dt;
	const char *base = strrchr(path, '/') + 1;
	printf("saved    %-14s %10u  %5.1fs  %5.2f MB/s%s%s\n", base, oi->compressed_size, dt,
		dt > 0 ? s.written / 1e6 / dt : 0.0,
		suffixed ? "  renamed · inbox has another " : "",
		suffixed ? name : "");
	// the file is whole on disk: only now the ledger line
	return note(j, name, oi->compressed_size, oi->date_created, status);
}

static int save_one(struct PtpRuntime *r, int handle, const struct PtpObjectInfo *oi, struct Job *j) {
	return save_one_as(r, handle, oi, j, oi->filename, "saved");
}

static int probe(struct PtpRuntime *r, int n) {
	int rc = 0;
	if (probe_from > 0) {
		for (int h = probe_from; h <= probe_to && h <= n && !cancelled; h++) {
			rc = fuji_get_events(r);
			if (rc) break;
			struct PtpObjectInfo oi;
			rc = ptp_get_object_info(r, h, &oi);
			if (rc == PTP_CHECK_CODE) { printf("probe    #%-5d refused, camera code %04x\n", h, ptp_get_return_code(r)); rc = 0; continue; }
			if (rc) { printf("probe    #%d  no info (%d)\n", h, rc); break; }
			printf("probe    #%-5d %-14s %10u  %s  format %04x\n", h, oi.filename, oi.compressed_size, oi.date_created, oi.obj_format);
		}
		return rc;
	}
	// read-only map of the card: one file every probe_step handles, plus the last one.
	for (int h = 1; h <= n && !cancelled; h = (h == n) ? n + 1 : (h + probe_step > n ? n : h + probe_step)) {
		rc = fuji_get_events(r);
		if (rc) break;
		struct PtpObjectInfo oi;
		rc = ptp_get_object_info(r, h, &oi);
		if (rc) { printf("probe    #%d  no info (%d)\n", h, rc); if (rc != PTP_CHECK_CODE) break; rc = 0; continue; }
		printf("probe    #%-5d %-14s %s\n", h, oi.filename, oi.date_created);
	}
	return rc;
}

// The camera lists the card in blocks, each by file number (D-006):
// A one-file frames · B macOS ._ files · C RAF+JPEG pairs.
// New files land at the end of a block. So: find each block's end (a drop in
// capture date), then walk back from it, newest first, until a file is older
// than the cut date. Handles shift between sessions; none is ever stored.
static void see_date(struct Job *j, const char *d) {
	if (ptp_date(d) != -1 && strcmp(d, j->newest) > 0) strlcpy(j->newest, d, sizeof(j->newest));
}

static int walk(struct PtpRuntime *r, int n, struct Job *j) {
	struct Totals *t = &j->t;
	int rc = 0;
	time_t *dates = calloc((size_t)n + 2, sizeof(time_t)); // 0 = not read yet
	char *seen = calloc((size_t)n + 2, 1);
	int *ends = calloc((size_t)n + 2, sizeof(int));
	if (!dates || !seen || !ends) ptp_panic("calloc");
	int nends = 0;
	if (n > 0) ends[nends++] = n;

	#define DATE_AT(h, out) do { \
		if (dates[h] == 0) { \
			rc = fuji_get_events(r); if (rc) goto walk_end; \
			struct PtpObjectInfo _oi; \
			rc = ptp_get_object_info(r, (h), &_oi); \
			if (rc == PTP_CHECK_CODE) { rc = 0; _oi.date_created[0] = '\0'; } \
			else if (rc) { printf("fail     #%d  no object info (%d)\n", (h), rc); t->failed++; goto walk_end; } \
			see_date(j, _oi.date_created); \
			time_t _d = ptp_date(_oi.date_created); \
			dates[h] = (_d == -1 || _d == 0) ? 1 : _d; \
		} \
		(out) = dates[h]; \
	} while (0)

	const int step = 50;
	int prev_h = 0;
	time_t prev_d = 0;
	for (int h = 1; n > 0 && h <= n && !cancelled; h = (h == n) ? n + 1 : (h + step > n ? n : h + step)) {
		time_t d;
		DATE_AT(h, d);
		if (prev_h && d < prev_d) {
			int lo = prev_h, hi = h;
			time_t dlo = prev_d;
			while (hi - lo > 1 && !cancelled) {
				int mid = lo + (hi - lo) / 2;
				time_t dm;
				DATE_AT(mid, dm);
				if (dm >= dlo) { lo = mid; dlo = dm; } else hi = mid;
			}
			ends[nends++] = lo;
		}
		prev_h = h; prev_d = d;
	}
	printf("runs     %d  ends at", nends);
	for (int i = 0; i < nends; i++) printf(" #%d", ends[i]);
	printf("  cut %s\n", j->cut);

	for (int e = 0; e < nends && !cancelled; e++) {
		for (int h = ends[e]; h >= 1 && !seen[h] && !cancelled; h--) {
			seen[h] = 1;
			kick();
			// let the camera settle between files; libfuji's notes say it stalls without event polls
			rc = fuji_get_events(r);
			if (rc) { printf("fail     event poll (%d)\n", rc); t->failed++; goto walk_end; }

			struct PtpObjectInfo oi;
			rc = ptp_get_object_info(r, h, &oi);
			if (rc == PTP_CHECK_CODE) {
				// macOS ._ files on the card refuse with 200f (D-006). not a photo.
				printf("notphoto #%d  refused %04x\n", h, ptp_get_return_code(r));
				t->not_photo++;
				rc = 0;
				continue;
			}
			if (rc) {
				printf("fail     #%d  no object info (%d)\n", h, rc);
				t->failed++;
				goto walk_end;
			}

			see_date(j, oi.date_created);
			if (j->cal) tether_cal_see(j->cal, tpaths.tsv, oi.filename, oi.compressed_size, oi.date_created);
			enum Pick p = ledger_pick(j->ledger, oi.filename, oi.compressed_size, oi.date_created, j->cut);
			if (p == PICK_NOT_PHOTO) {
				printf("notphoto #%d  '%s'\n", h, oi.filename);
				t->not_photo++;
				continue;
			}
			if (p == PICK_OLDER) {
				if (verbose) printf("stop     #%d %s %s is older than the cut\n", h, oi.filename, oi.date_created);
				break;
			}
			t->in_range++;
			if (p == PICK_LEFT) {
				// D-009: only JPG, JPEG, MOV come. the rest stays on the card with a ledger line.
				printf("left     %-14s %10u  %s\n", oi.filename, oi.compressed_size, oi.date_created);
				if (j->list_only) continue;
				if (note(j, oi.filename, oi.compressed_size, oi.date_created, "left") != 0) { rc = -1; goto walk_end; }
				t->left++; // only new left lines of this session
				continue;
			}
			if (p == PICK_HIT) {
				if (verbose) printf("skip     %-14s %10u  in ledger\n", oi.filename, oi.compressed_size);
				t->skipped++;
				continue;
			}
			if (j->list_only) {
				printf("offered  %-14s %10u  %s\n", oi.filename, oi.compressed_size, oi.date_created);
				continue;
			}
			rc = save_one(r, h, &oi, j);
			if (rc) goto walk_end;
		}
	}
	if (cancelled) goto walk_end;
	// every run walked to its cut. if the walk was clean, the floor may move up (gate fix 6b):
	// newest capture date seen, capped at the Mac's clock, minus 48 h (a camera clock set back for travel).
	if (!j->list_only && j->ledger->fd >= 0 && t->failed == 0 && strcmp(j->cut, j->ledger->floor) == 0 && j->newest[0]) {
		time_t newest = ptp_date(j->newest), now = time(NULL);
		if (newest > now) newest = now;
		char cand[LEDGER_DATE_LEN];
		ledger_fmt_date((long long)newest - 48 * 3600, cand);
		int raised = ledger_raise_floor(j->ledger, cand);
		if (raised < 0) { printf("fail     floor write (%s)\n", strerror(errno)); j->ledger_fail = 1; t->failed++; }
		else if (raised) printf("floor    %s\n", cand);
	}
	free(dates); free(seen); free(ends);
	return rc;

	walk_end:
	#undef DATE_AT
	free(dates); free(seen); free(ends);
	return rc ? rc : -1;
}

// TCP connect and the PTP/IP handshake. 0, or the error (the socket is closed).
static int connect_camera(struct PtpRuntime *r, struct DiscoverInfo *info) {
	kick();
	usleep(100000); // the camera needs a moment before the TCP connect (as in libfuji's test)
	printf("connect  %s:%d\n", info->camera_ip, info->camera_port);

	fuji_reset_ptp(r);
	r->connection_type = PTP_IP_USB;
	fuji_get(r)->transport = info->transport;
	strlcpy(fuji_get(r)->ip_address, info->camera_ip, sizeof(fuji_get(r)->ip_address));
	if (ptpip_connect(r, info->camera_ip, info->camera_port, 0)) {
		printf("fail     no connect %s:%d\n", info->camera_ip, info->camera_port);
		return -1;
	}

	int rc = fuji_setup(r, HANDSHAKE_NAME);
	if (rc) {
		printf("fail     setup (%d)\n", rc);
		ptpip_device_close(r);
		return rc;
	}
	return 0;
}

static int run_session(struct PtpRuntime *r, struct DiscoverInfo *info, struct Job *j, int *connected) {
	*connected = 0;
	int rc = connect_camera(r, info);
	if (rc) return rc;
	*connected = 1;

	fujipriv_t *f = fuji_get(r);
	if (verbose) printf("state    camera_state %d  transport %d\n", f->camera_state, f->transport);
	int n = f->num_objects;
	if (n < 0) n = 0;
	j->t.offered = n;
	printf("on card  %d\n", n);

	if (probe_from > 0 || probe_step > 0) rc = probe(r, n);
	else rc = walk(r, n, j);

	if (rc != PTP_IO_ERR) ptp_close_session(r);
	ptpip_device_close(r);
	return rc;
}

// ---------- tether session (P1) ----------

// A device property as a little-endian number (2 or 4 bytes). -1 when refused.
// *err: a lost link (anything but a refusal).
static long read_prop(struct PtpRuntime *r, int code, int *err) {
	ptp_mutex_lock(r);
	int rc = ptp_get_prop_value(r, code);
	long v = -1;
	if (rc == 0) {
		unsigned n = (unsigned)ptp_get_payload_length(r);
		const uint8_t *p = (const uint8_t *)ptp_get_payload(r);
		if (n >= 4) v = (long)p[0] | (long)p[1] << 8 | (long)p[2] << 16 | (long)p[3] << 24;
		else if (n >= 2) v = (long)p[0] | (long)p[1] << 8;
	}
	ptp_mutex_unlock(r);
	*err = (rc && rc != PTP_CHECK_CODE) ? rc : 0;
	return v;
}

// The ONLY call of ptp_delete_object in this tool. It clears a frame copy from camera
// memory, never the card (D-016). The rule is tether_may_delete (test H2):
// a tether session, store 10000001 or 10000002, a ledger line on disk that says safe.
static int clear_copy(struct PtpRuntime *r, struct Job *j, uint32_t handle, const struct PtpObjectInfo *oi, const char *name) {
	long k = ledger_find_sd(j->ledger, oi->compressed_size, oi->date_created);
	const char *st = k >= 0 ? j->ledger->items[k].status : NULL;
	if (!tether_may_delete(j->tether, oi->storage_id, st)) {
		const char *why = !j->tether ? "not tether"
			: (oi->storage_id != TETHER_STORE_STILL && oi->storage_id != TETHER_STORE_LIVE) ? "store"
			: st ? st : "no ledger line";
		printf("keep     #%u %s · %s\n", handle, name, why);
		return 0;
	}
	int rc = ptp_delete_object(r, (int)handle);
	if (rc == 0) {
		j->t.cleared++;
		printf("cleared  #%u %s · camera memory\n", handle, name);
		return 0;
	}
	printf("fail     clear #%u %s (%d, code %04x)\n", handle, name, rc, ptp_get_return_code(r));
	return rc == PTP_CHECK_CODE ? 0 : rc;
}

#define TETHER_MAX 64
static long tether_prev = -1;     // the counter at the last batch of this session
static uint32_t refused_last = 0; // log a foreign store once

// One look at camera memory. New copies are named, saved, put in the ledger, then cleared.
static int tether_batch(struct PtpRuntime *r, struct Job *j, int *frames) {
	*frames = 0;
	int err;
	// counter, list, counter: a shot between the two reads would shift every name
	long c1 = read_prop(r, TETHER_COUNTER_PROP, &err);
	if (err) return err;
	struct PtpArray *a = NULL;
	int rc = ptp_get_object_handles(r, -1, 0, 0, &a);
	if (rc) return rc == PTP_CHECK_CODE ? 0 : rc;
	if (a->length == 0) { free(a); return 0; }
	long c2 = read_prop(r, TETHER_COUNTER_PROP, &err);
	if (err) { free(a); return err; }
	if (c1 != c2) { printf("counter  moved %ld to %ld · read again\n", c1, c2); free(a); return 0; }

	int n = (int)a->length > TETHER_MAX ? TETHER_MAX : (int)a->length;
	uint32_t hs[TETHER_MAX];
	for (int i = 0; i < n; i++) hs[i] = a->data[i];
	free(a);
	for (int i = 1; i < n; i++) for (int k = i; k > 0 && hs[k] < hs[k - 1]; k--) { uint32_t x = hs[k]; hs[k] = hs[k - 1]; hs[k - 1] = x; }

	struct MemObj mo[TETHER_MAX];
	struct PtpObjectInfo ois[TETHER_MAX];
	int nn = 0;
	for (int i = 0; i < n && !cancelled; i++) {
		struct PtpObjectInfo oi;
		rc = ptp_get_object_info(r, (int)hs[i], &oi);
		if (rc == PTP_CHECK_CODE) continue;
		if (rc) return rc;
		kick();
		if (oi.storage_id != TETHER_STORE_STILL && oi.storage_id != TETHER_STORE_LIVE) {
			if (hs[i] != refused_last) printf("refuse   #%u store %08x · not a memory store\n", hs[i], oi.storage_id);
			refused_last = hs[i];
			continue;
		}
		long k = ledger_find_sd(j->ledger, oi.compressed_size, oi.date_created);
		if (k >= 0) {
			// seen before: a crash between ledger line and clear (risk 4), or a kept unnamed copy
			if (strcmp(j->ledger->items[k].status, "unnamed") != 0) {
				printf("known    #%u %s · %s\n", hs[i], j->ledger->items[k].name, j->ledger->items[k].status);
				rc = clear_copy(r, j, hs[i], &oi, j->ledger->items[k].name);
				if (rc) return rc;
			}
			continue;
		}
		mo[nn].handle = hs[i];
		strlcpy(mo[nn].name, oi.filename, sizeof(mo[nn].name));
		mo[nn].size = oi.compressed_size;
		strlcpy(mo[nn].date, oi.date_created, sizeof(mo[nn].date));
		ois[nn] = oi;
		nn++;
	}
	if (nn == 0) return 0;

	long off = tether_offset_read(tpaths.offset);
	struct TName tn[TETHER_MAX];
	const char *why = tether_name_batch(mo, nn, c1, off, tether_prev, tn);
	tether_prev = c1;
	printf("batch    %d new · counter %ld · offset %ld%s%s\n", nn, c1, off, why ? " · unnamed " : "", why ? why : "");

	for (int i = 0; i < nn && !cancelled; i++) {
		const struct PtpObjectInfo *oi = &ois[i];
		const char *status;
		if (ledger_is_wanted(mo[i].name)) {
			status = tn[i].unnamed ? "unnamed" : "guess";
			rc = save_one_as(r, (int)mo[i].handle, oi, j, tn[i].name, status);
			if (rc) return rc;
		} else {
			// D-009: RAF and others are not downloaded. a ledger line, then the copy is cleared.
			status = tn[i].unnamed ? "unnamed" : "left";
			printf("left     %-14s %10u  %s\n", tn[i].name, oi->compressed_size, oi->date_created);
			if (note(j, tn[i].name, oi->compressed_size, oi->date_created, status) != 0) return -1;
			j->t.left++;
		}
		long k = ledger_find_sd(j->ledger, oi->compressed_size, oi->date_created);
		if (k >= 0) {
			if (tether_log_append(tpaths.tsv, tn[i].name, oi->compressed_size, oi->date_created,
					tn[i].count, off, (long)mo[i].handle, j->ledger->items[k].status) != 0)
				printf("fail     tether log %s (%s)\n", tpaths.tsv, strerror(errno));
			if (!strcmp(j->ledger->items[k].status, "unnamed")) j->t.unnamed++;
		}
		rc = clear_copy(r, j, mo[i].handle, oi, tn[i].name);
		if (rc) return rc;
		(*frames)++;
	}
	return 0;
}

static void after_session(const struct Job *j, const char *sort_script, size_t from);

// The session lives while the camera is on. A burst ends after 20 s with no new frame:
// sort, send on, one notification.
#define BURST_SECS 20
static int run_tether(struct PtpRuntime *r, struct Job *j, const char *sort_script) {
	tether_prev = -1;
	long last_free = -2;
	double last_frame = 0;
	int open = 0, rc = 0;
	size_t from = j->ledger->n;
	unsigned old_secs = watchdog_secs;
	watchdog_secs = TETHER_WATCHDOG_SECS;
	printf("tether   session open\n");
	while (!cancelled) {
		kick();
		rc = fuji_get_events(r);
		if (rc) { printf("lost     events (%d)\n", rc); break; }
		int err;
		long fr = read_prop(r, TETHER_FREE_PROP, &err);
		if (err) { rc = err; printf("lost     memory read (%d)\n", rc); break; }
		if (fr != last_free) { printf("memory   0xD20E %ld\n", fr); last_free = fr; } // logged, not acted on
		int frames = 0;
		rc = tether_batch(r, j, &frames);
		if (rc) { printf("lost     batch (%d)\n", rc); break; }
		if (frames) { last_frame = now_s(); open = 1; }
		if (open && now_s() - last_frame >= BURST_SECS) {
			alarm(0); // the sort may take a while; the camera link is idle meanwhile
			printf("burst    saved %d · unnamed %d · left %d · cleared %d · failed %d\n",
				j->t.saved, j->t.unnamed, j->t.left, j->t.cleared, j->t.failed);
			after_session(j, sort_script, from);
			memset(&j->t, 0, sizeof(j->t));
			from = j->ledger->n;
			open = 0;
			kick();
		}
		for (int i = 0; i < 2 && !cancelled; i++) sleep(1);
	}
	alarm(0);
	if (open || j->t.failed) {
		printf("burst    saved %d · unnamed %d · left %d · cleared %d · failed %d\n",
			j->t.saved, j->t.unnamed, j->t.left, j->t.cleared, j->t.failed);
		after_session(j, sort_script, from);
	}
	watchdog_secs = old_secs;
	return rc;
}

// ---------- announce (P1) ----------
// Our own PCSS datagram to the broadcast address of the active interface, once a
// second, only when the gateway mac is the one in `home`. Else silent.

static volatile int in_session = 0;
static void *announcer(void *arg) {
	(void)arg;
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) { printf("announce no socket (%s)\n", strerror(errno)); return NULL; }
	int b = 1;
	setsockopt(s, SOL_SOCKET, SO_BROADCAST, &b, sizeof(b));
	int state = -1, fails = 0;
	unsigned tick = 0;
	struct NetInfo ni;
	char msg[256];
	while (!cancelled) {
		if (tick++ % 10 == 0) {
			int up = net_info(&ni) == 0;
			int on = up && home_matches(tpaths.home, ni.gw_mac);
			if (on != state) {
				if (on) printf("announce on · %s %s -> %s:%d\n", ni.ifname, ni.local, ni.bcast, PCSS_PORT);
				else printf("announce off · %s\n", up ? "not home" : "no network");
				state = on;
			}
			if (on) pcss_message(msg, sizeof(msg), ni.local);
		}
		if (state == 1 && !in_session && pcss_send(s, ni.bcast, PCSS_PORT, msg) != 0 && fails++ < 3)
			printf("announce send failed (%s)\n", strerror(errno));
		sleep(1);
	}
	close(s);
	return NULL;
}

static int print_net(void) {
	struct NetInfo ni;
	if (net_info(&ni) != 0) { printf("net      none\n"); return 1; }
	printf("net      %s · %s · broadcast %s\n", ni.ifname, ni.local, ni.bcast);
	printf("gateway  %s\n", ni.gw[0] ? ni.gw : "-");
	printf("gateway-mac %s\n", ni.gw_mac[0] ? ni.gw_mac : "-");
	printf("home     %s · %s\n", home_matches(tpaths.home, ni.gw_mac) ? "yes" : "no", tpaths.home);
	return 0;
}

static void print_totals(const struct Job *j, double secs) {
	const struct Totals *t = &j->t;
	printf("on card  %d\n", t->offered);
	printf("offered  %d  since %s\n", t->in_range, j->cut);
	if (j->list_only) return;
	printf("saved    %d\n", t->saved);
	printf("left     %d\n", t->left);
	printf("skipped  %d\n", t->skipped);
	printf("failed   %d\n", t->failed);
	printf("notphoto %d\n", t->not_photo);
	printf("bytes    %llu  (%.1f MB)\n", t->bytes, t->bytes / 1e6);
	printf("time     %.1f s session · %.1f s in transfer\n", secs, t->secs_in_transfer);
	if (t->secs_in_transfer > 0)
		printf("speed    %.2f MB/s\n", t->bytes / 1e6 / t->secs_in_transfer);
}

// ---------- send-on settings (P2) ----------

struct Onward {
	char conf[1024], sent[1024], cache[1024], ledger[1024], inbox[1024];
};
static struct Onward onward;

// " · sent N · clash N · missing N · ssd N waiting", only the parts above 0.
static void send_marks(const struct Places *ps, const struct SendTotals *s, char *out, size_t len) {
	size_t n = strlen(out);
	if (s->sent) n += snprintf(out + n, len - n, " · sent %d", s->sent);
	if (s->clash) n += snprintf(out + n, len - n, " · clash %d", s->clash);
	if (s->missing) n += snprintf(out + n, len - n, " · missing %d", s->missing);
	if (s->failed) n += snprintf(out + n, len - n, " · send failed %d", s->failed);
	for (int i = 0; i < ps->n && n < len; i++)
		if (s->waiting[i]) n += snprintf(out + n, len - n, " · %s %d waiting", ps->p[i].name, s->waiting[i]);
}

static void print_send(const struct Places *ps, const struct SendTotals *s) {
	printf("send-on  sent %d · hits %d · clash %d · failed %d · missing %d · date off %d · done before %d",
		s->sent, s->hits, s->clash, s->failed, s->missing, s->date_off, s->already);
	for (int i = 0; i < ps->n; i++) printf(" · %s %d waiting", ps->p[i].name, s->waiting[i]);
	printf("\n");
}

// Loads send-on.conf. A refused file: one log line, send-on off (fix 9). 0 ok · -1 refused.
static int load_places(struct Places *ps) {
	int bad = 0;
	if (places_load(ps, onward.conf, &bad) < 0) {
		printf("refused  %s line %d · send-on off\n", onward.conf, bad);
		return -1;
	}
	return 0;
}

// Runs send-on from ledger index `from`. Returns 1 if there is something to tell.
// try_only: never waits for another send-on (the session thread, fix 8).
static int send_now(struct Places *ps, struct SendTotals *s, size_t from, int try_only) {
	memset(s, 0, sizeof(*s));
	if (load_places(ps) < 0) { s->failed = 1; return 1; }
	if (ps->n == 0) return 0; // no config: send-on is off
	if (sendon_run(ps, onward.ledger, onward.inbox, onward.sent, onward.cache, from, try_only, s) != 0) s->failed++;
	if (s->busy) { printf("send-on  busy · the watcher takes it\n"); return 0; }
	print_send(ps, s);
	return s->sent || s->clash || s->failed || s->missing;
}

static int no_notify = 0;
static void notify_body(const char *body) {
	printf("mark     %s\n", body);
	if (no_notify) return;
	char script[300];
	snprintf(script, sizeof(script), "display notification \"%s\" with title \"x-t4-wifi\"", body);
	char *argv[] = { OSASCRIPT, "-e", script, NULL };
	int rc = run_child(argv);
	if (rc != 0) printf("fail     notification exit %d\n", rc);
}

// send-on run by the watcher or by hand: one mark when there is something to tell
static void send_and_mark(size_t from) {
	struct Places ps;
	struct SendTotals s;
	if (send_now(&ps, &s, from, 0)) {
		char body[240] = "send-on";
		send_marks(&ps, &s, body, sizeof(body));
		notify_body(body);
	}
}

static volatile int send_wanted = 0; // the session thread asks the watcher for a send-on

// `from`: the ledger size before the session, so only this burst is sent here.
static void after_session(const struct Job *j, const char *sort_script, size_t from) {
	const struct Totals *t = &j->t;
	if (t->saved > 0 && sort_script[0]) {
		printf("sort     %s\n", sort_script);
		char *argv[] = { PYTHON, "-I", (char *)sort_script, "--sort", (char *)j->dir, NULL };
		int rc = run_child(argv);
		if (rc != 0) printf("fail     sort exit %d\n", rc);
	}
	struct Places ps;
	struct SendTotals s;
	memset(&ps, 0, sizeof(ps));
	int tell = 0;
	if (t->saved > 0) {
		tell = send_now(&ps, &s, from, 1);
		if (s.busy) { send_wanted = 1; memset(&s, 0, sizeof(s)); }
	} else memset(&s, 0, sizeof(s));
	if (!(t->saved > 0 || t->failed > 0 || t->left > 0 || tell)) return; // nothing new: totals in the log only
	char body[240];
	snprintf(body, sizeof(body), "saved %d · left %d · skipped %d · failed %d", t->saved, t->left, t->skipped, t->failed);
	if (t->unnamed > 0) { size_t L = strlen(body); snprintf(body + L, sizeof(body) - L, " · unnamed %d", t->unnamed); }
	send_marks(&ps, &s, body, sizeof(body));
	notify_body(body);
}

// ---------- card check (P3) ----------

static int card_full = 0;

// D-020: every card read checks the tether offset (stat only, the card is never opened).
static void cal_report(struct TetherCal *c) {
	long o = -1, nw = -1;
	int ch = tether_cal_finish(c, tpaths.tsv, tpaths.offset, &o, &nw);
	if (c->matched) printf("tether   card matches %d · confirmed %d\n", c->matched, c->confirmed);
	if (ch == 1) printf("offset   %ld -> %ld · from %s\n", o, nw, c->best_card);
	if (ch < 0) printf("fail     offset write %s (%s)\n", tpaths.offset, strerror(errno));
}

static void tether_check_card(const char *card) {
	struct TetherCal c;
	if (tether_cal_load(&c, tpaths.tsv) != 0) { printf("fail     tether log %s (%s)\n", tpaths.tsv, strerror(errno)); return; }
	if (c.n) {
		tether_cal_card(&c, tpaths.tsv, card);
		cal_report(&c);
	}
	tether_cal_free(&c);
}

// Returns the exit code: 0 safe · 1 not safe · 4 a place away · 2 no verdict.
static int card_check_now(const char *card) {
	struct Places ps;
	struct CardTotals c;
	char body[160];
	int rc;
	if (load_places(&ps) < 0) { rc = 2; snprintf(body, sizeof(body), "card · config"); }
	else {
		rc = card_check(&ps, card, onward.cache, card_full, &c);
		if (c.why[0]) snprintf(body, sizeof(body), "card · %s", c.why);
		else if (rc == 0) snprintf(body, sizeof(body), "card · safe");
		else snprintf(body, sizeof(body), "card · %d not safe", c.not_safe);
		printf("card     files %d · safe %d · not safe %d\n", c.files, c.safe, c.not_safe);
	}
	notify_body(body);
	tether_check_card(card);
	return rc;
}

// ---------- the volume watcher (daemon only) ----------
// First: the send-on backlog (not the session thread, fix 8). Then every 10 s:
// a place that comes back (ssd mounts) gets a send-on run and a new check of
// any card that was `away`; a new volume with DCIM/100_FUJI gets one card check.

#define WATCH_SECS 10
struct Seen { char key[300]; int away; };
static void *watcher(void *arg) {
	(void)arg;
	send_and_mark(0);
	int was[MAX_PLACES] = {0};
	int first = 1;
	struct Seen seen[16];
	int nseen = 0;
	while (!cancelled) {
		struct Places ps;
		int back = 0;
		if (places_load(&ps, onward.conf, NULL) >= 0) {
			for (int i = 0; i < ps.n; i++) {
				int now = place_present(&ps.p[i]);
				if (now && !was[i] && !first) { printf("mount    %s back\n", ps.p[i].name); back = 1; }
				was[i] = now;
			}
		}
		first = 0;
		if (back || send_wanted) { send_wanted = 0; send_and_mark(0); }

		// cards: keyed by volume name + device
		struct Seen now[16];
		int nnow = 0;
		DIR *d = opendir("/Volumes");
		if (d) {
			struct dirent *e;
			while ((e = readdir(d)) != NULL && nnow < 16) {
				if (e->d_name[0] == '.') continue;
				char vol[600], fuji[700];
				snprintf(vol, sizeof(vol), "/Volumes/%s", e->d_name);
				snprintf(fuji, sizeof(fuji), "%s/DCIM/100_FUJI", vol);
				struct stat vs, fs;
				if (stat(fuji, &fs) != 0 || !S_ISDIR(fs.st_mode) || stat(vol, &vs) != 0) continue;
				snprintf(now[nnow].key, sizeof(now[0].key), "%s\t%lld", vol, (long long)vs.st_dev);
				int k = -1;
				for (int i = 0; i < nseen; i++) if (!strcmp(seen[i].key, now[nnow].key)) k = i;
				now[nnow].away = k >= 0 ? seen[k].away : 0;
				if (k < 0 || (now[nnow].away && back)) { // fix 7: an `away` card is checked again when a place mounts
					printf("mount    card %s\n", vol);
					now[nnow].away = card_check_now(vol) == 4;
				}
				nnow++;
			}
			closedir(d);
		}
		memcpy(seen, now, sizeof(now[0]) * (size_t)nnow);
		nseen = nnow;
		for (int i = 0; i < WATCH_SECS && !cancelled && !send_wanted; i++) sleep(1);
	}
	return NULL;
}

// ---------- seed ----------

static struct Ledger *seed_ledger;
static int seed_seen, seed_added;

static int seed_one(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	(void)ftw;
	if (type != FTW_F || !S_ISREG(st->st_mode)) return 0;
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	if (!ledger_safe_name(name) || !ledger_is_wanted(name)) return 0;
	seed_seen++;
	char date[LEDGER_DATE_LEN];
	ledger_fmt_date((long long)st->st_mtime, date); // the tool sets the capture date as the file date
	if (ledger_find(seed_ledger, name, (unsigned long long)st->st_size, date) >= 0) return 0;
	if (ledger_append(seed_ledger, name, (unsigned long long)st->st_size, date, "seeded") != 0) return -1;
	seed_added++;
	return 0;
}

// ---------- access check (risk 1, test T6) ----------

// Works only inside DIR: makes its own uniquely named sub-folder and file,
// removes only those two. Never creates, empties or removes DIR itself.
static int check_access(const char *dir, const char *sort_script) {
	int bad = 0;
	if (!sort_script[0]) printf("check    sort script · none\n");
	else {
		FILE *f = fopen(sort_script, "r");
		if (!f) { printf("check    read %s · %s\n", sort_script, strerror(errno)); bad = 1; }
		else {
			char b[64]; size_t got = fread(b, 1, sizeof(b), f); fclose(f);
			printf("check    read %s · ok · %zu bytes\n", sort_script, got);
		}
		char *argv[] = { PYTHON, "-I", (char *)sort_script, "--sort", "/nonexistent-x-t4-wifi", NULL };
		int prc = run_child(argv);
		printf("check    python runs sort script · exit %d (1 = script ran, folder missing)\n", prc);
	}

	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) { printf("check    %s · not a folder\n", dir); return 1; }
	char sub[1024], p[1100];
	snprintf(sub, sizeof(sub), "%s/.x-t4-wifi-check-%d-%08x", dir, (int)getpid(), arc4random());
	if (mkdir(sub, 0755) != 0) { printf("check    mkdir %s · %s\n", sub, strerror(errno)); return 1; }
	snprintf(p, sizeof(p), "%s/check.txt", sub);
	int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd < 0) { printf("check    write %s · %s\n", p, strerror(errno)); rmdir(sub); return 1; }
	if (write(fd, "x\n", 2) != 2) bad = 1;
	close(fd);
	printf("check    write %s · %s\n", p, bad ? "fail" : "ok");
	if (unlink(p) != 0) { printf("check    remove %s · %s\n", p, strerror(errno)); bad = 1; }
	else printf("check    remove %s · ok\n", p);
	if (rmdir(sub) != 0) { printf("check    remove %s · %s\n", sub, strerror(errno)); bad = 1; }
	else printf("check    remove %s · ok\n", sub);
	return bad;
}

// ---------- main ----------

static int usage(void) {
	printf("x-t4-wifi                      receive photos into ~/Pictures/x-t4-inbox/, exit when the camera is done\n");
	printf("x-t4-wifi --daemon             receive, then listen again (for the launch agent)\n");
	printf("x-t4-wifi --list               only list what the camera offers, write nothing\n");
	printf("x-t4-wifi --since YYYY-MM-DD   hand run: raise the cut to that day (never below the ledger floor).\n");
	printf("                               new ledger: its floor (default today)\n");
	printf("x-t4-wifi --seed DIR           add every JPEG and MOV under DIR to the ledger as seeded, download nothing\n");
	printf("x-t4-wifi --out DIR            save into DIR instead\n");
	printf("x-t4-wifi --ledger FILE        ledger file (default ~/.local/x-t4-wifi/ledger.tsv)\n");
	printf("x-t4-wifi --sort-script FILE   run python3 FILE --sort INBOX after a session (default: none)\n");
	printf("x-t4-wifi --no-sort            no sort after a session\n");
	printf("x-t4-wifi --check-access DIR   read the sort script if set, write and remove a file in a new sub-folder of DIR, exit\n");
	printf("x-t4-wifi --send-on            send every saved file not yet sent to the places in send-on.conf, exit\n");
	printf("x-t4-wifi --card-check VOLUME  read a card, show card · safe or card · N not safe, exit. never writes on it\n");
	printf("          [--full]             also hash every place file fresh, not from the cache\n");
	printf("x-t4-wifi --state DIR          state folder: lock, ledger, sent.tsv, hash-cache.tsv, send-on.conf\n");
	printf("                               (default ~/.local/x-t4-wifi)\n");
	printf("x-t4-wifi --cloud-state FILE   read only: what macOS says about a File Provider file (uploaded or not), exit\n");
	printf("x-t4-wifi --no-notify          print the mark, post no notification (tests)\n");
	printf("x-t4-wifi --send-on-conf FILE · --sent FILE · --hash-cache FILE   override one state file\n");
	printf("x-t4-wifi --net                read only: interface, broadcast, gateway mac, home yes/no, exit\n");
	printf("x-t4-wifi --no-announce        send no PCSS announce (the camera then makes no tether call)\n");
	printf("x-t4-wifi --home FILE · --tether-offset FILE · --tether-log FILE   override one tether file\n");
	printf("tether (P1): a WIRELESS TETHER call opens a long session. copies are saved under the card name,\n");
	printf("             then cleared from camera memory. the card is never touched.\n");
	printf("x-t4-wifi -v                   show protocol log\n");
	printf("%s\n", X_T4_WIFI_VERSION);
	return 0;
}

static int parse_day(const char *s, char out[LEDGER_DATE_LEN]) {
	int y, m, d;
	if (sscanf(s, "%4d-%2d-%2d", &y, &m, &d) != 3 || y < 2000 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
	snprintf(out, LEDGER_DATE_LEN, "%04d%02d%02dT000000", y, m, d);
	return 0;
}

static void notify_mark(const char *body) { notify_body(body); }

static void nap(int secs) { for (int i = 0; i < secs && !cancelled; i++) sleep(1); }

// Open the ledger for writing. Daemon: never exits on a refused ledger; logs one
// line, posts one `ledger · refused` mark, retries every 60 s. Others: 0 or -1.
static int open_ledger(struct Ledger *l, const char *path, const char *floor_if_new, int daemon_mode) {
	int told = 0;
	while (!cancelled) {
		if (ledger_open(l, path, floor_if_new) == 0) {
			if (l->cut_lines) printf("ledger   %d cut or bad lines ignored\n", l->cut_lines);
			return 0;
		}
		int e = errno;
		if (!daemon_mode) { fprintf(stderr, "ledger %s · %s\n", path, strerror(e)); return -1; }
		if (!told) {
			printf("refused  ledger %s · %s · retry every 60 s\n", path, strerror(e));
			notify_mark("ledger · refused");
			told = 1;
		}
		nap(60);
	}
	return -1;
}

// Daemon start, under the lock: remove the tool's own stale temp files in the inbox top level.
static void clear_stale_parts(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		if (n > 16 && strncmp(e->d_name, ".x-t4-wifi-", 11) == 0 && strcmp(e->d_name + n - 5, ".part") == 0) {
			char p[1200];
			snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
			struct stat st;
			if (lstat(p, &st) == 0 && S_ISREG(st.st_mode) && unlink(p) == 0)
				printf("stale    removed %s (%lld bytes)\n", e->d_name, (long long)st.st_size);
		}
	}
	closedir(d);
}

// Close and load the ledger again (list: read-only or not at all), then set the walk's cut:
// the floor; a hand run's --since can only raise it. 0, or -1 (hand run: refused).
static int load_ledger(struct Ledger *l, const char *path, const char *since, int since_given,
		int list_only, int daemon_mode, char cut[LEDGER_DATE_LEN]) {
	ledger_close(l);
	if (list_only) {
		if (ledger_open_ro(l, path) != 0) {
			memset(l, 0, sizeof(*l));
			l->fd = -1;
			strlcpy(l->floor, since, sizeof(l->floor));
		}
	} else if (open_ledger(l, path, since, daemon_mode) != 0) {
		return -1;
	}
	strlcpy(cut, l->floor, LEDGER_DATE_LEN);
	if (!daemon_mode && since_given && strcmp(since, cut) > 0) strlcpy(cut, since, LEDGER_DATE_LEN);
	return 0;
}

int main(int argc, char **argv) {
	int list_only = 0, daemon_mode = 0, no_sort = 0, send_only = 0, no_announce = 0, net_only = 0;
	const char *since_arg = NULL, *seed_dir = NULL, *check_dir = NULL, *card_dir = NULL;
	char dir[900] = {0}, ledger_path[1024] = {0}, sort_script[1024] = {0}, state_arg[1024] = {0};
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--list")) list_only = 1;
		else if (!strcmp(argv[i], "--daemon")) daemon_mode = 1;
		else if (!strcmp(argv[i], "--no-sort")) no_sort = 1;
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "--out") && i + 1 < argc) strlcpy(dir, argv[++i], sizeof(dir));
		else if (!strcmp(argv[i], "--ledger") && i + 1 < argc) strlcpy(ledger_path, argv[++i], sizeof(ledger_path));
		else if (!strcmp(argv[i], "--sort-script") && i + 1 < argc) strlcpy(sort_script, argv[++i], sizeof(sort_script));
		else if (!strcmp(argv[i], "--since") && i + 1 < argc) since_arg = argv[++i];
		else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed_dir = argv[++i];
		else if (!strcmp(argv[i], "--check-access") && i + 1 < argc) check_dir = argv[++i];
		else if (!strcmp(argv[i], "--send-on")) send_only = 1;
		else if (!strcmp(argv[i], "--no-notify")) no_notify = 1;
		else if (!strcmp(argv[i], "--no-announce")) no_announce = 1;
		else if (!strcmp(argv[i], "--net")) net_only = 1;
		else if (!strcmp(argv[i], "--home") && i + 1 < argc) strlcpy(tpaths.home, argv[++i], sizeof(tpaths.home));
		else if (!strcmp(argv[i], "--tether-offset") && i + 1 < argc) strlcpy(tpaths.offset, argv[++i], sizeof(tpaths.offset));
		else if (!strcmp(argv[i], "--tether-log") && i + 1 < argc) strlcpy(tpaths.tsv, argv[++i], sizeof(tpaths.tsv));
		else if (!strcmp(argv[i], "--full")) card_full = 1;
		else if (!strcmp(argv[i], "--cloud-state") && i + 1 < argc) return cloud_state(argv[++i], NULL) < 0 ? 2 : 0;
		else if (!strcmp(argv[i], "--card-check") && i + 1 < argc) card_dir = argv[++i];
		else if (!strcmp(argv[i], "--state") && i + 1 < argc) strlcpy(state_arg, argv[++i], sizeof(state_arg));
		else if (!strcmp(argv[i], "--send-on-conf") && i + 1 < argc) strlcpy(onward.conf, argv[++i], sizeof(onward.conf));
		else if (!strcmp(argv[i], "--sent") && i + 1 < argc) strlcpy(onward.sent, argv[++i], sizeof(onward.sent));
		else if (!strcmp(argv[i], "--hash-cache") && i + 1 < argc) strlcpy(onward.cache, argv[++i], sizeof(onward.cache));
		else if (!strcmp(argv[i], "--probe") && i + 1 < argc) { probe_step = atoi(argv[++i]); list_only = 1; }
		else if (!strcmp(argv[i], "--probe-range") && i + 2 < argc) { probe_from = atoi(argv[++i]); probe_to = atoi(argv[++i]); list_only = 1; }
		else { usage(); return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 2 : 0; }
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (daemon_mode && list_only) { fprintf(stderr, "--daemon and --list do not mix\n"); return 2; }

	const char *home = getenv("HOME");
	if (!home) { fprintf(stderr, "no HOME\n"); return 2; }
	char state_dir[1024];
	if (state_arg[0]) strlcpy(state_dir, state_arg, sizeof(state_dir));
	else snprintf(state_dir, sizeof(state_dir), "%s/.local/x-t4-wifi", home);
	if (dir[0] == '\0') snprintf(dir, sizeof(dir), "%s/Pictures/x-t4-inbox", home);
	if (ledger_path[0] == '\0') snprintf(ledger_path, sizeof(ledger_path), "%s/ledger.tsv", state_dir);
	if (!onward.conf[0]) snprintf(onward.conf, sizeof(onward.conf), "%s/send-on.conf", state_dir);
	if (!onward.sent[0]) snprintf(onward.sent, sizeof(onward.sent), "%s/sent.tsv", state_dir);
	if (!onward.cache[0]) snprintf(onward.cache, sizeof(onward.cache), "%s/hash-cache.tsv", state_dir);
	if (!tpaths.home[0]) snprintf(tpaths.home, sizeof(tpaths.home), "%s/home", state_dir);
	if (!tpaths.offset[0]) snprintf(tpaths.offset, sizeof(tpaths.offset), "%s/tether-offset", state_dir);
	if (!tpaths.tsv[0]) snprintf(tpaths.tsv, sizeof(tpaths.tsv), "%s/tether.tsv", state_dir);
	if (net_only) return print_net(); // read only, sends nothing
	strlcpy(onward.ledger, ledger_path, sizeof(onward.ledger));
	strlcpy(onward.inbox, dir, sizeof(onward.inbox));
	if (card_dir) return card_check_now(card_dir); // read-only on the card; no lock needed
	// no sort script by default; only --sort-script sets one
	if (no_sort) sort_script[0] = '\0';

	if (check_dir) return check_access(check_dir, sort_script);

	// --since: a day. it sets the floor of a new ledger, and on a hand run it can only raise the cut.
	char since[LEDGER_DATE_LEN];
	if (since_arg) {
		if (parse_day(since_arg, since) != 0) { fprintf(stderr, "--since wants YYYY-MM-DD\n"); return 2; }
	} else {
		char today[LEDGER_DATE_LEN];
		ledger_fmt_date((long long)time(NULL), today);
		snprintf(since, sizeof(since), "%.8sT000000", today);
	}

	struct stat lst;
	if (!seed_dir && !list_only && (stat(dir, &lst) != 0 || !S_ISDIR(lst.st_mode))) {
		fprintf(stderr, "inbox missing: %s\n", dir);
		return 2;
	}

	{
		char parent[1024];
		snprintf(parent, sizeof(parent), "%s/.local", home);
		mkdir(parent, 0755);
		if (!state_arg[0]) mkdir(state_dir, 0755);
	}

	// one process at a time (risk 5, gate fix 5): the lock comes first, before the
	// ledger is opened, in every mode that listens or writes. held for the life of the process.
	char lock_path[1100];
	snprintf(lock_path, sizeof(lock_path), "%s/lock", state_dir);
	int lock_fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (lock_fd < 0 || flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
		char pidtxt[32] = "?";
		if (lock_fd >= 0) { ssize_t g = pread(lock_fd, pidtxt, sizeof(pidtxt) - 1, 0); pidtxt[g > 0 ? g : 0] = '\0'; pidtxt[strcspn(pidtxt, "\n")] = '\0'; }
		printf("busy     pid %s · %s\n", pidtxt, lock_path);
		return 3;
	}
	{
		char pidtxt[32];
		int len = snprintf(pidtxt, sizeof(pidtxt), "%d\n", (int)getpid());
		if (ftruncate(lock_fd, 0) == 0) (void)!pwrite(lock_fd, pidtxt, (size_t)len, 0);
	}

	struct sigaction sa = {0};
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (send_only) {
		struct Places ps;
		struct SendTotals s;
		int tell = send_now(&ps, &s, 0, 0);
		if (ps.n == 0 && !s.failed) printf("send-on  off · no places in %s\n", onward.conf);
		if (tell) {
			char body[240] = "send-on";
			send_marks(&ps, &s, body, sizeof(body));
			notify_body(body);
		}
		return s.failed ? 1 : 0;
	}

	struct Ledger ledger;
	if (seed_dir) {
		if (open_ledger(&ledger, ledger_path, since, 0) != 0) return 2;
		seed_ledger = &ledger;
		if (nftw(seed_dir, seed_one, 16, FTW_PHYS) != 0) { fprintf(stderr, "seed %s · %s\n", seed_dir, strerror(errno)); return 1; }
		printf("seed     %s\n", seed_dir);
		printf("files    %d\n", seed_seen);
		printf("added    %d\n", seed_added);
		printf("ledger   %s · floor %s · %zu lines\n", ledger_path, ledger.floor, ledger.n);
		ledger_close(&ledger);
		return 0;
	}

	char ts[24];
	stamp(ts);
	printf("start    %s  pid %d%s\n", ts, (int)getpid(), daemon_mode ? "  daemon" : "");
	printf("inbox    %s%s\n", dir, list_only ? "  (list only)" : "");

	if (daemon_mode) {
		watchdog_on = 1;
		struct sigaction al = {0};
		al.sa_handler = on_alarm;
		sigaction(SIGALRM, &al, NULL);
		clear_stale_parts(dir);
		// the watcher sends the backlog, then watches for ssd and cards.
		// the session thread goes on to listen at once (fix 8).
		pthread_t wt;
		if (pthread_create(&wt, NULL, watcher, NULL) == 0) pthread_detach(wt);
	}

	if (!list_only && !no_announce) {
		pthread_t at;
		if (pthread_create(&at, NULL, announcer, NULL) == 0) pthread_detach(at);
	}

	struct PtpRuntime *r = ptp_new(PTP_USB);
	int rc = 0, any_fail = 0;
	int backoff = 1;
	memset(&ledger, 0, sizeof(ledger));
	ledger.fd = -1;

	while (!cancelled) {
		// (re)load the ledger before each listen, and again when the camera calls (below)
		char cut[LEDGER_DATE_LEN];
		if (load_ledger(&ledger, ledger_path, since, since_arg != NULL, list_only, daemon_mode, cut) != 0) {
			if (cancelled) break;
			return 2;
		}
		printf("ledger   %s · floor %s · %zu lines · cut %s\n", ledger_path, ledger.floor, ledger.n, cut);
		if (!daemon_mode) printf("waiting  pick PC AUTO SAVE on the camera · ctrl-c to stop\n");

		struct DiscoverInfo info = {0};
		int d = fuji_discover_thread(r, &info, CLIENT_NAME);
		if (d == FUJI_D_REGISTERED) {
			printf("register %s %s\n", info.camera_name, info.camera_model);
			continue;
		}
		if (d == FUJI_D_GO_PTP && info.transport == FUJI_FEATURE_WIRELESS_TETHER && !list_only) {
			// P1: a tether call. a failed init is normal; the camera calls again in about 8 s.
			if (load_ledger(&ledger, ledger_path, since, since_arg != NULL, list_only, daemon_mode, cut) != 0) {
				if (cancelled) break;
				return 2;
			}
			stamp(ts);
			printf("session  %s  tether\n", ts);
			in_session = 1;
			rc = connect_camera(r, &info);
			if (rc) { in_session = 0; alarm(0); printf("retry    tether setup · the camera calls again\n"); continue; }
			backoff = 1;
			struct Job j = { .dir = dir, .ledger = &ledger, .tether = 1 };
			rc = run_tether(r, &j, sort_script);
			if (rc != PTP_IO_ERR) ptp_close_session(r);
			ptpip_device_close(r);
			alarm(0);
			in_session = 0;
			if (j.t.failed) any_fail = 1;
			stamp(ts);
			printf("end      %s  tether\n", ts);
			if (!daemon_mode) break;
			nap(2);
			continue;
		}
		if (d == FUJI_D_GO_PTP) {
			if (info.transport != FUJI_FEATURE_AUTOSAVE) {
				printf("ignore   mode %d\n", info.transport);
				continue;
			}
			backoff = 1;
			// reload: the file may have been replaced or seeded while we listened (gate fix 4)
			if (load_ledger(&ledger, ledger_path, since, since_arg != NULL, list_only, daemon_mode, cut) != 0) {
				if (cancelled) break;
				return 2;
			}
			struct TetherCal cal;
			int cal_ok = !list_only && tether_cal_load(&cal, tpaths.tsv) == 0;
			struct Job j = { .dir = dir, .list_only = list_only, .ledger = &ledger, .cal = cal_ok && cal.n ? &cal : NULL };
			size_t ledger_before = ledger.n;
			in_session = 1;
			strlcpy(j.cut, cut, sizeof(j.cut));
			stamp(ts);
			printf("session  %s\n", ts);
			double t0 = now_s();
			int connected = 0;
			rc = run_session(r, &info, &j, &connected);
			alarm(0);
			in_session = 0;
			if (j.cal) cal_report(j.cal);
			if (cal_ok) tether_cal_free(&cal);
			double secs = now_s() - t0;
			printf("\n");
			print_totals(&j, secs);
			if (cancelled) printf("stopped  signal\n");
			if (connected && !list_only && !(probe_from > 0 || probe_step > 0)) after_session(&j, sort_script, ledger_before);
			if (rc || j.t.failed) any_fail = 1;
			stamp(ts);
			printf("end      %s\n", ts);
			if (!daemon_mode) break;
			nap(30); // let the camera finish and go quiet before listening again
			continue;
		}
		if (d == FUJI_D_CANCELED || cancelled) break;
		// the camera did not call back, or the sockets could not open.
		// a new build needs Allow in the firewall prompt; the camera retries.
		// wait before listening again so a lasting fault never spins.
		printf("retry    discover %d · wait %d s\n", d, backoff);
		nap(backoff);
		if (backoff < 10) backoff *= 2;
		if (backoff > 10) backoff = 10;
	}

	ledger_close(&ledger);
	flock(lock_fd, LOCK_UN);
	close(lock_fd);
	return (rc == 0 && !any_fail && !cancelled) ? 0 : 1;
}
