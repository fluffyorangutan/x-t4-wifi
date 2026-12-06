// places · send-on (P2) and the card check (P3) of the home mode gate.
// Written by Claude (Anthropic), 19 nov 2026.
//
// A place is a named folder root, one per line in send-on.conf:
//   proton <tab> ~/Library/CloudStorage/ProtonDrive-...-folder/photos
//   ssd <tab> /Volumes/ssd/photos
// A name is [a-z0-9-]{1,16}. Any other name refuses the whole file.
// The tool never creates a root. A root that is missing is "away".
// Under a root it only makes YYYY/YYYY-MM-DD folders and new files.
// It never overwrites, moves or deletes a file there (only its own .part temp files).
//
// sent.tsv, append-only: name \t size \t capture date \t sha256 \t place \t time written [\t clash]
//   (6 fields: sent or found there · 7th field `clash`: same name, other file, noted once)
// hash-cache.tsv, append-only: path \t size \t mtime \t sha256 (place files only, never card files)
#ifndef X_T4_PLACES_H
#define X_T4_PLACES_H

#include <stddef.h>

#define MAX_PLACES 4

struct Place {
	char name[32];
	char root[1024];
};

struct Places {
	struct Place p[MAX_PLACES];
	int n;
};

// Reads the config. Missing file: 0 places, returns 1. Bad line or bad name: 0 places,
// returns -1 and `bad` (if given) holds the line number. Else 0.
int places_load(struct Places *ps, const char *conf_path, int *bad_line);

// 1 when the root is there and usable. A root under /Volumes/X must be on its own
// volume (not a stray folder on the boot disk).
int place_present(const struct Place *p);

struct SendTotals {
	int sent, hits, clash, waiting[MAX_PLACES], failed, missing, already, date_off;
	int busy; // 1: another send-on held the lock, nothing done
};

// Sends every `saved` ledger file (from ledger index `from` on) not yet in sent.tsv
// to every present place. inbox: the inbox root (top level or one sub-folder down).
// try_only: if another send-on runs, return at once with t->busy = 1.
// Returns 0, or -1 when sent.tsv or the ledger can not be read.
int sendon_run(const struct Places *ps, const char *ledger_path, const char *inbox,
	const char *sent_path, const char *cache_path, size_t from, int try_only, struct SendTotals *t);

struct CardTotals {
	int files, safe, not_safe;
	char why[24];      // set when there is no verdict: read failed · empty · config · changed · X away
	char away_name[32];
};

// Read-only check of a card mounted at `card` (it must hold DCIM/).
// Card files are always hashed fresh. full: place files too (no cache).
// Returns 0 all safe · 1 some not safe · 4 a place away · 2 no verdict (t->why).
int card_check(const struct Places *ps, const char *card, const char *cache_path, int full, struct CardTotals *t);

#endif
