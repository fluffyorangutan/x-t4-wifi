// places · send-on (P2) and the card check (P3). See places.h for the laws.
// Written by Claude (Anthropic), 19 nov 2026.
//
// Locks (fix 8): `tab` guards only the hash cache table and its file appends, for
// a few lines at a time. `send_mx` lets one send-on run at a time. `card_mx` lets one
// card check run at a time. No lock is held while a file is hashed or copied,
// except send_mx for the send-on that copies.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <ftw.h>
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <CommonCrypto/CommonDigest.h>
#include "ledger.h"
#include "places.h"

static pthread_mutex_t tab = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t send_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t card_mx = PTHREAD_MUTEX_INITIALIZER;

#define BUF_SIZE (1 << 20)

// ---------- small helpers ----------

static void now_txt(char out[LEDGER_DATE_LEN]) { ledger_fmt_date((long long)time(NULL), out); }

static int is_card_kind(const char *n) {
	const char *dot = strrchr(n, '.');
	if (!dot) return 0;
	return !strcasecmp(dot, ".JPG") || !strcasecmp(dot, ".RAF") || !strcasecmp(dot, ".MOV");
}

// One write of a whole line, then fsync. A short or failed write is cut back.
static int append_line(const char *path, const char *line) {
	int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) != 0) { close(fd); return -1; }
	size_t n = strlen(line);
	ssize_t w = write(fd, line, n);
	if (w != (ssize_t)n) {
		int e = w < 0 ? errno : EIO;
		if (ftruncate(fd, st.st_size) != 0) {}
		close(fd);
		errno = e;
		return -1;
	}
	if (fsync(fd) != 0) { int e = errno; close(fd); errno = e; return -1; }
	return close(fd);
}

// Split a tab line into at most `max` fields (in place). Strips CR/LF. Returns the count.
static int split_tabs(char *s, char **f, int max) {
	s[strcspn(s, "\r\n")] = '\0';
	int n = 0;
	while (n < max) {
		f[n++] = s;
		char *t = strchr(s, '\t');
		if (!t) break;
		*t = '\0';
		s = t + 1;
	}
	return n;
}

static void hexout(const unsigned char *d, char out[65]) {
	for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

// sha256 of an open fd from offset 0. 0 or -1. Its own buffer: safe in any thread.
static int sha_fd(int fd, char out[65]) {
	unsigned char *buf = malloc(BUF_SIZE);
	if (!buf) return -1;
	CC_SHA256_CTX c;
	CC_SHA256_Init(&c);
	int rc = 0;
	if (lseek(fd, 0, SEEK_SET) < 0) rc = -1;
	while (rc == 0) {
		ssize_t g = read(fd, buf, BUF_SIZE);
		if (g < 0) { if (errno == EINTR) continue; rc = -1; break; }
		if (g == 0) break;
		CC_SHA256_Update(&c, buf, (CC_LONG)g);
	}
	free(buf);
	if (rc) return -1;
	unsigned char d[32];
	CC_SHA256_Final(d, &c);
	hexout(d, out);
	return 0;
}

static int sha_path(const char *path, char out[65]) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int rc = sha_fd(fd, out);
	int e = errno;
	close(fd);
	errno = e;
	return rc;
}

// ---------- the hash cache (place files only) ----------

struct CacheItem { char *path; long long size, mtime; char sha[65]; };
static struct CacheItem *cache;
static size_t cache_n, cache_cap;
static char cache_loaded_from[1024];

static void cache_put_mem(const char *path, long long size, long long mtime, const char *sha) {
	if (cache_n == cache_cap) {
		cache_cap = cache_cap ? cache_cap * 2 : 1024;
		cache = realloc(cache, cache_cap * sizeof(*cache));
	}
	cache[cache_n].path = strdup(path);
	cache[cache_n].size = size;
	cache[cache_n].mtime = mtime;
	strlcpy(cache[cache_n].sha, sha, 65);
	cache_n++;
}

// caller holds tab
static void cache_load(const char *cache_path) {
	if (!strcmp(cache_loaded_from, cache_path)) return;
	for (size_t i = 0; i < cache_n; i++) free(cache[i].path);
	cache_n = 0;
	strlcpy(cache_loaded_from, cache_path, sizeof(cache_loaded_from));
	FILE *f = fopen(cache_path, "r");
	if (!f) return;
	char line[1400];
	while (fgets(line, sizeof(line), f)) {
		if (!strchr(line, '\n')) continue; // a cut last line
		char *fl[4];
		if (split_tabs(line, fl, 4) != 4 || strlen(fl[3]) != 64) continue;
		cache_put_mem(fl[0], atoll(fl[1]), atoll(fl[2]), fl[3]);
	}
	fclose(f);
}

// caller holds tab
static int cache_get(const char *path, long long size, long long mtime, char out[65]) {
	for (size_t i = cache_n; i-- > 0; ) // the last line wins
		if (cache[i].size == size && cache[i].mtime == mtime && !strcmp(cache[i].path, path)) { strlcpy(out, cache[i].sha, 65); return 1; }
	return 0;
}

// sha256 of a place file. cache_path NULL: no cache (fresh). The lock is held only
// for the table lookup and the append, never while the file is read.
static int hash_place_file(const char *path, const char *cache_path, char out[65]) {
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
	if (cache_path) {
		pthread_mutex_lock(&tab);
		cache_load(cache_path);
		int hit = cache_get(path, st.st_size, st.st_mtime, out);
		pthread_mutex_unlock(&tab);
		if (hit) return 0;
	}
	if (sha_path(path, out) != 0) return -1;
	if (cache_path && !strchr(path, '\t') && !strchr(path, '\n')) {
		char line[1400];
		snprintf(line, sizeof(line), "%s\t%lld\t%lld\t%s\n", path, (long long)st.st_size, (long long)st.st_mtime, out);
		pthread_mutex_lock(&tab);
		if (append_line(cache_path, line) == 0) cache_put_mem(path, st.st_size, st.st_mtime, out);
		pthread_mutex_unlock(&tab);
	}
	return 0;
}

// ---------- places ----------

// [a-z0-9-]{1,16}: the name reaches a notification, so nothing else is let in (fix 9)
static int good_name(const char *s) {
	size_t n = strlen(s);
	if (n < 1 || n > 16) return 0;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return 0;
	return 1;
}

int places_load(struct Places *ps, const char *conf_path, int *bad_line) {
	memset(ps, 0, sizeof(*ps));
	if (bad_line) *bad_line = 0;
	FILE *f = fopen(conf_path, "r");
	if (!f) return 1;
	char line[1200];
	int bad = 0, no = 0;
	while (fgets(line, sizeof(line), f)) {
		no++;
		line[strcspn(line, "\r\n")] = '\0';
		char *s = line;
		while (*s == ' ' || *s == '\t') s++;
		if (*s == '\0' || *s == '#') continue;
		char *sep = s + strcspn(s, " \t");
		if (*sep == '\0') { bad = no; break; }
		*sep++ = '\0';
		while (*sep == ' ' || *sep == '\t') sep++;
		size_t L = strlen(sep);
		while (L > 1 && (sep[L - 1] == ' ' || sep[L - 1] == '/')) sep[--L] = '\0';
		if (ps->n == MAX_PLACES || !good_name(s) || sep[0] != '/' || strlen(sep) >= sizeof(ps->p[0].root)) { bad = no; break; }
		for (int i = 0; i < ps->n; i++) if (!strcmp(ps->p[i].name, s)) bad = no;
		if (bad) break;
		strlcpy(ps->p[ps->n].name, s, sizeof(ps->p[0].name));
		strlcpy(ps->p[ps->n].root, sep, sizeof(ps->p[0].root));
		ps->n++;
	}
	fclose(f);
	if (bad) { ps->n = 0; if (bad_line) *bad_line = bad; errno = EINVAL; return -1; }
	return 0;
}

int place_present(const struct Place *p) {
	struct stat st;
	if (stat(p->root, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
	if (!strncmp(p->root, "/Volumes/", 9)) {
		// /Volumes/NAME must be its own volume, else it is a stray folder on the boot disk
		char vol[1024];
		const char *slash = strchr(p->root + 9, '/');
		size_t len = slash ? (size_t)(slash - p->root) : strlen(p->root);
		snprintf(vol, sizeof(vol), "%.*s", (int)len, p->root);
		struct stat vs, ms;
		if (stat(vol, &vs) != 0 || stat("/Volumes", &ms) != 0) return 0;
		if (vs.st_dev == ms.st_dev) return 0;
	}
	return 1;
}

// ---------- send-on ----------
// sent.tsv is read and written only under send_mx.

struct SentItem { char name[64]; unsigned long long size; char date[LEDGER_DATE_LEN]; char place[32]; };
static struct SentItem *sent;
static size_t sent_n, sent_cap;

static void sent_mem(const char *name, unsigned long long size, const char *date, const char *place) {
	if (sent_n == sent_cap) { sent_cap = sent_cap ? sent_cap * 2 : 256; sent = realloc(sent, sent_cap * sizeof(*sent)); }
	struct SentItem *s = &sent[sent_n++];
	strlcpy(s->name, name, sizeof(s->name)); s->size = size;
	strlcpy(s->date, date, sizeof(s->date)); strlcpy(s->place, place, sizeof(s->place));
}

static int sent_load(const char *path) {
	sent_n = 0;
	FILE *f = fopen(path, "r");
	if (!f) return errno == ENOENT ? 0 : -1;
	char line[512];
	while (fgets(line, sizeof(line), f)) {
		if (!strchr(line, '\n')) continue; // a cut last line
		char *fl[7];
		if (line[0] == '#') continue;
		int n = split_tabs(line, fl, 7);
		if (n != 6 && n != 7) continue;
		sent_mem(fl[0], strtoull(fl[1], NULL, 10), fl[2], fl[4]); // a clash line also closes the key
	}
	fclose(f);
	return 0;
}

static int sent_has(const char *name, unsigned long long size, const char *date, const char *place) {
	for (size_t i = 0; i < sent_n; i++)
		if (sent[i].size == size && !strcmp(sent[i].name, name) && !strcmp(sent[i].date, date) && !strcmp(sent[i].place, place)) return 1;
	return 0;
}

static int sent_add(const char *path, const char *name, unsigned long long size, const char *date, const char *sha, const char *place, int clash) {
	char t[LEDGER_DATE_LEN], line[512];
	now_txt(t);
	snprintf(line, sizeof(line), "%s\t%llu\t%s\t%s\t%s\t%s%s\n", name, size, date, sha, place, t, clash ? "\tclash" : "");
	if (append_line(path, line) != 0) return -1;
	sent_mem(name, size, date, place);
	return 0;
}

// The inbox file of a ledger entry: NAME or NAME-k.EXT, at the top level or one
// sub-folder down (the sort moves files into preset folders), same size (fix 4).
// A file whose date also matches wins. A size match with another date is used too,
// and *date_off is set so the caller logs it.
static int find_in_inbox(const char *inbox, const char *name, unsigned long long size, const char *date,
		char *out, size_t outlen, int *date_off) {
	*date_off = 0;
	const char *dot = strrchr(name, '.');
	size_t stem = dot ? (size_t)(dot - name) : strlen(name);
	const char *ext = dot ? dot : "";
	char (*dirs)[1024] = malloc(64 * sizeof(*dirs));
	if (!dirs) return -1;
	int nd = 0;
	strlcpy(dirs[nd++], inbox, sizeof(dirs[0]));
	DIR *d = opendir(inbox);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) != NULL && nd < 64) {
			if (e->d_name[0] == '.') continue;
			char p[1024];
			snprintf(p, sizeof(p), "%s/%s", inbox, e->d_name);
			struct stat st;
			if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) strlcpy(dirs[nd++], p, sizeof(dirs[0]));
		}
		closedir(d);
	}
	char other[1400] = "";
	int found = -1;
	for (int k = 0; k <= 20 && found < 0; k++) {
		char cand[128];
		if (k == 0) strlcpy(cand, name, sizeof(cand));
		else snprintf(cand, sizeof(cand), "%.*s-%d%s", (int)stem, name, k, ext);
		for (int i = 0; i < nd; i++) {
			char p[1400];
			snprintf(p, sizeof(p), "%s/%s", dirs[i], cand);
			struct stat st;
			if (lstat(p, &st) != 0 || !S_ISREG(st.st_mode) || (unsigned long long)st.st_size != size) continue;
			char md[LEDGER_DATE_LEN];
			ledger_fmt_date((long long)st.st_mtime, md);
			if (!date[0] || !strcmp(md, date)) { strlcpy(out, p, outlen); found = 0; break; }
			if (!other[0]) strlcpy(other, p, sizeof(other));
		}
	}
	free(dirs);
	if (found == 0) return 0;
	if (other[0]) { strlcpy(out, other, outlen); *date_off = 1; return 0; }
	return -1;
}

static int mkdir_one(const char *p) {
	if (mkdir(p, 0755) == 0 || errno == EEXIST) {
		struct stat st;
		return (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
	}
	return -1;
}

// Remove only the tool's own stale temp files in one folder (called under send_mx).
static void clear_parts(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		if (n > 16 && !strncmp(e->d_name, ".x-t4-wifi-", 11) && !strcmp(e->d_name + n - 5, ".part")) {
			char p[1400];
			snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
			struct stat st;
			if (lstat(p, &st) == 0 && S_ISREG(st.st_mode) && unlink(p) == 0)
				printf("stale    removed %s (%lld bytes)\n", p, (long long)st.st_size);
		}
	}
	closedir(d);
}

// Put tmp at final, never replacing a file. APFS: renamex_np(RENAME_EXCL).
// Volumes without it (exFAT): link + unlink, else check then rename (we hold the lock).
static int place_excl(const char *tmp, const char *final, const char **how) {
	if (renamex_np(tmp, final, RENAME_EXCL) == 0) { *how = "rename-excl"; return 0; }
	if (errno == EEXIST) return -1;
	if (link(tmp, final) == 0) { unlink(tmp); *how = "link"; return 0; }
	if (errno == EEXIST) return -1;
	struct stat st;
	if (lstat(final, &st) == 0) { errno = EEXIST; return -1; }
	if (rename(tmp, final) == 0) { *how = "check-rename"; return 0; }
	return -1;
}

// Copy src to a temp in dir, fsync, hash the copy, compare. 0 = in place, 1 = hash differs,
// 2 = the name appeared meanwhile, -1 = io.
static int copy_verified(const char *src, const char *dir, const char *final, const char *want_sha, const char **how) {
	char tmp[1400];
	snprintf(tmp, sizeof(tmp), "%s/.x-t4-wifi-%d-%08x.part", dir, (int)getpid(), arc4random());
	char *buf = malloc(BUF_SIZE);
	if (!buf) return -1;
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) { free(buf); return -1; }
	int out = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (out < 0) { close(in); free(buf); return -1; }
	int rc = 0;
	for (;;) {
		ssize_t g = read(in, buf, BUF_SIZE);
		if (g < 0) { if (errno == EINTR) continue; rc = -1; break; }
		if (g == 0) break;
		char *p = buf;
		while (g > 0) {
			ssize_t w = write(out, p, (size_t)g);
			if (w < 0) { if (errno == EINTR) continue; rc = -1; break; }
			p += w; g -= w;
		}
		if (rc) break;
	}
	free(buf);
	struct stat sst;
	if (rc == 0 && fstat(in, &sst) == 0) {
		struct timeval tv[2] = { { sst.st_atime, 0 }, { sst.st_mtime, 0 } };
		futimes(out, tv); // the camera date stays the file date
	}
	close(in);
	if (rc == 0 && fsync(out) != 0) rc = -1;
	if (close(out) != 0) rc = -1;
	if (rc == 0) {
		char got[65];
		if (sha_path(tmp, got) != 0) rc = -1;
		else if (strcmp(got, want_sha)) rc = 1;
	}
	if (rc == 0 && place_excl(tmp, final, how) != 0) rc = errno == EEXIST ? 2 : -1;
	if (rc != 0) { int e = errno; unlink(tmp); errno = e; }
	if (rc == 0) { int dfd = open(dir, O_RDONLY | O_CLOEXEC); if (dfd >= 0) { fsync(dfd); close(dfd); } }
	return rc;
}

int sendon_run(const struct Places *ps, const char *ledger_path, const char *inbox,
		const char *sent_path, const char *cache_path, size_t from, int try_only, struct SendTotals *t) {
	memset(t, 0, sizeof(*t));
	if (ps->n == 0) return 0;
	if (try_only) {
		if (pthread_mutex_trylock(&send_mx) != 0) { t->busy = 1; return 0; }
	} else pthread_mutex_lock(&send_mx);
	int ret = 0;
	struct Ledger l;
	if (ledger_open_ro(&l, ledger_path) != 0) { printf("fail     send-on ledger %s · %s\n", ledger_path, strerror(errno)); pthread_mutex_unlock(&send_mx); return -1; }
	if (sent_load(sent_path) != 0) { printf("fail     send-on %s · %s\n", sent_path, strerror(errno)); ledger_close(&l); pthread_mutex_unlock(&send_mx); return -1; }
	int present[MAX_PLACES];
	for (int i = 0; i < ps->n; i++) present[i] = place_present(&ps->p[i]);

	for (size_t k = from; k < l.n; k++) {
		const struct LedgerEntry *e = &l.items[k];
		if (strcmp(e->status, "saved") && strcmp(e->status, "guess")) continue; // guess: a tether name (P1)
		int need = 0;
		for (int i = 0; i < ps->n; i++) if (!sent_has(e->name, e->size, e->date, ps->p[i].name)) need = 1;
		if (!need) { t->already++; continue; }

		char src[1400], sha[65];
		int off = 0;
		if (find_in_inbox(inbox, e->name, e->size, e->date, src, sizeof(src), &off) != 0) {
			printf("missing  %s %llu · not in the inbox\n", e->name, e->size);
			t->missing++;
			continue;
		}
		if (off) {
			struct stat st; stat(src, &st);
			char md[LEDGER_DATE_LEN]; ledger_fmt_date((long long)st.st_mtime, md);
			printf("date     %s · inbox %s · ledger %s · matched by name and size\n", src, md, e->date);
			t->date_off++;
		}
		if (sha_path(src, sha) != 0) { printf("fail     hash %s · %s\n", src, strerror(errno)); t->failed++; continue; }
		const char *base = strrchr(src, '/');
		base = base ? base + 1 : src; // the inbox name: NAME-1.EXT stays NAME-1.EXT (fix 6)

		char y[5] = "", day[11] = "";
		if (strlen(e->date) >= 8) {
			snprintf(y, sizeof(y), "%.4s", e->date);
			snprintf(day, sizeof(day), "%.4s-%.2s-%.2s", e->date, e->date + 4, e->date + 6);
		} else {
			struct stat st; stat(src, &st);
			char md[LEDGER_DATE_LEN]; ledger_fmt_date((long long)st.st_mtime, md);
			snprintf(y, sizeof(y), "%.4s", md);
			snprintf(day, sizeof(day), "%.4s-%.2s-%.2s", md, md + 4, md + 6);
		}

		for (int i = 0; i < ps->n; i++) {
			const struct Place *p = &ps->p[i];
			if (sent_has(e->name, e->size, e->date, p->name)) continue;
			if (!present[i]) { t->waiting[i]++; continue; }
			char d1[1100], d2[1200], final[1300];
			snprintf(d1, sizeof(d1), "%s/%s", p->root, y);
			snprintf(d2, sizeof(d2), "%s/%s", d1, day);
			snprintf(final, sizeof(final), "%s/%s", d2, base);
			if (mkdir_one(d1) || mkdir_one(d2)) { printf("fail     %s mkdir %s · %s\n", p->name, d2, strerror(errno)); t->failed++; continue; }

			int clash = 0;
			struct stat fst;
			if (lstat(final, &fst) == 0) {
				char have[65];
				if (S_ISREG(fst.st_mode) && sha_path(final, have) == 0 && !strcmp(have, sha)) {
					if (sent_add(sent_path, e->name, e->size, e->date, sha, p->name, 0) != 0) { printf("fail     sent.tsv · %s\n", strerror(errno)); t->failed++; ret = -1; goto done; }
					printf("hit      %s · %s · already there\n", p->name, final);
					t->hits++;
					continue;
				}
				clash = 1;
			} else {
				clear_parts(d2);
				const char *how = "";
				int c = copy_verified(src, d2, final, sha, &how);
				if (c == 1) { printf("fail     %s · %s · copy hash differs, removed\n", p->name, base); t->failed++; continue; }
				if (c == 2) clash = 1;
				else if (c != 0) { printf("fail     %s · %s · %s\n", p->name, base, strerror(errno)); t->failed++; continue; }
				else {
					if (sent_add(sent_path, e->name, e->size, e->date, sha, p->name, 0) != 0) { printf("fail     sent.tsv · %s\n", strerror(errno)); t->failed++; ret = -1; goto done; }
					printf("sent     %s · %s · %s\n", p->name, final, how);
					t->sent++;
				}
			}
			if (clash) { // noted once in sent.tsv, so it is told once (fix 6)
				if (sent_add(sent_path, e->name, e->size, e->date, sha, p->name, 1) != 0) { printf("fail     sent.tsv · %s\n", strerror(errno)); t->failed++; ret = -1; goto done; }
				printf("clash    %s · %s · other file, not written\n", p->name, final);
				t->clash++;
			}
		}
	}
done:
	ledger_close(&l);
	pthread_mutex_unlock(&send_mx);
	return ret;
}

// ---------- card check ----------
// Runs under card_mx only (one check at a time); the walk state below is its own.

struct Snap { char **lines; size_t n, cap; int err; };
static struct Snap *snap_cur;
static int snap_one(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	(void)ftw;
	struct Snap *s = snap_cur;
	if (type == FTW_DNR || type == FTW_NS) { // unreadable folder, or stat failed (fix 1)
		printf("unread   %s\n", path);
		s->err = 1;
		return 0;
	}
	if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 1024; s->lines = realloc(s->lines, s->cap * sizeof(char *)); }
	char line[1400];
	snprintf(line, sizeof(line), "%s\t%o\t%lld\t%lld", path, st->st_mode, (long long)st->st_size, (long long)st->st_mtime);
	s->lines[s->n++] = strdup(line);
	return 0;
}
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void snap_take(const char *root, struct Snap *s) {
	memset(s, 0, sizeof(*s));
	snap_cur = s;
	if (nftw(root, snap_one, 16, FTW_PHYS) != 0) { printf("unread   %s · %s\n", root, strerror(errno)); s->err = 1; }
	qsort(s->lines, s->n, sizeof(char *), cmp_str);
}
static int snap_same(const struct Snap *a, const struct Snap *b) {
	if (a->n != b->n) return 0;
	for (size_t i = 0; i < a->n; i++) if (strcmp(a->lines[i], b->lines[i])) return 0;
	return 1;
}
static void snap_free(struct Snap *s) { for (size_t i = 0; i < s->n; i++) free(s->lines[i]); free(s->lines); }

struct IdxItem { long long size; char *path; };
struct Idx { struct IdxItem *it; size_t n, cap; int err; };
static struct Idx *idx_cur;
static int idx_one(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	if (type == FTW_DNR || type == FTW_NS) { printf("unread   %s (a place: may give a false not safe, never a false safe)\n", path); idx_cur->err = 1; return 0; }
	if (type != FTW_F || !S_ISREG(st->st_mode)) return 0;
	if (path[ftw->base] == '.') return 0;
	struct Idx *x = idx_cur;
	if (x->n == x->cap) { x->cap = x->cap ? x->cap * 2 : 4096; x->it = realloc(x->it, x->cap * sizeof(*x->it)); }
	x->it[x->n].size = st->st_size;
	x->it[x->n].path = strdup(path);
	x->n++;
	return 0;
}
static int cmp_idx(const void *a, const void *b) {
	long long x = ((const struct IdxItem *)a)->size, y = ((const struct IdxItem *)b)->size;
	return x < y ? -1 : x > y;
}
static void idx_free(struct Idx *x) { for (size_t i = 0; i < x->n; i++) free(x->it[i].path); free(x->it); }

// 1 if a file in the index has this size and hash.
static int idx_has(const struct Idx *x, long long size, const char *sha, const char *cache_path) {
	size_t lo = 0, hi = x->n;
	while (lo < hi) { size_t m = (lo + hi) / 2; if (x->it[m].size < size) lo = m + 1; else hi = m; }
	for (size_t i = lo; i < x->n && x->it[i].size == size; i++) {
		char h[65];
		if (hash_place_file(x->it[i].path, cache_path, h) == 0 && !strcmp(h, sha)) return 1;
	}
	return 0;
}

// 1 if a is b or inside b (both real paths)
static int inside(const char *a, const char *b) {
	size_t n = strlen(b);
	return !strncmp(a, b, n) && (a[n] == '\0' || a[n] == '/' || (n == 1 && b[0] == '/'));
}

static int no_verdict(struct CardTotals *t, const char *why, int code) {
	strlcpy(t->why, why, sizeof(t->why));
	printf("card     no verdict · %s\n", why);
	return code;
}

static int card_check_locked(const struct Places *ps, const char *card, const char *cache_path, int full, struct CardTotals *t) {
	char dcim[1100];
	snprintf(dcim, sizeof(dcim), "%s/DCIM", card);
	struct stat st;
	if (stat(dcim, &st) != 0 || !S_ISDIR(st.st_mode)) { printf("card     %s · no DCIM\n", card); return no_verdict(t, "read failed", 2); }

	// fix 2: both proton and ssd, nothing else counts
	const struct Place *need[2] = { NULL, NULL };
	const char *want[2] = { "proton", "ssd" };
	for (int i = 0; i < ps->n; i++)
		for (int w = 0; w < 2; w++) if (!strcmp(ps->p[i].name, want[w])) need[w] = &ps->p[i];
	if (!need[0] || !need[1]) { printf("card     send-on.conf must name both proton and ssd\n"); return no_verdict(t, "config", 2); }
	for (int w = 0; w < 2; w++)
		if (!place_present(need[w])) {
			strlcpy(t->away_name, need[w]->name, sizeof(t->away_name));
			char why[24]; snprintf(why, sizeof(why), "%s away", need[w]->name);
			return no_verdict(t, why, 4);
		}
	char real[2][PATH_MAX];
	struct stat rs[2];
	for (int w = 0; w < 2; w++)
		if (!realpath(need[w]->root, real[w]) || stat(real[w], &rs[w]) != 0) return no_verdict(t, "config", 2);
	if (rs[0].st_dev == rs[1].st_dev) { printf("card     proton and ssd are on one device\n"); return no_verdict(t, "config", 2); }
	if (inside(real[0], real[1]) || inside(real[1], real[0])) { printf("card     one root is inside the other\n"); return no_verdict(t, "config", 2); }

	struct Snap before, after;
	snap_take(card, &before);
	printf("card     %s · %zu entries before\n", card, before.n);
	if (before.err) { snap_free(&before); return no_verdict(t, "read failed", 2); }

	struct Idx idx[2];
	for (int w = 0; w < 2; w++) {
		memset(&idx[w], 0, sizeof(idx[w]));
		idx_cur = &idx[w];
		if (nftw(real[w], idx_one, 16, FTW_PHYS) != 0) { printf("unread   %s · %s\n", real[w], strerror(errno)); idx[w].err = 1; }
		qsort(idx[w].it, idx[w].n, sizeof(idx[w].it[0]), cmp_idx);
		printf("index    %s · %zu files under %s%s\n", need[w]->name, idx[w].n, real[w], idx[w].err ? " · some unread" : "");
	}

	int read_fail = 0;
	size_t dl = strlen(dcim);
	for (size_t k = 0; k < before.n; k++) {
		char line[1400];
		strlcpy(line, before.lines[k], sizeof(line));
		char *f[4];
		if (split_tabs(line, f, 4) != 4) continue;
		mode_t mode = (mode_t)strtol(f[1], NULL, 8);
		if (!S_ISREG(mode)) continue;
		if (strncmp(f[0], dcim, dl) || f[0][dl] != '/') continue;
		const char *base = strrchr(f[0], '/');
		base = base ? base + 1 : f[0];
		if (!ledger_safe_name(base) || !is_card_kind(base)) continue;
		t->files++;
		char sha[65];
		if (sha_path(f[0], sha) != 0) { // fresh, never the cache (fix 3)
			printf("unread   %s · %s\n", f[0] + strlen(card) + 1, strerror(errno));
			read_fail = 1;
			continue;
		}
		int ok = 1;
		char miss[160] = "";
		for (int w = 0; w < 2; w++) {
			if (!idx_has(&idx[w], atoll(f[2]), sha, full ? NULL : cache_path)) {
				ok = 0;
				size_t ml = strlen(miss);
				snprintf(miss + ml, sizeof(miss) - ml, "%s%s no", ml ? " · " : "", need[w]->name);
			}
		}
		if (ok) t->safe++;
		else { t->not_safe++; printf("notsafe  %s · %s\n", f[0] + strlen(card) + 1, miss); }
	}

	snap_take(card, &after);
	int changed = after.err || !snap_same(&before, &after);
	printf("card     %zu entries after · %s\n", after.n, changed ? "CHANGED" : "unchanged");
	snap_free(&before); snap_free(&after);
	for (int w = 0; w < 2; w++) idx_free(&idx[w]);

	if (read_fail) return no_verdict(t, "read failed", 2);
	if (changed) return no_verdict(t, "changed", 2);   // fix 5
	if (t->files == 0) return no_verdict(t, "empty", 2); // fix 1
	return t->not_safe ? 1 : 0;
}

int card_check(const struct Places *ps, const char *card, const char *cache_path, int full, struct CardTotals *t) {
	memset(t, 0, sizeof(*t));
	pthread_mutex_lock(&card_mx);
	int rc = card_check_locked(ps, card, cache_path, full, t);
	pthread_mutex_unlock(&card_mx);
	return rc;
}
