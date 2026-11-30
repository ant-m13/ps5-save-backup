# Compatibility matrix

No physical PS5 has been accessed during this implementation. **Every hardware row is NOT RUN.**
The SDK's supported loaders/firmwares are not automatically this application's verified matrix.

| Environment / capability | Source/theory | Built | Executed / verified |
|---|---|---|---|
| Linux x86_64 / Ubuntu WSL | POSIX host | yes | unit, service, protocol and UI tests with synthetic data |
| PS5 Payload SDK 0.50 / PacBrew 0.41.1 | community SDK | ELF64 AMD64 | NOT RUN on console |
| PS5 / PS5 Slim / PS5 Pro | no model-specific addresses used | same payload target | each model NOT RUN |
| Firmware versions / ELF loaders | SDK loader compatibility references | cross-compilation only | no firmware/loader combination accepted yet |
| PS5 fcntl single-instance exclusion | exported POSIX API compiled | yes | two actual ELF launches NOT RUN |
| Read-only PS5 save inventory | observed savedata_prospero layout | yes | actual users/uninstalled-game saves NOT RUN |
| Original native snapshot | mandatory metadata set/safety unresolved | capability disabled | NOT RUN |
| Native decryption / encryption / PFS rebuild | community source research | capability disabled | NOT RUN |
| Registration / native restore / Resign | transactional order unresolved | capability disabled | NOT RUN |
| Same-console other profile | host fixture copy only | host tests | PS5 in-game NOT RUN |
| Same PSN on another console | experimental target | unavailable | external hardware NOT RUN |
| Other PSN / local offline profile | experimental target | unavailable | NOT RUN |
| Deleted game / absent native slot | read-only discovery independent of installed game list | restore disabled | NOT RUN |
| Suspend/resume / rest mode | must re-evaluate native safety | unavailable | NOT RUN |
| Local / USB | real host filesystem; USB volume marker | host/PS5 | host Local + USB replacement simulation; PS5 NOT RUN |
| FTP / explicit FTPS | curl target protocol metadata | host/PS5 | fixture results in test report; real PS5/server NOT RUN |
| SMB2/3 signing and required SMB3 encryption | libsmb2 6.2 APIs | host/PS5 | Linux Samba synthetic share; Windows/NAS/PS5 NOT RUN |
| WebDAV HTTPS | curl + bounded XML parser | host/PS5 | synthetic HTTPS DAV; Nextcloud/ownCloud/NAS/PS5 NOT RUN |
| Yandex REST | official protocol + independent client | host/PS5 | synthetic HTTPS REST/temporary URL/async move; real account NOT RUN |
| Archive verification / GCM | libarchive + OpenSSL | host/PS5 | Linux fixtures; console timing/large-file behavior NOT RUN |

The interface disables unsupported native actions and displays their reason. A successful copy
of an ELF file, successful compile, ZIP verification or successful directory fixture restore must
never be reported as a save accepted by Sony's system or loaded by a game.

The one-console acceptance plan uses two or more disposable local profiles without formatting
the console or deleting primary profiles. Cross-console transfer has a separate external category;
one-console profile transfer does not prove two-console compatibility. The stable release gate
requires mandatory physical acceptance, while two-console support remains explicitly experimental
until independent external evidence exists.
