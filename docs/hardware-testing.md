# Hardware acceptance — all NOT RUN

Only one physical PS5 is assumed available to the owner. No console connection was provided to
this development environment. Do not mark these tests passed from Linux mocks or ELF builds.
Never test destructive behavior on the only copy of a real save. No formatting or deletion of main
user profiles is required. Enable native operations only after their implementation and safety review.

## Record for every run

Date/time UTC; exact ELF version/SHA-256/commit; model (PS5/Slim/Pro), firmware, loader/version;
game/version/Title ID/slot; original and target local user IDs, PSN identity equality (redacted,
not account secrets); representation; storage type/server/version/filesystem; exact actions;
expected/actual result; system recognition; in-game progress loaded; safety archive/journal;
rollback result; evidence/log redaction. Do not attach real saves, tokens, keys or signed URLs.

## Phase A: safe service and inventory

- [ ] **NOT RUN**: load ELF, observe version/UI at 8083, pairing and protection, restart persistence.
- [ ] **NOT RUN**: conflict with another application's web port; clean exit, no invisible worker.
- [ ] **NOT RUN**: simultaneous duplicate ELF, changed version/port; second exits, first continues.
- [ ] **NOT RUN**: duplicate launch during backup and restore; no first-process cancellation.
- [ ] **NOT RUN**: kill/crash/relaunch releases kernel lock; stale lock file is harmless.
- [ ] **NOT RUN**: list two disposable users, offline profile and saves of an uninstalled game.
- [ ] **NOT RUN**: permissions/capability failures are explicit and do not silently elevate or guess ABI.

## Phase B: snapshots and representations (disposable fixtures first)

- [ ] **NOT RUN**: exact original container + all required related metadata; stable/game-active exclusion.
- [ ] **NOT RUN**: native decrypt with protected/physical metadata and geometry needed for recreation.
- [ ] **NOT RUN**: both representations are one stable logical version; interrupt/change source between them.
- [ ] **NOT RUN**: large saves, low disk/quota, USB removal, reconnect and different drive at same mount path.
- [ ] **NOT RUN**: archive SHA/file verification, bad password/tamper/truncation, portable decryption.
- [ ] **NOT RUN**: KDF/CPU/RAM measurements, target TLS/FTPS/SMB signing/encryption and CA behavior.

## Phase C: two or more local profiles on this one console

For each original/decrypted representation, test existing and missing slots under the original
profile, then a second disposable profile. Record explicit consent and the real native path selected.

- [ ] **NOT RUN**: restore existing slot after verified safety container/registration backup.
- [ ] **NOT RUN**: create/register missing slot, including after game removal/reinstallation.
- [ ] **NOT RUN**: Resign ownership including protected metadata; do not edit only Account ID.
- [ ] **NOT RUN**: PFS rebuild and encrypted-container recreation with validated geometry.
- [ ] **NOT RUN**: system recognizes target save; launch game and load the exact expected progress.
- [ ] **NOT RUN**: transfer to another local user and offline/no-PSN profile when technically supported.
- [ ] **NOT RUN**: deny operation while game active or launched at a critical phase; no forced game close.
- [ ] **NOT RUN**: fault injection in every native transaction phase; original consistency/rollback.
- [ ] **NOT RUN**: crash/restart at each phase; refuse new conflicts while recovery is unresolved.
- [ ] **NOT RUN**: legal synthetic/anonymous Garlic formats, PS4 refusal, missing sidecar refusal.

## Phase D: autonomous/offline-catalog recovery

- [ ] **NOT RUN**: copy while browser closed, startup catch-up and interval scheduling.
- [ ] **NOT RUN**: game-close detection and 15-second delay plus independently confirmed stability.
- [ ] **NOT RUN**: suspend/resume/rest mode, clock jump, disconnect, pending queue across reboot.
- [ ] **NOT RUN**: several instances of each storage type, one unavailable while others succeed.
- [ ] **NOT RUN**: real FTP/explicit+implicit FTPS, Windows SMB, NAS/Samba, WebDAV HTTPS and Yandex account.
- [ ] **NOT RUN**: Local/USB versions/pin/rotation; no automatic completed network archive deletion.
- [ ] **NOT RUN**: remove only application config/index/cache/staging in a backed-up **test installation**,
  reconnect external storage and recover a save without any old local state. Keep source console intact.
- [ ] **NOT RUN**: native notifications, safe diagnostic logs, protected settings export/import,
  update download/checksum/ELF verification and manual loader rollback.

## External hardware category: two physical consoles

Separate volunteers may test PS5-to-PS5 transfer with the same PSN (different local IDs), another
PSN and an offline profile; each original/decrypted format, existing/missing slot and absence of
the old application/console. Both consoles must use disposable backed-up saves. Actual game load
on the destination is required. **All NOT RUN / experimental.** A one-console multi-profile test
does not close these items and the absence of a second console does not block alpha CI builds.

Use the hardware-report Issue template. Attach redacted evidence and exact reproducible steps.
Update hardware-acceptance.json only with real version-specific proof; do not set booleans merely
to allow a stable tag through the release gate.
