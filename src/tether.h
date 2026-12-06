// tether · P1 of the home mode gate: the camera in WIRELESS TETHER SHOOTING FIXED.
// Written by Claude (Anthropic), 20 nov 2026.
//
// The camera gives no card name for a memory copy (D-020). It gives a shot counter,
// device property 0xD154. Card number = counter - offset. The offset lives in
// ~/.local/x-t4-wifi/tether-offset (one line) and is checked against every card read.
//
// tether.tsv, append-only, one line per memory copy and per card match:
//   name \t size \t capture date \t counter \t offset \t handle \t status \t time written
//   status: guess · left · unnamed (a copy) · confirmed · recalibrated (a card match)
//   counter: the shot counter of that copy, -1 when not known. offset -1: none.
#ifndef X_T4_TETHER_H
#define X_T4_TETHER_H

#include <stddef.h>
#include <stdint.h>

#define TETHER_STORE_STILL 0x10000001u
#define TETHER_STORE_LIVE  0x10000002u
#define TETHER_COUNTER_PROP 0xD154
#define TETHER_FREE_PROP    0xD20E
#define PCSS_PORT 51562
#define TETHER_DATE_SLACK 2 // seconds: a FAT card keeps file dates in 2 s steps

// ---- the delete rule (H2) · the one check ----
// 1: the memory copy may be deleted. Only in a tether session, only a handle in
// store 10000001 or 10000002, only when its ledger line is on disk with a status
// that says the file is safe (saved · guess · left · seeded). `unnamed` or no line: 0.
int tether_may_delete(int tether_session, uint32_t storage_id, const char *ledger_status);

// ---- naming (P1, D-020) ----
struct MemObj {
	uint32_t handle;
	char name[64];          // memory name, DSCF0001.jpg (the handle, not the card)
	unsigned long long size;
	char date[16];          // capture date YYYYMMDDThhmmss
};

struct TName {
	char name[64];  // card name DSCFnnnn.EXT, or TETHER-<date>-<handle>.EXT
	long count;     // the counter of this shot, -1 when not known
	int shot;       // shot index in the batch, 0 = oldest
	int unnamed;    // 1: no certain name
};

// Names a batch of new memory copies, oldest first (handle order).
// A RAF and a non-RAF with the same capture date, one after the other, are one shot.
// counter: 0xD154 read with these copies waiting (-1: not read). offset: -1 none.
// prev_counter: counter at the last batch of this session (-1: first batch).
// Returns NULL when all are named, else the reason all are unnamed:
//   offset · counter · jump · order · folder
const char *tether_name_batch(const struct MemObj *o, int n, long counter, long offset,
	long prev_counter, struct TName *out);

// "DSCF2911.JPG" -> 2911. -1 if not DSCFnnnn.EXT.
int tether_card_number(const char *name);

// ---- the offset file ----
// The offset, or -1 when the file is missing or not one number.
long tether_offset_read(const char *path);
// Writes the file in one step (temp, fsync, rename). 0 or -1.
int tether_offset_write(const char *path, long offset);

// ---- tether.tsv ----
int tether_log_append(const char *path, const char *name, unsigned long long size, const char *date,
	long counter, long offset, long handle, const char *status);

// ---- calibration (D-020 ask 2) ----
// Load tether.tsv, then show it every card file seen (card check or PC AUTO SAVE).
struct TEntry { char name[64]; unsigned long long size; long long when; long count, offset; char status[16]; };
struct TetherCal {
	struct TEntry *e;
	size_t n;
	// the newest match decides the offset
	long long best_when;
	long best_offset;
	char best_card[64];
	int matched, confirmed;
};
int tether_cal_load(struct TetherCal *c, const char *tsv_path);
// One card file: name DSCFnnnn.EXT, size, capture date. Returns 1 on a match.
int tether_cal_see(struct TetherCal *c, const char *tsv_path, const char *card_name,
	unsigned long long size, const char *date);
// Writes the offset file when the newest match says another offset.
// Returns 0 no change · 1 offset changed · -1 write failed. *old_off, *new_off for the log.
int tether_cal_finish(struct TetherCal *c, const char *tsv_path, const char *offset_path, long *old_off, long *new_off);
void tether_cal_free(struct TetherCal *c);
// Walk a card's DCIM, stat only (never opens a file), and show each JPG/MOV/RAF.
int tether_cal_card(struct TetherCal *c, const char *tsv_path, const char *card);

// ---- announce (P1) ----
// The PCSS message the camera waits for.
int pcss_message(char *out, size_t len, const char *local_ip);
// The active interface: local ip, broadcast address, name, gateway ip and mac ("aa:bb:..").
struct NetInfo { char ifname[32], local[64], bcast[64], gw[64], gw_mac[24]; };
int net_info(struct NetInfo *ni);
// 1 when the home file holds this gateway mac (any case). Missing file or other mac: 0.
int home_matches(const char *home_path, const char *gw_mac);
// One datagram to dst:port. 0 or -1.
int pcss_send(int sock, const char *dst_ip, int port, const char *msg);

// "YYYYMMDDThhmmss" -> seconds (local time), -1 if not readable.
long long tether_date(const char *s);

#endif
