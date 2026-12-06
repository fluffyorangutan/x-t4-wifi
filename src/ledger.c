// ledger · see ledger.h. Written by Claude (Anthropic), 19 nov 2026.
#include "ledger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int ext_is(const char *n, const char *ext) {
	size_t a = strlen(n), b = strlen(ext);
	return a > b && strcasecmp(n + a - b, ext) == 0;
}

int ledger_is_raf(const char *n) { return ext_is(n, ".RAF"); }
int ledger_is_wanted(const char *n) { return ext_is(n, ".JPG") || ext_is(n, ".JPEG") || ext_is(n, ".MOV"); }

int ledger_safe_name(const char *n) {
	if (n[0] == '\0' || n[0] == '.') return 0;
	if (strchr(n, '/') != NULL || strchr(n, '\t') != NULL || strchr(n, '\n') != NULL) return 0;
	if (strlen(n) >= sizeof(((struct LedgerEntry *)0)->name)) return 0;
	return 1;
}

void ledger_fmt_date(long long t, char out[LEDGER_DATE_LEN]) {
	time_t tt = (time_t)t;
	struct tm tm;
	localtime_r(&tt, &tm);
	strftime(out, LEDGER_DATE_LEN, "%Y%m%dT%H%M%S", &tm);
}

static int valid_date(const char *d) {
	if (strlen(d) != 15 || d[8] != 'T') return 0;
	for (int i = 0; i < 15; i++) if (i != 8 && (d[i] < '0' || d[i] > '9')) return 0;
	return 1;
}

static int push(struct Ledger *l, const char *name, unsigned long long size, const char *date, const char *status) {
	if (l->n == l->cap) {
		size_t nc = l->cap ? l->cap * 2 : 256;
		struct LedgerEntry *p = realloc(l->items, nc * sizeof(*p));
		if (!p) return -1;
		l->items = p; l->cap = nc;
	}
	struct LedgerEntry *e = &l->items[l->n++];
	memset(e, 0, sizeof(*e));
	strlcpy(e->name, name, sizeof(e->name));
	e->size = size;
	strlcpy(e->date, date, sizeof(e->date));
	strlcpy(e->status, status, sizeof(e->status));
	return 0;
}

// Parse one complete line (no newline, no CR). `header` is 1 for the first
// non-blank line, which must be the floor. A later #floor line moves the
// floor (the last one wins). Returns 0 for a good line.
static int parse_line(struct Ledger *l, char *line, int header) {
	if (strncmp(line, "#floor\t", 7) == 0) {
		if (!valid_date(line + 7)) return -1;
		strlcpy(l->floor, line + 7, sizeof(l->floor));
		return 0;
	}
	if (header) return -1; // the first line must be the floor
	char *f[5];
	int k = 0;
	char *save = NULL;
	for (char *t = strtok_r(line, "\t", &save); t && k < 5; t = strtok_r(NULL, "\t", &save)) f[k++] = t;
	if (k != 5 || strtok_r(NULL, "\t", &save) != NULL) return -1;
	char *end;
	errno = 0;
	unsigned long long size = strtoull(f[1], &end, 10);
	if (errno || *end != '\0' || f[1][0] == '\0') return -1;
	if (!ledger_safe_name(f[0])) return -1;
	if (f[2][0] != '-' && !valid_date(f[2])) return -1;
	// guess · unnamed: tether lines (P1, D-020)
	if (strcmp(f[3], "saved") && strcmp(f[3], "seeded") && strcmp(f[3], "left")
		&& strcmp(f[3], "guess") && strcmp(f[3], "unnamed")) return -1;
	return push(l, f[0], size, f[2][0] == '-' ? "" : f[2], f[3]);
}

// Read the whole file into memory. 0, or -1 with errno.
static int load(struct Ledger *l, int fd, int *ends_clean, off_t *size_out) {
	struct stat st;
	if (fstat(fd, &st) != 0) return -1;
	*size_out = st.st_size;
	*ends_clean = 1;
	if (st.st_size == 0) return 0;
	char *buf = malloc((size_t)st.st_size + 1);
	if (!buf) return -1;
	ssize_t got = pread(fd, buf, (size_t)st.st_size, 0);
	if (got != st.st_size) { free(buf); errno = EIO; return -1; }
	buf[got] = '\0';
	*ends_clean = (buf[got - 1] == '\n'); // before parsing cuts the buffer

	int header = 1;
	char *p = buf;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (!nl) {
			// cut last line: ignored. a cut header leaves no floor, so the open is refused.
			l->cut_lines++;
			break;
		}
		*nl = '\0';
		size_t len = (size_t)(nl - p);
		if (len && p[len - 1] == '\r') p[len - 1] = '\0'; // CRLF
		if (*p != '\0') {
			if (parse_line(l, p, header) != 0) {
				if (header) { free(buf); errno = EINVAL; return -1; } // bad header: refuse
				l->cut_lines++;
			}
			header = 0;
		}
		p = nl + 1;
	}
	free(buf);
	return 0;
}

static int open_common(struct Ledger *l, const char *path, const char *floor_if_new, int read_only) {
	memset(l, 0, sizeof(*l));
	l->fd = -1;
	strlcpy(l->path, path, sizeof(l->path));

	int fd = read_only ? open(path, O_RDONLY | O_CLOEXEC)
	                   : open(path, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) return -1;

	int ends_clean;
	off_t size;
	if (load(l, fd, &ends_clean, &size) != 0) { int e = errno; close(fd); errno = e; return -1; }

	if (size == 0) {
		if (read_only || !floor_if_new || !valid_date(floor_if_new)) { close(fd); errno = EINVAL; return -1; }
		char head[64];
		int len = snprintf(head, sizeof(head), "#floor\t%s\n", floor_if_new);
		if (write(fd, head, (size_t)len) != len || fsync(fd) != 0) { int e = errno; close(fd); errno = e; return -1; }
		strlcpy(l->floor, floor_if_new, sizeof(l->floor));
	}

	if (l->floor[0] == '\0') { close(fd); errno = EINVAL; return -1; } // no floor: refuse, never pull the whole card

	if (!ends_clean && !read_only) {
		// start the next line on its own; the cut text stays, ignored
		if (write(fd, "\n", 1) != 1 || fsync(fd) != 0) { int e = errno; close(fd); errno = e; return -1; }
	}
	l->fd = read_only ? -1 : fd;
	if (read_only) close(fd);
	return 0;
}

int ledger_open(struct Ledger *l, const char *path, const char *floor_if_new) {
	return open_common(l, path, floor_if_new, 0);
}

int ledger_open_ro(struct Ledger *l, const char *path) {
	return open_common(l, path, NULL, 1);
}

void ledger_close(struct Ledger *l) {
	if (l->fd >= 0) close(l->fd);
	free(l->items);
	memset(l, 0, sizeof(*l));
	l->fd = -1;
}

long ledger_find(const struct Ledger *l, const char *name, unsigned long long size, const char *date) {
	for (size_t i = l->n; i-- > 0; ) {
		const struct LedgerEntry *e = &l->items[i];
		if (e->size == size && strcmp(e->name, name) == 0 && strcmp(e->date, date) == 0) return (long)i;
	}
	return -1;
}

// Tether (P1): a memory copy has no card name, so it is known by size + capture date.
// The newest line with this size and date, or -1.
long ledger_find_sd(const struct Ledger *l, unsigned long long size, const char *date) {
	for (size_t i = l->n; i-- > 0; ) {
		const struct LedgerEntry *e = &l->items[i];
		if (e->size == size && strcmp(e->date, date) == 0) return (long)i;
	}
	return -1;
}

// One write() on an O_APPEND fd. A short or failed write is cut back to the
// offset before it, so the next line can never be glued to a half line.
static int append_raw(struct Ledger *l, const char *line, size_t len) {
	if (l->fd < 0) { errno = EBADF; return -1; }
	struct stat st;
	if (fstat(l->fd, &st) != 0) return -1;
	off_t before = st.st_size;
	ssize_t w = write(l->fd, line, len);
	if (w != (ssize_t)len) {
		int e = (w < 0) ? errno : EIO;
		if (ftruncate(l->fd, before) != 0) { /* keep the first error */ }
		errno = e;
		return -1;
	}
	if (fsync(l->fd) != 0) return -1;
	return 0;
}

int ledger_append(struct Ledger *l, const char *name, unsigned long long size, const char *date, const char *status) {
	if (!ledger_safe_name(name)) { errno = EINVAL; return -1; }
	char now[LEDGER_DATE_LEN];
	ledger_fmt_date((long long)time(NULL), now);
	char line[256];
	int len = snprintf(line, sizeof(line), "%s\t%llu\t%s\t%s\t%s\n", name, size, date[0] ? date : "-", status, now);
	if (len <= 0 || len >= (int)sizeof(line)) { errno = EINVAL; return -1; }
	if (append_raw(l, line, (size_t)len) != 0) return -1;
	return push(l, name, size, date, status);
}

int ledger_raise_floor(struct Ledger *l, const char *date) {
	if (!valid_date(date)) { errno = EINVAL; return -1; }
	if (strcmp(date, l->floor) <= 0) return 0; // the floor never moves back
	char line[64];
	int len = snprintf(line, sizeof(line), "#floor\t%s\n", date);
	if (append_raw(l, line, (size_t)len) != 0) return -1;
	strlcpy(l->floor, date, sizeof(l->floor));
	return 1;
}

enum Pick ledger_pick(const struct Ledger *l, const char *name, unsigned long long size, const char *date, const char *cut) {
	if (!ledger_safe_name(name)) return PICK_NOT_PHOTO;
	const char *dot = strrchr(name, '.');
	if (dot == name) return PICK_NOT_PHOTO;
	if (valid_date(date) && valid_date(cut) && strcmp(date, cut) < 0) return PICK_OLDER;
	if (ledger_find(l, name, size, date) >= 0) return PICK_HIT;
	if (!ledger_is_wanted(name)) return PICK_LEFT; // only JPG, JPEG, MOV come over wifi (D-009)
	return PICK_SAVE;
}
