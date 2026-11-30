# PS5 SaveBackup

[Русский](README.ru.md) · [Implementation status](docs/roadmap.md) · [Hardware testing](docs/hardware-testing.md)

An independent C11 backup service with an embedded, offline RU/EN web interface.
The PS5 payload builds as **`ps5-save-backup.elf`**. Default web port: **8083**.

**Development alpha. Native PS5 backup, decryption, PFS reconstruction, Resign and
installation are not hardware verified and are disabled. This release must not be used
as the only protection for real game progress.** The actual archive, storage, queue and
fixture-restore engines run and are tested on Linux. Linux fixture tests are not PS5
restore compatibility claims. No PS4 support, account management or automatic restore.

The browser controls the service; it never moves game data between storage services.
There are exactly three sections: Backup, Restore and Settings. Assets, translations and
the CA trust bundle are embedded in one ELF. No CDN, analytics or external browser calls.

## Current behavior

- Kernel instance lock before configuration/SQLite/HTTP; a second launch exits without
  taking over or stopping the first. The lock file is never unlinked. Linux behavior is
  tested; PS5 fcntl exclusivity still needs two actual loader launches.
- Persistent, atomic private configuration; salted PBKDF2 password, pairing key for first
  access, expiring session, CSRF, Host/Origin validation and strict CSP. HTTP does not
  encrypt passwords or traffic: use a trusted LAN. Never forward this port publicly.
- Streaming ZIP/ZIP64, per-file SHA-256, versioned self-contained manifest, two representations
  sharing one backup ID. In the fixture platform these are explicitly synthetic copies;
  they do not perform PS5 cryptography.
- Multiple Local, USB, FTP/FTPS, SMB2/3, HTTPS WebDAV and Yandex REST instances. Upload,
  download, list, directory creation, publication and full read-back. SMB signing is required;
  required SMB3 encryption is optional and is never silently downgraded. Guest is disabled.
- Optional chunked AES-256-GCM archive encryption, portable password-based recovery.
  Losing that password prevents decryption. Plain FTP exposes credentials and game data.
- Durable operation queue with per-destination immutable plans, partial results, cancel/retry,
  bounded retry backoff, startup/interval scheduling and manual pause. A closed browser
  does not stop the service. Game-close detection and rest-mode behavior are unverified.
- Storage catalog reconstruction after loss of the application index; verified archives
  remain the source of truth. Pin events persist alongside archives. Network archive history
  is never automatically deleted. Local/USB rotation is conservative and ownership checked.
- Native restore fails closed. The host fixture implementation creates a verified safety
  archive, journals phases, prepares separately and preserves prior data for recovery.

See the roadmap for remaining requirements, including Garlic import, native portability,
richer scheduling and hardware acceptance.

## Load on PS5

Use an already compatible, owner-controlled ELF loader (SDK reference: `ps5-payload-dev/elfldr`).
Load the ELF as documented by that loader. No system autostart files are changed. With a loader
accepting payloads on 9021, a typical manual command is:

```sh
nc PS5_IP 9021 < build/ps5-save-backup.elf
```

Open `http://PS5_IP:8083/`. The initial pairing key is printed to the loader's local diagnostic
output. Access to that output is required for first-time pairing. The wizard selects a storage
connection, performs an actual write/read-back/delete-temporary probe, and requires an explicit
password/no-password choice. It does not enable automatic operations before setup succeeds.

Persistent state is under `/data/ps5-save-backup/` and survives ELF replacement. If port 8083 is
occupied, the process exits with `http_port_conflict`; load with `--port 8084` if the loader
supports arguments, or change `port` in `config.json` while stopped. Stored port changes apply
after a manual restart. DNS names must be explicitly permitted with `--host name:port`; otherwise
the HTTP service accepts the actual destination IP (and localhost on loopback) only.

After full power-off the ELF must be launched again. Loader-specific launch lists may be used
only according to the loader's documentation. Suspend/resume and rest mode are **NOT RUN**.

## Storage setup

- **Local:** choose an application-owned directory, normally `/data/ps5-save-backup/backups`.
  System, source and state/staging directories are rejected. Completed archives have a separate
  commit marker; uncommitted files cannot enter the restore catalog.
- **USB:** choose an existing directory on a mounted volume. The application binds a random
  volume marker; replacing a drive at the same mount path fails the identity check. No formatting
  is performed. exFAT publication uses an exclusive final file plus verified commit marker when
  hard-link publication is unavailable. Actual PS5 USB behavior is NOT RUN.
- **FTP/FTPS:** use `ftp://host:port/root/`; FTPS explicit TLS uses the FTPS provider with an
  `ftp://` endpoint, implicit TLS uses `ftps://`. FTPS always requires TLS. FTP uses passive mode,
  ignores a server-supplied passive data IP and supports MLSD listings. Servers without MLSD are
  not currently supported. Non-atomic FTP rename relies on unique IDs and commit markers.
- **SMB:** host (optionally `host:port`), share, folder, username/password and optional domain.
  Windows/NAS must offer SMB2/3 with signing. Do not enable SMB1 or weaken server security.
  Enable required encryption when desired. Linux Samba is tested; Windows and NAS hardware
  interoperability still needs testing. Library read-back computes SHA-256 without server hash support.
- **WebDAV:** HTTPS endpoint, user/app password or bearer token via API, optional custom CA
  bundle path. Depth-1 PROPFIND, MKCOL, PUT, GET and MOVE with `Overwrite: F` are used. HTTP
  redirects are rejected, preserving credentials. HTTPS-only is an intentional alpha restriction.
- **Yandex Disk REST:** manually supply an OAuth token with the required Disk resource read/write
  permissions for the selected folder. Tokens are separate from WebDAV passwords. No private OAuth
  client secret is embedded. Re-enter an expired/revoked token; automatic refresh is unavailable.
  Temporary transfer URLs receive no OAuth header. Async moves are polled. The real cloud account
  has not been tested; an HTTPS REST fixture covers the flow.

Secrets stay on the service filesystem (mode 0600), never in browser URLs or settings responses.
A custom CA bundle must contain the intended trusted roots. There is no TLS verification bypass.
To update the embedded public roots, update the pinned dependency/CA hashes and rebuild.

## Build and test on Linux / WSL

```sh
sudo apt-get update
sudo apt-get install -y clang lld clang-format make cmake pkg-config curl python3 python3-venv \
  libjson-c-dev libsqlite3-dev libssl-dev libcurl4-openssl-dev libarchive-dev libxml2-dev \
  samba python3-pyftpdlib
python3 scripts/bootstrap.py --host-smb
python3 scripts/build_parsers.py
make test CC=clang
sudo make network-test CC=clang     # isolated Samba passdb/config, synthetic accounts only
make sanitize CC=clang
npm ci --ignore-scripts
npx playwright install --with-deps chromium
npm test
python3 scripts/bootstrap.py
python3 scripts/build_parsers.py --sdk "$PWD/.deps/opt/ps5-payload-sdk"
make ps5 SDK="$PWD/.deps/opt/ps5-payload-sdk" \
  CA="$PWD/.deps/opt/ps5-payload-sdk/target/user/homebrew/etc/ca-bundle.crt"
```

SDK 0.50 and PacBrew 0.41.1 downloads are SHA-256 checked. The archive/XML parsers are rebuilt
from pinned current security releases rather than the older bundled copies. Node/Playwright are
development dependencies only. `python3 scripts/preview.py` runs the real host service on 18083
with disposable synthetic data. `make clean` removes generated build outputs.

## CI and releases

GitHub Actions builds the host service, runs unit/integration/security/Playwright checks, builds
the PS5 ELF and checks ELF64 AMD64 headers. Artifacts expire after **3 days**. The separate tagged
release workflow validates `VERSION`, reruns CI, and publishes ELF, SHA256SUMS and corresponding
source archives. Tags are created/pushed only with the owner's explicit agreement. A stable tag
is rejected unless `docs/hardware-acceptance.json` records that version's required physical tests.
Alpha/beta builds do not claim native restore support. Checksums detect corruption; they do not
constitute an independent release signature. No update is ever installed or launched automatically.

## Troubleshooting and recovery

See [API](docs/api.md), [security](docs/security.md), [format](docs/backup-format.md) and
[compatibility](docs/compatibility.md). Preserve the complete storage directory, commit markers,
pin events and any archive password. A new installation has a new random device ID. Add the old
storage and read its catalog; no old SQLite database is required. A compatible native adapter is
still required to restore on PS5. Do not delete the only copy of staging/safety data when a task fails.

The service logs fixed event/error codes and generated task IDs to the loader console. If a restore
transaction is ambiguous after a crash, conflicting operations are blocked and original data is
preserved. Configuration corruption is a startup error, not a request to silently reset defaults.

## License

GPL-3.0-or-later; see [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
No Garlic SaveMgr source was copied. The SDK's GPL components determine the combined payload's
license. Release distribution must include the corresponding-source bundle generated by the
release workflow, including LGPL library source and rebuilding/relinking instructions.

## Interface and configuration transfer

The default gaming style uses dark flat surfaces, blue accents and first-party SVG icons. A simple
style is selectable in Settings. Both support light/dark/system themes and RU/EN. Compact language
and theme controls are also in the header. Manual backup chooses users first, then their games;
exact user/game pairs prevent the same title on another user from being selected accidentally.
Restore walks through game, version, destination user and explicit review. Missing native abilities
remain unavailable. Names fall back to discovered identifiers when human-readable metadata is absent.

Backup contents default to both the original container/related data and extracted files, with
visible explanations of the space/time tradeoff and native restoration requirements. Additional
archive password encryption is a separate option. Storage settings can override the shared format.

Diagnostics and maintenance includes ordinary redacted export and protected settings export with
storage secrets. Import always previews before confirmation, preserves local device identity and
interface protection, skips foreign Local/USB paths and disables imported connections/automation.
Keep the export password separately. This is distinct from native save transfer.
