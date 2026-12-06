# x-t4-wifi · anchor

**What this is.** A small tool. It receives photos from a Fujifilm X-T4 over wifi, in the camera's `PC AUTO SAVE` mode, and saves them into `~/Pictures/x-t4-inbox/`. Since D-008 it also runs as a user launch agent that always listens. A play project: free only, nothing recurring, nothing as root.

## how to work here

1. Read this file, then [DECISIONS.md](DECISIONS.md).
2. Facts come from a command or Nevil's words. A missing fact is an `owed ·` slot.
3. A live test needs a person at the camera. Ask once per test, one step at a time. Read the tool output yourself.
4. Update DECISIONS, then commit. Stage by path.

## laws of the tool

- Only creates new files in the inbox. Never deletes, moves or overwrites one.
- A file whose key (name + size + capture date) is in the ledger is not collected again. Only JPG, JPEG and MOV are downloaded; the rest is noted as `left` (D-009).
- Same name + same size in the inbox: skip. Same name, other size: write `NAME-1.EXT` beside it and say so.
- Never writes, deletes, formats or changes anything on the card. In a tether session it may clear a frame copy from camera memory, only after the file is safe in the inbox and the ledger (D-016). It does not set `0xD228`.
- Keeps the camera's file names and file dates.
- No root, ever. One user launch agent, `x-t4-wifi.collect`, is allowed (D-008). A hand run still exits when the camera is done.
- Client name `libfuji` is the name the camera is registered to. Do not change it.

## build and run

```
cmake -S . -B build && cmake --build build
build/x-t4-wifi            # save
build/x-t4-wifi --list     # list what the camera offers, write nothing
sh tools/install.sh        # install the fixed copy and start the agent
sh tools/uninstall.sh      # stop the agent
```

## the files

| file | holds |
|---|---|
| [src/x-t4-wifi.c](src/x-t4-wifi.c) | the tool |
| [src/ledger.c](src/ledger.c) | the ledger of collected files · tests in [tests/test_ledger.c](tests/test_ledger.c) |
| [src/places.c](src/places.c) · [src/cloud.c](src/cloud.c) | send-on and the card check |
| [src/tether.c](src/tether.c) | the tether session · tests in [tests/test_tether.c](tests/test_tether.c) |
| [tools/](tools/) | `install.sh` · `uninstall.sh` for the launch agent |
| [src/tether-probe.c](src/tether-probe.c) | read-only probe for rung 2 candidate A (D-013), built by hand |
| `~/.local/x-t4-wifi/` | the installed binary, the ledger, the lock |
| [vendor/libfuji/](vendor/libfuji/) | libfuji `2f22714` + libpict `9b5d9fd`, upstream code unchanged, sample data left out (D-002) |
| [VERSION](VERSION) | the release stamp, printed at the end of `--help` |
| [DECISIONS.md](DECISIONS.md) | numbered, append-only |
| [CREDITS.md](CREDITS.md) | people, code, licences, what AI wrote |
| `logs/` | live test logs, git-ignored |
