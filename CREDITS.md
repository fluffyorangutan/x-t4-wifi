# credits · x-t4-wifi

## who

| who | what | licence |
|---|---|---|
| Nevil Hitesh | the idea, the live tests, the rulings | MIT · [LICENSE](LICENSE) |

## fonts

| font | licence |
|---|---|
| none · a command-line tool | · |

## assets

| asset | maker | licence |
|---|---|---|
| none | · | · |

## code and libraries taken in

| what | by | licence | link | how it is used |
|---|---|---|---|---|
| libfuji, upstream commit `2f22714` | Daniel Cook (petabyt) | MIT · [vendor/libfuji/LICENSE](vendor/libfuji/LICENSE) | https://github.com/petabyt/libfuji | PC AutoSave discovery, the Fujifilm PTP/IP setup, the file download · vendored in `vendor/libfuji/`, code unchanged, sample data left out |
| libpict (was camlib), upstream commit `9b5d9fd` | Daniel Cook (petabyt) | Apache 2.0 · [vendor/libfuji/libpict/LICENSE](vendor/libfuji/libpict/LICENSE) | https://github.com/petabyt/libpict | the PTP and PTP/IP layer under libfuji · vendored in `vendor/libfuji/libpict/` |
| lua-cjson, named in libpict's README | owed · maker | MIT (per libpict's README) | owed · link | named by libpict · not used by this build |
| fp, inside libfuji | Daniel Cook (petabyt) | MIT, with libfuji | https://github.com/petabyt/libfuji | compiled in by libfuji's build · not called |
| ezxml, inside fp | Aaron Voisine | MIT · header of `vendor/libfuji/fp/src/ezxml.c` | owed · link | compiled in with fp · not called |
| furble | gkoh | MIT | https://github.com/gkoh/furble | credited by libfuji for its Bluetooth code (`lib/bluetooth.c`) · not compiled here |
| libusb | the libusb project | owed · licence | https://github.com/libusb/libusb | not linked · this build sets `PTP_NO_USB` (wifi only) |
| CommonCrypto (sha256) · CoreFoundation (URL resource values) | Apple | part of macOS | https://developer.apple.com | system frameworks, linked, not copied |
| Fudge | Daniel Cook (petabyt) | owed · licence | https://github.com/petabyt/fudge | read only, to see how an app calls the download · no code taken |

## what AI wrote

| files | by | when |
|---|---|---|
| `src/x-t4-wifi.c`, `CMakeLists.txt`, `CLAUDE.md`, `DECISIONS.md`, this file | Claude Opus 5.5 (Anthropic), under Nevil's direction | 19 nov 2026 |
| rung 1 · `src/ledger.c`, `src/ledger.h`, `tests/test_ledger.c`, `tools/install.sh`, `tools/uninstall.sh` | Claude Opus 5.5, to a gate written by Claude Fable (Anthropic) | 19 nov 2026 |
| home mode P0, P2, P3 · `src/tether-probe.c`, `src/places.c`, `src/places.h`, `src/cloud.c`, `src/cloud.h`, `tests/test_home.sh` | Claude Opus 5.5, to a gate written by Claude Fable | 19 nov 2026 |
| home mode P1 · `src/tether.c`, `src/tether.h`, `tests/test_tether.c` | Claude Opus 5.5, to a gate and D-020 by Claude Fable | 20 nov 2026 |
| public cut · `README.md`, `VERSION`, `src/version.h.in`, the cleaning of the record files | Claude Opus 5.5 | 7 dec 2026 |
| the code under `vendor/` | the upstream authors, unchanged | · |
