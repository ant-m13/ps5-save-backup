# Third-party notices and distribution

The application's own code is GPL-3.0-or-later, copyright 2026 PS5 SaveBackup contributors.
The combined payload links GPLv3+ components from PS5 Payload SDK. A permissive license for
that combined ELF would not satisfy the SDK's stated terms. The project is independent,
not a fork, and does not contain code copied from either unlicensed Garlic reference.

| Component | Pinned version | License / source |
|---|---|---|
| PS5 Payload SDK CRT/libc | 0.50 | GPL-3.0-or-later; FreeBSD headers have per-file BSD notices. See SDK source LICENSE and headers. |
| PacBrew recipes | 0.41.1 | GPLv3; each actual library has its own license. |
| libarchive | 3.8.11 | BSD licenses and per-file notices in COPYING. |
| libxml2 | 2.15.4 | MIT, source Copyright file. |
| libsmb2 | source tag 6.2 | Core library LGPL-2.1-or-later; COPYING and LICENCE-LGPL-2.1.txt in the pinned source are authoritative. |
| OpenSSL | 3.5.2 | Apache-2.0. |
| curl | 8.18.0 | curl license. |
| SQLite | 3.46.1 | Public domain dedication / SQLite source notices. |
| json-c | 0.19 | MIT. |
| libiconv | 1.17 | Library LGPL-2.1-or-later; utilities have separate GPL terms. |
| libpsl | 0.21.5 | MIT; public suffix data carries its own notices. |
| zlib | 1.3.2 | zlib license. |
| zstd | 1.5.6 | BSD-3-Clause option selected for the library. |
| xz/liblzma | 5.4.6 | Per-file public-domain/BSD/LGPL source notices. |
| bzip2 | 1.0.8 | bzip2 license. |
| Mozilla CA roots packaged by PacBrew curl | pinned bundle SHA in dependencies.lock.json | Mozilla certificate-data/MPL-2.0 notices in the bundle; not a promise to trust every root indefinitely. |
| Playwright (development only) | 1.65.1 | Apache-2.0; npm integrity pinned in package-lock.json. Browser distributions have their own notices. |

Static-library source availability is a release prerequisite. `scripts/license_bundle.py`
downloads SHA-256-pinned corresponding source archives for linked components and packages
them with the application and build scripts. This includes LGPL sources and the scripts
needed to rebuild the libraries, modify the application and relink the payload. The owner
may replace the libraries and rebuild using the documented SDK paths and Makefile.
No restriction on reverse engineering for debugging modifications is imposed by this project.
Do not distribute the ELF without its corresponding-source archive and these notices.

Build recipe archives retain all upstream notices and local recipe changes. The current
parser overlays are built from unchanged upstream source; their build options are in
scripts/build_parsers.py. A source bundle is not merely a link to a potentially disappearing
repository. Release creation fails if a required archive is missing or its hash differs.

Research/design references are not redistributed dependencies. Impeccable (Apache-2.0),
Taste (MIT) and UI UX Pro Max (MIT) informed manual design review; no scripts, fonts,
assets or runtime code from those references are included. Sony/PlayStation/PS5 names
describe compatibility targets and do not imply endorsement.
