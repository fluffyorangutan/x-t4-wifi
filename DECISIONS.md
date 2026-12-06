# x-t4-wifi · decisions

Append-only. Numbered. Newest last.

Cleaned for the public repo on 7 dec 2026: private paths, disk and card names, file counts and personal notes are out. Commit hashes of the old private history point nowhere and are marked `old history`. The live test logs named here stay private and are not in this repo.

**D-001 · 19 nov 2026 · the folder is `x-t4-wifi`, its own git repo.** Nevil's pick.

**D-002 · 19 nov 2026 · libfuji and libpict are vendored, not submodules.** Copied at libfuji `2f22714` and libpict `9b5d9fd` (upstream commits), unchanged, with their licences. A rebuild needs no network and no ssh key. For the public repo the upstream sample data (fp preset files, d185 captures, camera test logs) is left out; no build step reads it.

**D-003 · 19 nov 2026 · wifi only: the build sets `PTP_NO_USB`.** No libusb is fetched or linked. The tool never talks USB.

**D-004 · 19 nov 2026 · the tool never sets `0xD228`.** The real Fujifilm app likely tells the camera which files it already has through that property. Setting it would change the camera's own record. So the camera offers its whole card every session, and the tool skips files the inbox already has (same name and size).

**D-005 · 19 nov 2026 · `0xD228` stays off, for a new reason: it is a progress text, not a filter.** The two samples in `vendor/libfuji/docs/autosave.md` decode as UTF-16 ` 0/60` and ` 0/60:ERR(-1)`: done/total plus an error, most likely what the camera screen shows. It cannot make the camera offer only new files. D-004's reason is replaced by this one. Reading, not proven on the X-T4.

**D-006 · 19 nov 2026 · the card list is in blocks; the tool finds block ends fresh each session.** Read against a card copy. One block holds one-file frames (JPEG only, RAF only, MOV) by file number. One holds macOS `._` files. One holds RAF+JPEG pairs. Handles shift when a photo lands, so no handle is ever stored. A refused handle, a name starting with `.`, or an empty stem is counted `notphoto`, never `failed`.

**D-007 · 19 nov 2026 · first live save passes.** Every JPEG of the session matched the card by name, size, `shasum -a 256` and file date. Speed 0.71 MB/s.

**D-008 · 19 nov 2026 · the tool may run as a user launch agent.** Nevil's yes. The old law "no service, no launch agent, started by hand" is replaced: one user launch agent, `x-t4-wifi.collect`, no root, removed by `tools/uninstall.sh`. No root stays a law.

**D-009 · 19 nov 2026 · wifi brings JPEG and MOV only; RAF stays on the card.** Nevil's pick. A RAF is noted in the ledger as `left` and comes by the card slot. Reason: speed is 0.71 MB/s.

**D-010 · 19 nov 2026 · rung 2 gets probed: candidate A first, then B.** Nevil's pick. Candidate A is `WIRELESS TETHER SHOOTING FIXED`. Candidate B is the Mac acting as the paired phone over Bluetooth. Each probe ends in a written verdict here. Rung 3 (custom firmware) stays closed.

**D-011 · 19 nov 2026 · rung 1 is built and passes its live tests.** Commit: old history. The agent `x-t4-wifi.collect` runs `~/.local/x-t4-wifi/x-t4-wifi --daemon`. Live, with no touch on the Mac: a rerun saved 0 and skipped all; new JPEGs were saved; RAW+JPEG frames saved the JPEG and noted the RAF as `left`. Each session sent one notification. Calls inside the build: the floor moves to (newest capture date seen minus 48 h) after a clean walk · a notification comes only when something is saved, left or failed · only JPG, JPEG and MOV are downloaded.

**D-012 · 19 nov 2026 · the sort script is read where it lives.** A launch agent may need a macOS privacy prompt to read it. No copy of the sort script is kept. In the public repo there is no default sort script; `--sort-script FILE` sets one.

**D-013 · 19 nov 2026 · rung 2 candidate A (wireless tether fixed): first read.** Live probe, read-only. What it showed:
- The camera joins the wifi by itself at power on and calls the Mac on port 51560 with no menu. It calls only after the Mac announces itself on UDP port 51562 at the right broadcast address. libfuji sends that to `192.168.1.255`, which is wrong on a network with another broadcast address.
- Card files: no. The camera shows two memory stores, `Still` and `Live`. The card is not offered.
- Each frame is held in camera memory as `DSCF0001.raf`, `DSCF0002.jpg` (not the card's names) until a computer takes it. The CONNECTION SETTING menu was shown disabled while frames were held.
- Taking a frame in this mode means download, then delete it from camera memory. That is against the law "never delete on the camera".

**D-014 · 19 nov 2026 · the files collected by the agent match the card.** Same name, same size, same `shasum -a 256`, same file date as the card's `DCIM/100_FUJI`. Rung 1 is done.

**D-015 · 19 nov 2026 · correction to D-013: in tether mode the frames DO go to the card.** The card holds the frames under their normal names, with sizes equal to the frames the probe saw in camera memory. One was shot with the Mac not calling. So: the camera writes each frame to the card with its normal name, and also holds a copy in memory for the computer. What stays true: while a frame waits in memory, playback is locked and CONNECTION SETTING is disabled; power off asks `CANCEL TRANSFERING AND TURN OFF THE CAMERA`. The memory counter `0xD20E` went `1F` then `1E`, so the hold is likely about 31 frames; what happens when it is full is not tested. Verdict for A, corrected: **works with a cost.** Near the Mac it is hands-free and live. Away from it you can shoot but not review, until you cancel at power off. Taking a frame means deleting the memory copy on the camera (the card copy stays).

**D-016 · 19 nov 2026 · the tool may clear a frame copy from camera memory in tether mode. The card is never touched.** Nevil's ruling. `WIRELESS TETHER SHOOTING FIXED` becomes the home mode (candidate A, D-015). The law "never deletes anything on the camera" is narrowed: the card is never written, deleted or changed; a memory copy may be deleted after the file is safe in the inbox and in the ledger.

**D-017 · 19 nov 2026 · each collected photo is sent on by the tool: a Proton Drive folder and an SSD.** Nevil's yes. Copies are checked by `shasum -a 256`. The inbox copy stays. The folder layout is `photos/YYYY/YYYY-MM-DD/NAME`. The places are named in `send-on.conf`; the card check needs one called `proton` and one called `ssd`.

**D-018 · 19 nov 2026 · the tool never deletes from the card. It proves, you format.** When the card is in the Mac, the tool checks each card file against the SSD and the Proton folder and shows `card · safe` or `card · N not safe`. Formatting stays a hand step in the camera.

**D-019 · 19 nov 2026 · send-on and the card check are live.** Commits: old history. At start the agent sent the files saved that day to both places, hashes equal. The Proton upload state can be read through the installed tool (`--cloud-state`). owed · a read that shows `uploaded yes`. Until the tool records that, `sent` and `card · safe` prove "in the Proton folder", not "uploaded".

**D-020 · 20 nov 2026 · P0 result: the camera gives a counter, not the name. Card name = `0xD154` + offset.** Live probe, camera in `WIRELESS TETHER SHOOTING FIXED`, card in. Two JPEG-only shots. Memory objects: handle 1 `DSCF0001.jpg`, handle 2 `DSCF0002.jpg`. The card then held two files with size and date equal to the memory objects. Property `0xD154` moved by one per shot. So card number = `0xD154` minus an offset (533 in that run; `tools/install.sh` writes it as a first guess). ObjectInfo gives no name: `sequence 0`, `keywords ""`, `modified ""`. Other props that moved: `0xD20E` 1F to 1E (free slots), `0xD20D` a string that counts down per shot, `0xD209` 3 to 4, `0xD212` events, `0x5011` clock. owed · whether one RAW+JPEG shot moves `0xD154` by one or two. owed · whether the offset holds after a card swap, format or folder change (a new folder `101_FUJI` would reset the number). The offset is kept in a file and checked by size and capture date against the card each time the card is read. A wrong guess never overwrites (inbox law). Connect notes: the camera called several times (about 75 s) before the handshake worked; the camera's standby ended a probe run after 2 min.

**D-021 · 20 nov 2026 · send-on layout settled, JPEG only.** Nevil's word on `photos/YYYY/YYYY-MM-DD/NAME` (D-017). JPEG only for now, so the RAW+JPEG question in D-020 is parked. Before trusting tether names with RAW+JPEG, test whether `0xD154` moves by one or two per shot.
