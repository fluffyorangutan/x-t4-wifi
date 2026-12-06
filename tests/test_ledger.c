// test-ledger · gate tests T3 and T4, no camera.
// usage: test-ledger SCRATCH_DIR
#include "ledger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>

static int fails = 0;
#define CHECK(cond, label) do { int _ok = (cond); printf("%s  %s\n", _ok ? "pass" : "FAIL", label); if (!_ok) fails++; } while (0)

static const char *pick_name(enum Pick p) {
	switch (p) {
	case PICK_NOT_PHOTO: return "notphoto";
	case PICK_OLDER: return "never (older than floor)";
	case PICK_LEFT: return "left";
	case PICK_HIT: return "skip";
	case PICK_SAVE: return "save";
	}
	return "?";
}

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: test-ledger SCRATCH_DIR\n"); return 2; }
	char path[1024];
	snprintf(path, sizeof(path), "%s/t3-ledger.tsv", argv[1]);
	unlink(path);

	// ---------- T3 · pick logic ----------
	printf("T3 · ledger logic\n");
	struct Ledger l;
	CHECK(ledger_open(&l, path, "20261119T000000") == 0, "new ledger opens with floor 20261119T000000");
	CHECK(ledger_append(&l, "DSCF2883.JPG", 4157595, "20261119T132638", "saved") == 0, "append DSCF2883.JPG saved");
	const char *cut = l.floor;

	struct { const char *label, *name; unsigned long long size; const char *date; enum Pick want; } cases[] = {
		{ "key in ledger",               "DSCF2883.JPG", 4157595, "20261119T132638", PICK_HIT },
		{ "key not in ledger",           "DSCF2884.JPG", 4000000, "20261119T140000", PICK_SAVE },
		{ "same name, other size",       "DSCF2883.JPG", 4157596, "20261119T132638", PICK_SAVE },
		{ "same name+size, other date",  "DSCF2883.JPG", 4157595, "20261120T090000", PICK_SAVE },
		{ "older than floor",            "DSCF2856.JPG", 3800000, "20261118T235959", PICK_OLDER },
		{ ".RAF",                        "DSCF2885.RAF", 57000000, "20261119T150000", PICK_LEFT },
		{ ".RAF older than floor",       "DSCF2605.RAF", 57000000, "20260718T154154", PICK_OLDER },
		{ "MOV new",                     "DSCF2886.MOV", 90000000, "20261119T150100", PICK_SAVE },
		{ "._ file name",                "._DSCF0719.JPG", 4096, "20261119T150100", PICK_NOT_PHOTO },
		{ "empty stem .RAF",             ".RAF", 4096, "20200714T082650", PICK_NOT_PHOTO },
		{ "no capture date",             "DSCF2887.JPG", 100, "", PICK_SAVE },
		{ "WAV (not on the allow-list)", "DSCF2888.WAV", 300000, "20261119T150200", PICK_LEFT },
		{ "lower-case .jpeg",            "dscf2889.jpeg", 300000, "20261119T150300", PICK_SAVE },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		enum Pick got = ledger_pick(&l, cases[i].name, cases[i].size, cases[i].date, cut);
		char label[200];
		snprintf(label, sizeof(label), "%-28s -> %-26s (want %s)", cases[i].label, pick_name(got), pick_name(cases[i].want));
		CHECK(got == cases[i].want, label);
	}
	CHECK(ledger_append(&l, "DSCF2885.RAF", 57000000, "20261119T150000", "left") == 0, "append DSCF2885.RAF left");
	CHECK(ledger_pick(&l, "DSCF2885.RAF", 57000000, "20261119T150000", cut) == PICK_HIT, "RAF with a left line -> skip (counted skipped, not left)");
	ledger_close(&l);

	// ---------- T4 · a cut last line ----------
	printf("T4 · cut last line\n");
	CHECK(ledger_open(&l, path, "20261119T000000") == 0, "reopen");
	size_t before = l.n;
	CHECK(before == 2, "2 good lines read back");
	ledger_close(&l);
	// simulate a kill in the middle of a write: half a line, no newline
	int fd = open(path, O_WRONLY | O_APPEND);
	const char *half = "DSCF2890.JPG\t41234";
	CHECK(write(fd, half, strlen(half)) == (ssize_t)strlen(half), "write half a line, no newline");
	close(fd);

	CHECK(ledger_open(&l, path, "20261119T000000") == 0, "next start opens the ledger");
	CHECK(l.cut_lines == 1, "1 cut line found and ignored");
	CHECK(l.n == before, "no earlier line lost");
	CHECK(ledger_find(&l, "DSCF2883.JPG", 4157595, "20261119T132638") >= 0, "DSCF2883.JPG still a hit");
	CHECK(ledger_find(&l, "DSCF2890.JPG", 41234, "") < 0, "cut DSCF2890.JPG is not a key");
	CHECK(ledger_append(&l, "DSCF2891.JPG", 5000000, "20261119T160000", "saved") == 0, "append after the cut");
	ledger_close(&l);
	CHECK(ledger_open(&l, path, "20261119T000000") == 0, "reopen again");
	CHECK(l.n == before + 1 && ledger_find(&l, "DSCF2891.JPG", 5000000, "20261119T160000") >= 0, "line after the cut reads clean");
	CHECK(l.cut_lines == 1, "the cut line stays ignored, nothing glued to it");
	{
		FILE *f = fopen(path, "r");
		int c, prev = 0, blank = 0;
		while (f && (c = fgetc(f)) != EOF) { if (c == '\n' && prev == '\n') blank++; prev = c; }
		if (f) fclose(f);
		CHECK(blank == 0, "no blank lines added by reopening");
	}
	ledger_close(&l);

	// a ledger with no floor line is refused (it would pull the whole card)
	char nofloor[1100];
	snprintf(nofloor, sizeof(nofloor), "%s/t4-nofloor.tsv", argv[1]);
	fd = open(nofloor, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	const char *line = "DSCF0001.JPG\t1\t20200101T000000\tsaved\t20261119T000000\n";
	(void)!write(fd, line, strlen(line));
	close(fd);
	CHECK(ledger_open(&l, nofloor, "20261119T000000") != 0, "ledger without a floor line is refused");
	ledger_close(&l);


	// ---------- fix 1 · a short write inside a running session ----------
	printf("fix 1 · short write, then another append, then reopen\n");
	char p1[1100];
	snprintf(p1, sizeof(p1), "%s/f1-ledger.tsv", argv[1]);
	unlink(p1);
	CHECK(ledger_open(&l, p1, "20261119T000000") == 0, "new ledger");
	CHECK(ledger_append(&l, "DSCF3001.JPG", 1000, "20261119T100000", "saved") == 0, "append DSCF3001.JPG");
	struct stat st1;
	fstat(l.fd, &st1);
	signal(SIGXFSZ, SIG_IGN);
	struct rlimit old_lim, lim;
	getrlimit(RLIMIT_FSIZE, &old_lim);
	lim = old_lim;
	lim.rlim_cur = (rlim_t)st1.st_size + 10; // room for 10 bytes only
	setrlimit(RLIMIT_FSIZE, &lim);
	int arc = ledger_append(&l, "DSCF3002.JPG", 2000, "20261119T110000", "saved");
	setrlimit(RLIMIT_FSIZE, &old_lim);
	CHECK(arc != 0, "append under a 10 byte limit fails");
	struct stat st2;
	fstat(l.fd, &st2);
	CHECK(st2.st_size == st1.st_size, "the half line is cut back");
	CHECK(ledger_append(&l, "DSCF3003.JPG", 3000, "20261119T120000", "saved") == 0, "next append in the same session");
	ledger_close(&l);
	CHECK(ledger_open(&l, p1, "20261119T000000") == 0, "reopen");
	CHECK(ledger_find(&l, "DSCF3003.JPG", 3000, "20261119T120000") >= 0, "the later line is found");
	CHECK(ledger_find(&l, "DSCF3001.JPG", 1000, "20261119T100000") >= 0, "the earlier line is found");
	CHECK(l.cut_lines == 0, "no cut lines");
	ledger_close(&l);

	// ---------- fix 3 · CRLF, blank first line, bad header ----------
	printf("fix 3 · CRLF and blank lines tolerated, bad header refused\n");
	struct { const char *label, *body; int ok; size_t n; } f3[] = {
		{ "CRLF line ends", "#floor\t20261119T000000\r\nDSCF3001.JPG\t1000\t20261119T100000\tsaved\t20261119T100001\r\n", 1, 1 },
		{ "blank first line", "\n\n#floor\t20261119T000000\nDSCF3001.JPG\t1000\t20261119T100000\tsaved\t20261119T100001\n", 1, 1 },
		{ "invalid floor date", "#floor\t2026111\nDSCF3001.JPG\t1000\t20261119T100000\tsaved\t20261119T100001\n", 0, 0 },
		{ "cut header", "#floor\t20261", 0, 0 },
		{ "entry before the floor", "DSCF3001.JPG\t1000\t20261119T100000\tsaved\t20261119T100001\n#floor\t20261119T000000\n", 0, 0 },
	};
	for (size_t i = 0; i < sizeof(f3) / sizeof(f3[0]); i++) {
		char p3[1100];
		snprintf(p3, sizeof(p3), "%s/f3-%zu.tsv", argv[1], i);
		int fd3 = open(p3, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		(void)!write(fd3, f3[i].body, strlen(f3[i].body));
		close(fd3);
		int orc = ledger_open(&l, p3, "20261119T000000");
		char label[160];
		snprintf(label, sizeof(label), "%-24s -> %s", f3[i].label, orc == 0 ? "opens" : "refused");
		CHECK((orc == 0) == f3[i].ok && (orc != 0 || l.n == f3[i].n), label);
		ledger_close(&l);
	}

	// ---------- fix 6b · floor lines ----------
	printf("fix 6b · last floor wins, floor never moves back\n");
	char p6[1100];
	snprintf(p6, sizeof(p6), "%s/f6-ledger.tsv", argv[1]);
	unlink(p6);
	CHECK(ledger_open(&l, p6, "20261119T000000") == 0, "new ledger, floor 20261119T000000");
	CHECK(ledger_raise_floor(&l, "20261121T090000") == 1, "raise to 20261121T090000");
	CHECK(ledger_raise_floor(&l, "20261120T000000") == 0, "lower 20261120T000000 is not written");
	CHECK(ledger_raise_floor(&l, "20261121T090000") == 0, "same date is not written");
	CHECK(strcmp(l.floor, "20261121T090000") == 0, "floor in memory 20261121T090000");
	ledger_close(&l);
	CHECK(ledger_open(&l, p6, "20200101T000000") == 0, "reopen");
	CHECK(strcmp(l.floor, "20261121T090000") == 0, "last #floor line wins on reopen");
	CHECK(ledger_pick(&l, "DSCF3010.JPG", 1, "20261120T120000", l.floor) == PICK_OLDER, "a file before the new floor is never collected");
	ledger_close(&l);
	{
		FILE *f = fopen(p6, "r");
		int c, floors = 0, prev = '\n';
		while (f && (c = fgetc(f)) != EOF) { if (prev == '\n' && c == '#') floors++; prev = c; }
		if (f) fclose(f);
		CHECK(floors == 2, "2 #floor lines in the file");
	}
	printf("\n%s · %d failed\n", fails ? "FAIL" : "pass", fails);
	printf("\nledger file after T4:\n");
	FILE *f = fopen(path, "r");
	int c;
	while (f && (c = fgetc(f)) != EOF) putchar(c);
	if (f) fclose(f);
	return fails ? 1 : 0;
}
