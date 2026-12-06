// test-tether · P1 tests without a camera: H2 (delete rule), naming (D-020 ask 4),
// the offset file, calibration, H3 (announce). usage: test-tether SCRATCH_DIR
// Written by Claude (Anthropic), 20 nov 2026.
#include "tether.h"
#include "ledger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int fails = 0;
#define CHECK(cond, label) do { int _ok = (cond); printf("%s  %s\n", _ok ? "pass" : "FAIL", label); if (!_ok) fails++; } while (0)

static struct MemObj mo(uint32_t h, const char *name, unsigned long long size, const char *date) {
	struct MemObj m = { .handle = h, .size = size };
	strlcpy(m.name, name, sizeof(m.name));
	strlcpy(m.date, date, sizeof(m.date));
	return m;
}

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

static int count_lines(const char *path, const char *word) {
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	char line[600];
	int n = 0;
	while (fgets(line, sizeof(line), f)) if (strstr(line, word)) n++;
	fclose(f);
	return n;
}

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: test-tether SCRATCH_DIR\n"); return 2; }
	const char *S = argv[1];
	char p[1024];

	printf("H2 · delete rule\n");
	CHECK(tether_may_delete(1, 0x10000001, "guess") == 1, "tether · store 10000001 · guess: allowed");
	CHECK(tether_may_delete(1, 0x10000002, "saved") == 1, "tether · store 10000002 · saved: allowed");
	CHECK(tether_may_delete(1, 0x10000001, "left") == 1, "tether · RAF left line: allowed");
	CHECK(tether_may_delete(1, 0x10000001, "seeded") == 1, "tether · same file already in inbox: allowed");
	CHECK(tether_may_delete(1, 0x00010001, "guess") == 0, "store 00010001 (a card): refused");
	CHECK(tether_may_delete(1, 0x10000003, "guess") == 0, "store 10000003: refused");
	CHECK(tether_may_delete(1, 0, "guess") == 0, "store 0: refused");
	CHECK(tether_may_delete(0, 0x10000001, "saved") == 0, "PC AUTO SAVE session: refused");
	CHECK(tether_may_delete(1, 0x10000001, NULL) == 0, "no ledger line: refused");
	CHECK(tether_may_delete(1, 0x10000001, "unnamed") == 0, "unnamed: refused, the copy stays");

	printf("naming · D-020\n");
	struct TName tn[8];
	struct MemObj a1[] = { mo(1, "DSCF0001.jpg", 3764108, "20261120T001358") };
	const char *why = tether_name_batch(a1, 1, 3444, 533, -1, tn);
	CHECK(why == NULL && !strcmp(tn[0].name, "DSCF2911.JPG") && tn[0].count == 3444, "count 1 · P0 frame 1: counter 3444 - 533 = DSCF2911.JPG");
	struct MemObj a2[] = { mo(2, "DSCF0002.jpg", 3961296, "20261120T001715") };
	why = tether_name_batch(a2, 1, 3445, 533, 3444, tn);
	CHECK(why == NULL && !strcmp(tn[0].name, "DSCF2912.JPG"), "count 1 · P0 frame 2 in the same session: DSCF2912.JPG");

	struct MemObj a3[] = { mo(3, "DSCF0003.jpg", 100, "20261120T100000"), mo(4, "DSCF0004.jpg", 101, "20261120T100005"), mo(5, "DSCF0005.mov", 102, "20261120T100010") };
	why = tether_name_batch(a3, 3, 3447, 533, -1, tn);
	CHECK(why == NULL && !strcmp(tn[0].name, "DSCF2912.JPG") && !strcmp(tn[1].name, "DSCF2913.JPG") && !strcmp(tn[2].name, "DSCF2914.MOV"),
		"count 3 · latest - (N - i): 2912 2913 2914, MOV keeps its type");

	struct MemObj a4[] = { mo(6, "DSCF0006.raf", 50000000, "20261120T110000"), mo(7, "DSCF0007.jpg", 9000000, "20261120T110000"), mo(8, "DSCF0008.jpg", 9100000, "20261120T110004") };
	why = tether_name_batch(a4, 3, 3446, 533, -1, tn);
	CHECK(why == NULL && !strcmp(tn[0].name, "DSCF2912.RAF") && !strcmp(tn[1].name, "DSCF2912.JPG") && !strcmp(tn[2].name, "DSCF2913.JPG"),
		"RAF pair: .raf + .jpg at one capture time is one number (2912), next shot 2913");
	struct MemObj a5[] = { mo(1, "DSCF0001.raf", 1, "20261120T120000"), mo(2, "DSCF0002.jpg", 2, "20261120T120000"), mo(3, "DSCF0003.raf", 3, "20261120T120000"), mo(4, "DSCF0004.jpg", 4, "20261120T120000") };
	why = tether_name_batch(a5, 4, 3001, 1000, -1, tn);
	CHECK(why == NULL && !strcmp(tn[1].name, "DSCF2000.JPG") && !strcmp(tn[3].name, "DSCF2001.JPG") && tn[2].shot == 1,
		"RAF+JPEG burst in one second: two pairs, two numbers");
	struct MemObj a6[] = { mo(1, "DSCF0001.jpg", 1, "20261120T120000"), mo(2, "DSCF0002.jpg", 2, "20261120T120000") };
	why = tether_name_batch(a6, 2, 3001, 1000, -1, tn);
	CHECK(why == NULL && !strcmp(tn[0].name, "DSCF2000.JPG") && !strcmp(tn[1].name, "DSCF2001.JPG"), "two JPEGs in one second: two shots, not a pair");

	why = tether_name_batch(a1, 1, 3444, -1, -1, tn);
	CHECK(why && !strcmp(why, "offset") && !strcmp(tn[0].name, "TETHER-20261120T001358-1.JPG") && tn[0].unnamed && tn[0].count == 3444,
		"offset missing: unnamed TETHER-<date>-<handle>.JPG, counter still kept");
	why = tether_name_batch(a2, 1, 3447, 533, 3444, tn);
	CHECK(why && !strcmp(why, "jump") && tn[0].unnamed && tn[0].count == -1, "0xD154 jump (3444 to 3447 for 1 copy): unnamed, counter not trusted");
	why = tether_name_batch(a1, 1, -1, 533, -1, tn);
	CHECK(why && !strcmp(why, "counter") && tn[0].unnamed, "counter not readable: unnamed");
	why = tether_name_batch(a1, 1, 12000, 533, -1, tn);
	CHECK(why && !strcmp(why, "folder") && tn[0].unnamed, "number above 9999 (a new folder): unnamed");
	why = tether_name_batch(a1, 1, 533, 533, -1, tn);
	CHECK(why && !strcmp(why, "folder"), "number 0: unnamed");
	struct MemObj a7[] = { mo(1, "DSCF0001.jpg", 1, "20261120T120005"), mo(2, "DSCF0002.jpg", 2, "20261120T120000") };
	why = tether_name_batch(a7, 2, 3001, 1000, -1, tn);
	CHECK(why && !strcmp(why, "order"), "capture dates out of order: unnamed");
	CHECK(tether_card_number("DSCF2911.JPG") == 2911 && tether_card_number("DSCF0001.RAF") == 1 && tether_card_number("TETHER-x.JPG") == -1
		&& tether_card_number("DSCF29.JPG") == -1, "card number from a name");

	printf("offset file\n");
	snprintf(p, sizeof(p), "%s/tether-offset", S);
	unlink(p);
	CHECK(tether_offset_read(p) == -1, "missing: -1 (unnamed)");
	CHECK(tether_offset_write(p, 533) == 0 && tether_offset_read(p) == 533, "write 533, read 533");
	write_file(p, "533 cats\n");
	CHECK(tether_offset_read(p) == -1, "not one number: -1");
	write_file(p, "533\n");

	printf("calibration\n");
	char tsv[1024];
	snprintf(tsv, sizeof(tsv), "%s/tether.tsv", S);
	unlink(tsv);
	CHECK(tether_log_append(tsv, "DSCF2911.JPG", 3764108, "20261120T001358", 3444, 533, 1, "guess") == 0
		&& tether_log_append(tsv, "DSCF2912.JPG", 3961296, "20261120T001715", 3445, 533, 2, "guess") == 0, "two guess lines written");
	struct TetherCal c;
	CHECK(tether_cal_load(&c, tsv) == 0 && c.n == 2, "tether.tsv loads 2 lines");
	CHECK(tether_cal_see(&c, tsv, "DSCF2911.JPG", 3764108, "20261120T001358") == 1, "card DSCF2911 same size and date: match");
	CHECK(tether_cal_see(&c, tsv, "DSCF2912.JPG", 3961296, "20261120T001716") == 1, "card DSCF2912 at 00:17:16, copy at 00:17:15 (FAT 2 s step): match");
	CHECK(tether_cal_see(&c, tsv, "DSCF2913.JPG", 3961296, "20261120T001730") == 0, "same size, 15 s apart: no match");
	CHECK(c.confirmed == 2, "both confirmed");
	long o, nw;
	CHECK(tether_cal_finish(&c, tsv, p, &o, &nw) == 0 && tether_offset_read(p) == 533, "offset 533 holds, file unchanged");
	tether_cal_free(&c);
	tether_cal_load(&c, tsv);
	tether_cal_see(&c, tsv, "DSCF2911.JPG", 3764108, "20261120T001358");
	tether_cal_free(&c);
	CHECK(count_lines(tsv, "\tconfirmed\t") == 2, "a second card read adds no confirmed line");

	tether_cal_load(&c, tsv);
	CHECK(tether_cal_see(&c, tsv, "DSCF2900.JPG", 3961296, "20261120T001715") == 1, "card says DSCF2900 for counter 3445");
	CHECK(tether_cal_finish(&c, tsv, p, &o, &nw) == 1 && o == 533 && nw == 545 && tether_offset_read(p) == 545, "offset 533 -> 545 written");
	CHECK(count_lines(tsv, "\trecalibrated\t") == 1, "one recalibrated line");
	tether_cal_free(&c);

	unlink(tsv);
	unlink(p);
	tether_log_append(tsv, "TETHER-20261120T001358-1.JPG", 3764108, "20261120T001358", 3444, -1, 1, "unnamed");
	tether_cal_load(&c, tsv);
	tether_cal_see(&c, tsv, "DSCF2911.JPG", 3764108, "20261120T001358");
	CHECK(tether_cal_finish(&c, tsv, p, &o, &nw) == 1 && tether_offset_read(p) == 533, "no offset yet + unnamed copy + card: first offset 533 from facts");
	tether_cal_free(&c);

	// a scratch card: stat only, nothing changes
	char card[1024], dir[1100], f1[1200];
	snprintf(card, sizeof(card), "%s/card", S);
	snprintf(dir, sizeof(dir), "%s/DCIM", card);
	mkdir(card, 0755); mkdir(dir, 0755);
	snprintf(dir, sizeof(dir), "%s/DCIM/100_FUJI", card);
	mkdir(dir, 0755);
	snprintf(f1, sizeof(f1), "%s/DSCF2911.JPG", dir);
	int fd = open(f1, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	ftruncate(fd, 3764108);
	close(fd);
	long long when = tether_date("20261120T001358");
	struct timeval tv[2] = { { (time_t)when, 0 }, { (time_t)when, 0 } };
	utimes(f1, tv);
	snprintf(f1, sizeof(f1), "%s/._DSCF2911.JPG", dir);
	write_file(f1, "x");
	snprintf(f1, sizeof(f1), "%s/DSCF2911.JPG", dir);
	struct stat b1, a1s;
	stat(f1, &b1);
	tether_offset_write(p, 500);
	tether_cal_load(&c, tsv);
	tether_cal_card(&c, tsv, card);
	CHECK(c.matched == 1, "card walk: DSCF2911 found, ._ file skipped");
	CHECK(tether_cal_finish(&c, tsv, p, &o, &nw) == 1 && tether_offset_read(p) == 533, "card walk: wrong offset 500 -> 533");
	tether_cal_free(&c);
	stat(f1, &a1s);
	CHECK(b1.st_size == a1s.st_size && b1.st_mtime == a1s.st_mtime && b1.st_atime == a1s.st_atime, "card file size, mtime, atime unchanged (stat only)");

	printf("ledger · size + date\n");
	snprintf(p, sizeof(p), "%s/ledger-sd.tsv", S);
	unlink(p);
	struct Ledger l;
	ledger_open(&l, p, "20261101T000000");
	ledger_append(&l, "DSCF2911.JPG", 3764108, "20261120T001358", "guess");
	ledger_append(&l, "TETHER-20261120T001715-2.JPG", 3961296, "20261120T001715", "unnamed");
	CHECK(ledger_find_sd(&l, 3764108, "20261120T001358") == 0, "a copy is known by size + date (any name)");
	CHECK(ledger_find_sd(&l, 3961296, "20261120T001715") == 1 && !strcmp(l.items[1].status, "unnamed"), "an unnamed line is found too");
	CHECK(ledger_find_sd(&l, 3764108, "20261120T001359") == -1, "other date: not found");
	ledger_close(&l);
	CHECK(ledger_open(&l, p, "20261101T000000") == 0 && l.n == 2 && l.cut_lines == 0, "guess and unnamed lines read back (5 fields, format unchanged)");
	ledger_close(&l);

	printf("H3 · announce\n");
	char msg[256];
	pcss_message(msg, sizeof(msg), "192.0.2.69");
	CHECK(!strcmp(msg, "DISCOVERY * HTTP/1.1\r\nHOST: 192.0.2.69\r\nMX: 5\r\nSERVICE: PCSS/1.0\r\n"), "PCSS message is the probe's, byte for byte");
	CHECK(PCSS_PORT == 51562, "port 51562");
	int rs = socket(AF_INET, SOCK_DGRAM, 0), ss = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in me = { .sin_family = AF_INET };
	inet_pton(AF_INET, "127.0.0.1", &me.sin_addr);
	bind(rs, (struct sockaddr *)&me, sizeof(me));
	socklen_t ml = sizeof(me);
	getsockname(rs, (struct sockaddr *)&me, &ml);
	struct timeval to = { 2, 0 };
	setsockopt(rs, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));
	CHECK(pcss_send(ss, "127.0.0.1", ntohs(me.sin_port), msg) == 0, "sent on loopback");
	char got[512] = {0};
	ssize_t gn = recv(rs, got, sizeof(got) - 1, 0);
	CHECK(gn == (ssize_t)strlen(msg) && !strcmp(got, msg), "the listener got the same datagram");
	close(rs); close(ss);

	snprintf(p, sizeof(p), "%s/home", S);
	unlink(p);
	CHECK(home_matches(p, "aa:bb:cc:dd:ee:ff") == 0, "no home file: silent");
	write_file(p, "aa:bb:cc:dd:ee:ff\n");
	CHECK(home_matches(p, "aa:bb:cc:dd:ee:ff") == 1, "home mac: announce");
	CHECK(home_matches(p, "AA:BB:CC:DD:EE:FF") == 1, "home mac, other case: announce");
	CHECK(home_matches(p, "aa:bb:cc:dd:ee:00") == 0, "wrong gateway mac: silent");
	CHECK(home_matches(p, "") == 0, "no gateway mac: silent");
	write_file(p, "0:1a:2:3:4:5\n");
	CHECK(home_matches(p, "00:1a:02:03:04:05") == 1, "arp short form 0:1a:2:.. equals 00:1a:02:..: announce");
	write_file(p, "aa:bb\n");
	CHECK(home_matches(p, "aa:bb") == 0, "a short mac in home: silent");

	struct NetInfo ni;
	if (net_info(&ni) == 0)
		printf("info  this mac now: %s %s · broadcast %s · gateway %s · mac %s\n", ni.ifname, ni.local, ni.bcast, ni.gw, ni.gw_mac[0] ? ni.gw_mac : "-");
	else printf("info  this mac now: no network\n");

	printf(fails ? "FAIL · %d failed\n" : "pass · 0 failed\n", fails);
	return fails ? 1 : 0;
}
