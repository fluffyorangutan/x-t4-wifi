// ledger · the append-only record of every file the tool has seen.
// One line per file: name \t size \t capture date \t status \t time written
// First non-blank line: #floor \t YYYYMMDDThhmmss. A later #floor line moves it; the last wins.
// CRLF line ends and blank lines are tolerated. A missing or bad header is refused.
// Key: name + size + capture date. Dates are camera local time, "YYYYMMDDThhmmss".
#ifndef X_T4_LEDGER_H
#define X_T4_LEDGER_H

#include <stddef.h>

#define LEDGER_DATE_LEN 16

struct LedgerEntry {
	char name[64];
	unsigned long long size;
	char date[LEDGER_DATE_LEN];
	char status[12];
};

struct Ledger {
	char path[1024];
	int fd; // O_APPEND
	char floor[LEDGER_DATE_LEN];
	struct LedgerEntry *items;
	size_t n, cap;
	int cut_lines; // lines found cut or malformed on open
};

// Opens (or creates) the ledger. A new ledger gets `floor_if_new` as its floor.
// A cut last line (no newline) is ignored, and a newline is appended so the
// next line starts clean. Returns 0 or -1 (errno set).
int ledger_open(struct Ledger *l, const char *path, const char *floor_if_new);
void ledger_close(struct Ledger *l);

// Read-only open: never creates, never writes. fd stays -1.
int ledger_open_ro(struct Ledger *l, const char *path);

// Appends a new #floor line if `date` is later than the floor. The floor never
// moves back. Returns 1 if raised, 0 if not, -1 on error.
int ledger_raise_floor(struct Ledger *l, const char *date);

// Index of the entry with this key, or -1.
long ledger_find(const struct Ledger *l, const char *name, unsigned long long size, const char *date);

// Index of the newest entry with this size and capture date (any name), or -1.
long ledger_find_sd(const struct Ledger *l, unsigned long long size, const char *date);

// Appends one line and flushes it to disk (fsync). Also adds it to memory.
// A short or failed write is cut back; returns -1 with errno, and the caller ends the session as failed.
int ledger_append(struct Ledger *l, const char *name, unsigned long long size, const char *date, const char *status);

// A plain camera file name: not empty, no '/', not starting with '.',
// and a stem before the extension (".RAF" is not a photo).
int ledger_safe_name(const char *n);

// 1 if the name ends in .RAF (any case).
int ledger_is_raf(const char *n);
// 1 if the name ends in .JPG, .JPEG or .MOV (any case).
int ledger_is_wanted(const char *n);

enum Pick {
	PICK_NOT_PHOTO, // ._ file, empty stem, bad name
	PICK_OLDER,     // older than the cut date: stop this run
	PICK_LEFT,      // not JPG/JPEG/MOV (RAF, WAV ...): stays on the card (D-009)
	PICK_HIT,       // key already in the ledger: skip
	PICK_SAVE,      // new: download
};

// The whole choice for one camera file. `cut` is the walk's cut date
// (the floor, or a later --since on a hand run). An empty or unreadable
// capture date is never treated as older.
enum Pick ledger_pick(const struct Ledger *l, const char *name, unsigned long long size, const char *date, const char *cut);

// "YYYYMMDDThhmmss" from a time_t, local time.
void ledger_fmt_date(long long t, char out[LEDGER_DATE_LEN]);

#endif
