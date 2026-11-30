# Architecture and invariants

## Process lifecycle

`main.c` parses startup arguments, creates only the state directory and opens/holds the kernel
instance lock. Only then does it read configuration, create working directories, open/check/migrate
SQLite, reconcile restore journals, bind HTTP and start the operation worker. Port failure does
not leave a hidden worker. Shutdown stops HTTP, drains/joins the worker, closes SQLite/config and
releases the lock last. SIGKILL leaves the persistent file, but the kernel releases the lock.

Linux uses flock and independently opens/probes the descriptor. PS5 uses fcntl F_SETLK and
explicitly reports that two-process hardware exclusivity has not yet been verified. Real native
save operations are unavailable. There is no PID/port-only instance detection or takeover protocol.

## Boundaries

- `platform`: read-only PS5 save inventory and an explicit host synthetic platform. Native game
  exclusion, snapshots, decryption and installation capabilities are false until validated.
- `archive`: streaming standard ZIP, versioned manifests, path/size/type checks, full SHA-256
  validation; authenticated, chunked OpenSSL encryption is independent of native PS5 formats.
- `storage`: real Local/USB, curl FTP/FTPS/WebDAV/Yandex REST and libsmb2 clients. Adapters do
  transport operations, while backup business logic belongs to core. Network cleanup is limited
  to application temporary/probe keys. Completed network archives have no automatic delete path.
- `core`: snapshot consistency, representation planning, per-provider delivery, independent
  verification, index reconstruction, pin/history policy and journalled fixture restore.
- `database/config`: SQLite FULL sync/DELETE journal, short serialized DB operations under the
  app mutex, private atomic config files and explicit preview/confirm import.
- `scheduler`: one operation worker, bounded persistent queue, retries and monotonic intervals.
- `http`: embedded resources, bounded HTTP/JSON parsing, authentication/CSRF/Host/Origin checks,
  versioned API, immediate job IDs for transfer, verify, catalog and update work.
- `updates`: official fixed repository, HTTPS origin allowlist, staging, SHA-256/ELF64 AMD64
  checks, no running-file replacement and no automatic execution.

## Data model

Device identity is a random installation ID; local user ID and PSN Account ID are separate.
`account_id: null` means unknown, not zero/any-user. Save identity is device + local user +
Title ID + slot. A logical backup has a random 128-bit ID shared by its representations.
Each delivery additionally identifies a provider instance and a destination configuration hash.
The hash includes endpoint, folder and credential identity; changing a destination invalidates
an old pending delivery rather than silently sending an immutable plan elsewhere.

SQLite contains jobs, backups, destinations, pin event state, restore journals and update results.
Job request plans persist each destination/representation's staging file, expected digest and state.
The catalog is a cache. Durable archives, commit markers and pin events support index reconstruction.
Secrets live in the private configuration, not in the returned settings model. Job APIs omit request
payloads. A mutex guards the connection/config and SQLite calls; transfers do not hold that mutex.

## Publication protocol

1. Confirm platform snapshot safety. Hash the stable file set; prepare required representations once.
2. Create a bounded ZIP with a self-contained manifest; verify structure, file inventory and hashes.
3. Re-hash the source and reject changed snapshots. Both requested representations are prepared
   before delivery; an old logical pair is never completed from changed data after restart.
4. Persist the immutable plan before transport. Send to a unique pending object; read back SHA-256.
5. Publish without replacing a known completed name. Local hard-link publication and SMB/DAV
   no-replace rename are supported. exFAT/FTP rely on exclusive/unique names plus commit markers.
6. Read back final content, publish and read back the completion marker, then index the delivery.
7. Retain staging for failures/cancellation/undelivered destinations. Release staging after all
   required deliveries succeed. Apply Local/USB rotation only after new success, after ownership,
   latest-good-version and storage pin checks. Never rotate network/foreign/Garlic archives.

Existing final objects are reconciled by digest; a mismatch fails rather than overwrites. A crash
can leave an uncommitted object or hard-link pair requiring review. Such data is not represented
as a valid restore version. The current alpha does not yet automatically reclaim every orphan.

## State machines

Jobs: `pending -> running -> complete | partial | retry_wait | blocked | failed | cancelled`.
Transient failures have bounded exponential backoff/jitter (maximum six attempts including the
initial attempt); credential/TLS/configuration failures do not retry indefinitely. Partial deliveries
keep completed entries and retry only missing entries. Restart resets interrupted execution to
pending and reconciles actual objects. Cancel is cooperative at operation boundaries; an in-flight
network call has a hard timeout. There is one worker, so save/restore operations cannot overlap
inside the application. This does not prevent an actual PS5 game from launching.

Fixture restore: `validate -> staged -> safety verified -> prepared -> old_moved -> installed ->
complete`, or `rolled_back` / `recovery required`. Journal writes precede filesystem replacement.
The original directory is moved aside and kept. On restart an absent target with a recorded old
directory is rolled back before new work. Ambiguous installed data is preserved and conflicting
operations blocked. Native PFS/registration transactions are deliberately not implemented as
this directory-rename protocol: they need separate validated Sony-side compensation.

## Resource budget and limitations

- One operation worker; SQLite mutex only for short state operations; 64 active queued jobs.
- 64 KiB streaming buffers; max 4096 files per slot, 512 discovered slots, 256 configured providers.
- JSON input / HTTP body 1 MiB, headers 8 KiB, parse depth 24, max 32768 nodes.
- 64 GiB file/save/archive content budget, default staging quota 4096 MiB, disk space preflight.
- Catalog pages 128 entries, bounded depth/scan budget; UI index page currently limited to 1000 rows.
- HTTP is a small serial control server with per-socket timeouts. Inventory enumeration and login
  hashing can briefly occupy it; full transport/update work is queued. HTTP connection-level
  DoS protection and streaming job events are future work.
- The ZIP library supports ZIP64; multi-gigabyte hardware and near-limit tests remain NOT RUN.
- Basic monotonic interval/startup scheduling is present. Daily local-time/DST rules, provider
  schedule overrides and native game-close/suspend handling are still pending.

## ADRs

1. GPLv3+ rather than permissive combined ELF because linked SDK components are GPLv3+.
2. No unlicensed native-module copying and no guessed firmware offsets. Native writes fail closed.
3. Standard ZIP and explicit completion metadata rather than a proprietary game-file container.
4. One worker over a parallel pool for the alpha: simpler native exclusion and bounded resource use.
5. DELETE journal/FULL sync until PS5 WAL behavior is proven.
6. Modern parser overlays rather than trusting all versions shipped in PacBrew.
7. No system autostart modification or automatic update launch. The owner controls the loader.

## UI selection and settings transfer

Manual backup carries nonempty exact `selections:[{user,title}]` pairs. The worker intersects
these with legacy filters; selected games from different users never form a Cartesian product.
The browser chooses users first, then their games (all discovered slots of each selected pair).
Polling preserves the selection, search and focused game controls. Restore is a four-step
flow: game, backup version, existing destination user, explicit review/consent. Native capabilities
still guard execution; browsing the flow does not enable PS5 writes.

`ui_style` is persisted and validated (`gaming` by default or `simple`); new configurations use
the dark theme. Language/theme are available in compact header menus and settings. First-party
SVG symbols, CSS and RU/EN dictionaries are embedded assets with no third-party browser calls.

Protected settings use the existing authenticated chunked envelope around a typed settings JSON,
returned as base64. A config snapshot is taken under the mutex; KDF/encryption runs outside it.
Imports decrypt outside the mutex, then construct a sanitized preview against the current config.
A five-minute token and explicit confirmation are required to apply the proposal. Temporary
plaintext/ciphertext files are private and removed on success/error. No interface password or
remote device identity is imported. Network credentials transfer only through the protected path.

Save file tables are released after preparing each selected slot rather than retained for the
whole 512-slot inventory; per-file buffers and archive streaming remain bounded.
