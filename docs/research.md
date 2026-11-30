# Technical research — 2026-11-30

This is a source review, not hardware acceptance. Public repositories were cloned read-only
into an ignored research directory. No reference repository was edited. The owner-supplied
requirements were read in full. Findings below distinguish code evidence from README claims.

## Sources and licensing

| Source | Reviewed commit | License evidence / decision |
|---|---|---|
| [ant-m13/garlic-savemgr](https://github.com/ant-m13/garlic-savemgr) | `5be0ac27bf1842c6a50a00ee5cc3b45220148190` | No root LICENSE at reviewed commit. CMP extraction comments do not grant redistribution rights. No source copied. |
| [earthonion/garlic-savemgr](https://github.com/earthonion/garlic-savemgr) | `59abc82f7d4ad132e8b2c9e52f200c1e826f823a` | No root LICENSE at reviewed commit. No source copied, even though other projects describe Garlic as GPL. |
| [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) | inspected HEAD `6dfb63e80473652badecb1bbe56897a884fd0733`; release 0.50 `4122b714c7e7a9449d403812b9d640bf7a55af3f` | GPLv3+ by default, BSD for FreeBSD headers. Payload links SDK CRT/libc; use GPL-3.0-or-later for the combined application. |
| [ps5-payload-dev/pacbrew-repo](https://github.com/ps5-payload-dev/pacbrew-repo) | HEAD `722187f0ee246c0d7d57401c8a97de1c7f4e2ff0`; release 0.41.1 `2e8bfaaa878392ae673c1fa07837cad1e9f8584b` | GPL build recipes; each library has its own license. Package labels are not sufficient license evidence. |
| [ps5-payload-dev/elfldr](https://github.com/ps5-payload-dev/elfldr) | `569a642092ede64a5fc15f5f859d810bc20fe6e3` | GPLv3+. Read loader/bootstrap/socket and notification source. No code copied. |
| [sahlberg/libsmb2](https://github.com/sahlberg/libsmb2) | HEAD `5fdd128012b384ed2a79293611d7f7dbaaa84cc7`; build tag `libsmb2-6.2` | COPYING identifies core client as LGPL-2.1-or-later. Examples/DCE portions have separate notices; 6.2 source accompanies releases. Static linking requires corresponding source/relink materials. |
| [quer3q/ShadowMountPlus](https://github.com/quer3q/ShadowMountPlus) | `30c5a2b791ada7a78ccbda92f4bc3b1fa1cf27dd` | GPLv3. Save measurement, process/title checks, long-running service and notifications reviewed; no hooks, addresses or source imported. |
| [ps5-payload-dev/websrv](https://github.com/ps5-payload-dev/websrv) | `7748df9d2a43822a5ebfda149f43d4f2696d640b` | GPLv3+. Demonstrates a resident network payload and libsmb2 use, not native save-restore correctness. |
| [heni0xyz/PS5Save](https://github.com/heni0xyz/PS5Save) | `5ea16d5` (v4), with previous `e34446f`, `47bb6ce` | GPLv3+. Read main.c/title_activity.h and recent changes around reboot/rest-mode indexing. Native mount signatures are community ABI, not universal firmware validation. No source copied. |
| [JakeBusler/PS5-Cloud-Save](https://github.com/JakeBusler/PS5-Cloud-Save) | `b85b99c`, recent `b6f40c0`, `4a9c70c` | Additional current implementation found. Not used as a source dependency or license grant. Hardware claims in its README are not evidence for this project. |
| [Yandex Disk REST](https://yandex.ru/dev/disk/rest/) | official documentation, no source commit | Initial requested URL and reference pages failed through the browser research tool. Official REST entry point was available in search; primary Yandex protocol implementations and synthetic HTTPS tests supplement the review. Real OAuth/cloud verification remains NOT RUN. |

GitHub release APIs confirmed SDK v0.50 and PacBrew v0.41.1 are current published releases
at review time. Their release-asset SHA-256 digests were independently matched to downloads.
The repository supplied as destination was initially empty/private; no prior application existed.

## Garlic/native review

Targeted source review included `src/main.c`, `src/CMP/accounts.c`, `pfs_rebuild.c`, `ps5param.c`,
`native_key.c`, `key_capture.c`, `metadata_layout.c`, `lifecycle.c`, `save_usage.c`, `instance_control.c`,
`src/sfo_account.h`, `src/webdav.c`, `src/yandex.c`, Makefile, CI scripts and archive/network/UI tests.

- Discovery scans `/user/home/<local-user>/savedata_prospero/<PPSA-title>/`, independently of
  installed games. Account identity is separate from a local user folder. Name-based account
  mappings can be ambiguous; PS5 SaveBackup never treats display-name equality as ownership.
- Original save images, sealed per-container material, protected metadata and registration
  must remain consistent. A plain directory ZIP is insufficient for PS5 restore.
- The code handles protected `PS5PARAM` in the image header, including an observed offset
  `0xC00`. CoW images may expose a placeholder `sce_sys/param.sfo`; editing that file alone
  cannot implement Resign. Physical-SFO and protected-SFO cases differ.
- PFS rebuild paths include native ioctls, geometry, block sizes/counts and native key handling.
  Source comments explicitly distinguish observed layout from proven universal ABI. These
  constants/structures are not adopted as a portable native backend.
- Encrypted and decrypted exports may include `chives.json`, physical/virtual SFO data and
  geometry/ownership records. Legacy import must classify a concrete format, validate all
  sidecars and refuse missing information. It is not yet implemented here.
- Installation also updates registration. File replacement and an application SQLite transaction
  cannot make Sony's registration database and PFS filesystem atomic. A transaction/rollback
  protocol must be verified on disposable hardware saves before enabling native writes.
- The source calls running-application/title services for game-close automation. Correctness
  under title launch races, suspend/resume and unsupported firmware is not demonstrated by
  those calls. Delay alone cannot prove a safe native snapshot.
- Garlic's instance-control code includes cooperative takeover/shutdown behavior. This project
  deliberately uses a kernel-held lock and exits the second process; it never asks the first
  process to stop or replace itself.
- WebDAV/Yandex code and integration fixtures demonstrate useful protocol concerns: bounded
  responses, credentials, temporary URLs, async operations and CA embedding. All adapters here
  were written independently and tested against new synthetic fixtures.

## Selected build inputs

`dependencies.lock.json` is authoritative. SDK 0.50 ZIP: `2993a69e…9557bb2`;
PacBrew 0.41.1 tarball: `e811bc2e…9287887`. The exact full digests are checked before extraction.
PacBrew provides curl 8.18.0 (HTTPS/FTPS/OpenSSL enabled in target pkg-config metadata),
OpenSSL 3.5.2, SQLite 3.46.1, json-c 0.19, libsmb2 source tag 6.2 (its pkg-config version
still says 6.1.0), zlib 1.3.2, zstd 1.5.6, libpsl 0.21.5 and libiconv 1.17.

Bundled libarchive 3.7.4 and libxml2 2.13.5 are too old for a new untrusted-input service.
The build therefore overlays pinned **libarchive 3.8.11** and **libxml2 2.15.4** from their
official releases. The libarchive release is explicitly a security/bugfix release:
[upstream releases](https://github.com/libarchive/libarchive/releases/tag/v3.8.11).
Runtime PS5 transport/crypto behavior is still NOT RUN; static linking and advertised
protocol flags do not prove hardware behavior.

Host tests reproduced json-c 0.18's strict-mode rejection of valid Cyrillic UTF-8, matching
[upstream issue #875](https://github.com/json-c/json-c/issues/875). The parser validates
UTF-8 codepoints and normalizes non-ASCII string codepoints to JSON escapes before strict
parsing. It additionally rejects duplicate keys, NUL strings and non-finite numbers.
Tests cover that compatibility behavior on the host; the PS5 build uses json-c 0.19.

## Design references

See design.md for exact commits/licenses and the chosen direction. README/SKILL materials
were read as design literature. No remote installer, hook, code-generation CLI or reference
project script was executed. Marketing-page rules were not imported into this three-section
appliance UI. No design dependency is linked into the ELF or required in Actions.

## Decisions and unresolved proof

1. Independent GPLv3+ implementation; no unlicensed Garlic modules copied.
2. One bounded operation worker and short mutex-protected SQLite transactions, DELETE journal/FULL sync.
3. Separate commit markers and full read-back; transferred byte count is not verification.
4. Native inventory may run read-only. Native snapshots, PFS/metadata/registration writes,
   profile rebinding and game exclusion remain unavailable until hardware evidence exists.
5. No model/firmware range is advertised as physically supported. One-console multi-profile
   testing and external two-console testing are separate acceptance categories.
