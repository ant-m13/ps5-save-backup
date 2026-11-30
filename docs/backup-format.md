# Backup format v1

Managed object key:

```text
PS5SaveBackup/v1/devices/<device_id>/<user_id>/<PPSA-title>/<slot>/
  <backup_id>.encrypted.zip
  <backup_id>.decrypted.zip
  <archive-name>.commit.json
  <backup_id>.pin.<revision>.<event_id>.json
```

Both ZIPs use one logical backup ID and snapshot timestamp. A destination requesting both is
complete only after both are confirmed. A single standalone ZIP contains `manifest.json` as its
first regular entry, followed by exactly the declared `data/<relative-path>` regular files.
Directory entries, links, duplicate/case-colliding names and undeclared entries are rejected.
Stored ZIP compression is the default; libarchive supplies standard ZIP64 structures as needed.

The manifest contains schema/application version, backup/device/user/title/slot identity, UTC
epoch seconds, representation, fingerprint, native profile, fixture flag, file paths/sizes/mtime/
SHA-256 and Account ID if actually available (otherwise null). Native restore metadata will have
a separate validated native-profile schema. `synthetic-v1` is accepted only by the host fixture
restore and cannot be installed on PS5. A ZIP of arbitrary game files is not a native backup.

The commit marker contains schema, completion flag, exact archive key and SHA-256 of the
**final** archive bytes. Unprotected archives additionally expose a manifest for catalog convenience.
It is never trusted without checking actual archive bytes. Encrypted commit markers expose only
the key/identities visible in the path and expected ciphertext digest; the full manifest stays encrypted.
A missing marker means uncommitted, even if an archive looks complete. Markers cannot include the
hash of themselves as proof of authenticity; storage integrity does not imply cryptographic provenance.

Pin/unpin operations append validated event JSON with backup ID, positive revision and pinned state.
Equal revision conflicts conservatively retain a pin. Pin events are not counted as versions.
Local/USB cleanup re-reads them before deletion. Safety archives have separate retention and remain
in private staging; they are never ordinary history candidates.

## Optional encrypted envelope: PS5SBK01

An encrypted payload replaces `.zip` with `.sbe`; after authenticated decryption it is the same ZIP.
All integers in this envelope are big-endian. Header (40 bytes):

| Offset | Length | Value |
|---|---|---|
| 0 | 8 | ASCII `PS5SBK01` |
| 8 | 16 | cryptographically random salt |
| 24 | 8 | random nonce prefix |
| 32 | 4 | KDF iterations, exactly 600000 in v1 |
| 36 | 4 | chunk size, exactly 65536 |

Key: PBKDF2-HMAC-SHA256(password UTF-8 bytes, salt, 600000), 32 bytes. OpenSSL provides the KDF
and AES-256-GCM; no cryptographic primitive is implemented by this application. Hardware KDF
timing is not yet measured, so the cost must be benchmarked during physical acceptance.

Each frame: plaintext length (4), zero-based frame index (4), final flag (1), ciphertext (length),
GCM tag (16). Nonce: header prefix (8) + frame index (4). AAD: entire 40-byte header + entire
9-byte frame header. Data frames have length 1..65536 and final=0. A mandatory final authenticated
empty frame has length=0/final=1. EOF must follow its tag. Duplicate/reordered/missing frames,
unknown header parameters, trailing bytes, truncation and authentication failure are rejected.
The file/index bounds prevent counter wrap. A fresh random salt/prefix is generated per encryption.

Decryption only writes private staging. On any failure that staging output is removed, and no restore
entry point receives unauthenticated data. No password/key is stored in cloud markers. Different
password generations can coexist; supply the appropriate old password to recover older archives.

## Recovery without the old installation

1. Preserve archive, commit and pin objects and any encryption password.
2. Create a fresh application installation (new random device ID); configure the old storage.
3. Run `reindex`; each discovered marker is bounded and validated, archive SHA-256 is read back,
   encrypted content authenticated and ZIP/manifest/file hashes checked before indexing.
4. Unknown encrypted archives need their password. Missing/incomplete representations remain
   unavailable rather than fabricated. No local SQLite cache or serial-number secret is required.
5. Select a compatible native restore backend, source version and explicit target profile; native
   PS5 restoration is unavailable until hardware acceptance. Do not infer compatibility from ZIP validity.

Garlic archives are neither modified nor rotated. Format detection/import and the associated
sidecar conversion are still pending; the current app rejects unsupported manifests instead.

## Protected configuration transfer

Settings export is JSON `{schema:1,format:"PS5SBK01",content:"settings",includes_secrets:true,
payload:"<base64>"}`. Payload uses the same authenticated chunked encryption described above.
Decrypted plaintext has `{kind:"PS5SaveBackupSettings",schema:1,settings:{...}}`; this type is
validated before preview. It is a settings document, not a save archive or native container.

Compact plaintext settings are limited to 512 KiB; encrypted bytes to 700 KiB to leave room for
base64 and the 1 MiB HTTP import envelope. Oversized data fails. Storage passwords/tokens and
archive passwords are included; interface password hash/salt and device identity are excluded.
Ordinary JSON export strips all secrets. Protected import keeps local identity/interface protection,
skips foreign Local/USB paths, creates disabled/untested network connections and pauses automation.
Wrong password, modified/truncated payload or unsupported type fails before settings change.
