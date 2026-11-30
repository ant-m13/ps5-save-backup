# PS5 SaveBackup development

Communicate with the owner in Russian. Use C11, small modules and strict compiler warnings.
Never claim hardware verification from compilation or mocks. Never write native saves until
the native transaction, metadata, game exclusion and rollback have hardware evidence.
No firmware addresses or guessed native structures. Missing capabilities fail closed.
No code from unlicensed references. No secrets or actual saves in Git. No automatic remote
archive deletion. Hold instance.lock before any state access; never unlink the lock.
Keep exactly three UI sections, RU/EN dictionaries, embedded assets and semantic CSS tokens.
Design: quiet instrument panel, linear lists, clear textual status; no gradients or KPI tiles.
Run `make test`, `make sanitize`, `npm ci && npx playwright test`, `make ps5` as appropriate.
Record exact outcomes and remaining requirements in docs/roadmap.md. Never push release tags
or publish stable releases without explicit owner authorization and hardware acceptance.
