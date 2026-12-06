# x-t4-wifi

A macOS command-line tool that receives photos from a Fujifilm X-T4 over wifi. It uses the camera's `PC AUTO SAVE` mode and saves new JPEG and MOV files into `~/Pictures/x-t4-inbox/`. It can run as a user launch agent that always listens.

Built on [libfuji](https://github.com/petabyt/libfuji) and [libpict](https://github.com/petabyt/libpict) by Daniel Cook, vendored in `vendor/libfuji/`.

## what it does

- **Collect.** Saves new JPG, JPEG and MOV files from the camera. RAF stays on the card and is noted as `left`.
- **Remember.** A ledger (`~/.local/x-t4-wifi/ledger.tsv`) holds each file's name, size and capture date. A file in the ledger is not collected again.
- **Never harm.** It never writes, deletes or formats anything on the card. It never overwrites a file in the inbox. No root.
- **Send on (optional).** Copies each saved file to the folders named in `~/.local/x-t4-wifi/send-on.conf`, checked by sha256.
- **Card check (optional).** With the card in the Mac, `--card-check VOLUME` shows `card · safe` or `card · N not safe`.
- **Tether mode (optional).** With the camera in `WIRELESS TETHER SHOOTING FIXED`, each frame is saved under its card name, then its copy is cleared from camera memory. The card is never touched.

## what it needs

- macOS (it uses CoreFoundation, CommonCrypto, `launchctl` and `osascript`)
- the Xcode command line tools (a C compiler) and CMake 3.15 or newer
- a Fujifilm X-T4 on the same wifi network as the Mac · other Fujifilm models: not tested
- python3, only if you set a sort script with `--sort-script`

No network access is needed to build. libusb is not used.

## build

```
cmake -S . -B build && cmake --build build
```

## run

```
build/x-t4-wifi            # receive, exit when the camera is done
build/x-t4-wifi --list     # list what the camera offers, write nothing
build/x-t4-wifi --help     # every option
```

On the camera: playback, then MENU/OK, then `PC AUTO SAVE`. The tool answers to the client name `libfuji`, so the camera must be registered to that name in its `PC AUTO SAVE SETTING` while the tool runs.

## launch agent

```
sh tools/install.sh        # copy to ~/.local/x-t4-wifi/ and start the agent x-t4-wifi.collect
sh tools/uninstall.sh      # stop the agent and remove its plist
```

`install.sh` writes `send-on.conf` once, with a `proton` line (a Proton Drive folder under `~/Library/CloudStorage/`) and an `ssd` line (`/Volumes/ssd/photos`). Edit both roots to your own folders. A root that is missing counts as away. Log: `~/Library/Logs/x-t4-wifi.log`.

## tests

```
build/test-ledger
build/test-tether
sh tests/test_home.sh SCRATCH_DIR    # scratch folders only, mounts a small disk image
```

## version

The release stamp is the one line in [VERSION](VERSION). The build reads it and `--help` prints it as its last line.

## licence

- Code, this README and [CREDITS.md](CREDITS.md): MIT · [LICENSE](LICENSE)
- The record files [DECISIONS.md](DECISIONS.md) and [CLAUDE.md](CLAUDE.md): CC BY 4.0 · [LICENSES/CC-BY-4.0.txt](LICENSES/CC-BY-4.0.txt)
- `vendor/libfuji/`: MIT (libfuji, fp, ezxml) and Apache 2.0 (libpict), each with its own licence file

Who made what: [CREDITS.md](CREDITS.md).

## clone

```
git clone https://github.com/fluffyorangutan/x-t4-wifi
```
