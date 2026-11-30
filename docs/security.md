# Security model and current limits

## Data safety

The primary safety boundary is an explicit native capability gate. No PFS, protected metadata,
account mapping or system registration write is performed by this alpha. The host fixture backend
is compiled only on the host path, requires `--fixture --source`, stamps synthetic archives and
rejects non-synthetic archives for restore. The PS5 binary has no flag to activate it.

Kernel single-instance exclusion precedes all state access. The lock remains open until operations,
HTTP and SQLite close. The file is never deleted. Linux simultaneous/restart cases are covered;
PS5 locking still needs physical proof. No loader takeover, first-process termination, system
autostart modification, forced game close or automatic restore/update execution exists.

Backup publication checks a stable file inventory and source content twice, verifies ZIP contents,
reads destination bytes back, publishes a completion marker and only then indexes. Missing markers
are unavailable for restore. Partial results retain staging. Known successful names are never
intentionally overwritten; unknown final content with the same ID fails reconciliation.
FTP cannot guarantee a conditional atomic rename, so unique unpredictable names and markers
are its publication boundary. An adversarial server can delete/alter its own storage; integrity
checks detect changes but do not make it trusted or supply authenticity signatures.

Restore input is fully staged/validated before a target change. Fixture replacement requires a
verified safety archive, journal and separate preparation. Original directories/safety data are kept.
Interrupted journals are reconciled before operations; ambiguity blocks conflicting work. Native
PFS/registration rollback is a separate outstanding implementation, not this directory protocol.

## Untrusted input

JSON: bounded bytes/depth/node count, strict syntax, UTF-8 validation/normalization, duplicate key,
NUL and non-finite number rejection. Configuration validates identifiers/ranges and exclusion lists.
ZIP: standard libarchive parser, regular files only, no absolute/traversal/drive paths, encoded
separator ambiguity, links, case duplicates, extra/missing entries or oversized manifests/files.
Each actual decompressed byte is counted/hashed; declared size, CRC/library errors and SHA-256
must agree. Extraction uses O_NOFOLLOW/openat beneath a private root with exclusive file creation.
The central-directory/truncation and malformed/path cases are tested with synthetic fixtures.
Near-64-GiB, full fuzz coverage and PS5 memory-pressure behavior remain pending.

WebDAV XML rejects DTD/ENTITY declarations, uses a bounded body and NONET parser, never enables
entity substitution, validates returned names/root paths and ignores out-of-root responses.
Current libarchive/libxml2 security releases are rebuilt over the older packaged parsers.

## Web/API

Before first setup, sensitive APIs require a random pairing secret delivered via local console.
The wizard requires one tested enabled destination and explicit protection choice. Passwords use
PBKDF2-HMAC-SHA256 (600000) with random salt. Session tokens are cryptographically random,
HttpOnly/SameSite=Strict, eight-hour lifetime, and logout invalidates them. Failed attempts delay
subsequent logins. PIN-specific mode is not implemented; passwords need at least eight bytes.

All mutations require same Origin and a session CSRF token, including no-password mode. Host is
matched to the actual listener destination IP or an explicitly configured name; arbitrary DNS
Host names are rejected. No permissive CORS, state-changing GET or frame embedding. Strict CSP
permits only same-origin scripts/styles/API; rendering uses textContent and native controls.
Headers/body/timeouts are bounded. The small HTTP control server serializes incoming requests;
broader connection/rate DoS controls are a remaining limitation. HTTPS server mode is unavailable.
Plain LAN HTTP provides no confidentiality, even with a password. Do not expose it to untrusted LAN/WAN.

## Credentials and transport

Configuration/state files use private permissions; this does not protect against root, an exploited
console, a malicious loader or direct filesystem access. Settings/ordinary export redact password,
OAuth and archive-password values and password hashes. No secrets are put in URL parameters,
browser storage or normal event logs. Diagnostic events contain fixed codes and generated IDs.
Loader-local pairing output is intentionally sensitive bootstrap data and should not be shared.

TLS/hostname verification is mandatory; no convenient bypass is implemented. The ELF embeds a
pinned CA bundle, and per-connection custom CA bundle paths are supported. Certificate rotation
requires updating the pinned bundle/rebuilding or supplying the intended custom trust roots.
FTPS uses CURLUSESSL_ALL and never falls back to plaintext FTP. Passive FTP ignores server-selected
data IP. SMB uses explicit NTLMSSP, mandatory signing and required encryption when selected;
SMB1/guest are unavailable. Windows/NAS compatibility is not yet physically accepted.

DAV redirects are not followed. Yandex OAuth is used only on API/operation requests; temporary
transfer links are validated HTTPS Yandex origins and receive no OAuth header. Their redirects
are rejected. Signed URLs/credentials are never logged. REST fixtures verify token isolation;
real account behavior/rate limits/expired-token recovery still need expanded acceptance.

## Archive encryption and updates

The documented chunked AES-256-GCM envelope authenticates header, frame order, sizes and final
frame. Wrong password, altered/truncated ciphertext or trailing bytes fail before restore. PBKDF2
cost is not yet benchmarked on PS5; it is fixed in v1 to prevent unbounded malicious KDF work.
Staging plaintext is private and removed after successful final delivery; interrupted/safety data
may remain and must be treated as sensitive. Archive passwords are portable and unrecoverable
if lost. Native save encryption is a different capability.

Updates are fetched only from the fixed official repository and an HTTPS redirect origin allowlist,
checked against its checksum asset and an AMD64 ELF64 header, staged under updates, then left for
manual loader execution. Neither a published SHA file nor TLS is an independent release signature.
Release signing/trusted-key distribution is pending. No installation/execute endpoint exists.

## Dependency/release boundary

Download hashes and Action commits are pinned, permissions read-only except the final release
publisher. PR code does not receive secrets/write tokens. Test accounts/servers are synthetic and
isolated. CI artifacts expire after three days. A stable tag is blocked without version-specific
hardware acceptance. Full corresponding source is required alongside statically linked binary
releases; see THIRD_PARTY_NOTICES.md. No source from unlicensed references is redistributed.

## Protected settings

Only an authenticated same-origin CSRF-protected POST can export storage secrets inside the
password-encrypted settings envelope. Plain export and settings API remain redacted. The typed
payload is authenticated before preview; confirmation is separate. Local interface protection and
console identity are preserved, imported network connections are disabled/untested and automation
is paused. Temporary transfer plaintext/ciphertext is removed on all normal success/error paths;
a process crash may leave private staging files. The exported file and its password are sensitive.
HTTP transport itself remains unencrypted, including the export/import password in the request.
