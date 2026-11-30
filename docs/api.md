# HTTP API v1

Same-origin JSON, `/api/v1/`. GET only reads. All state-changing endpoints require `Origin` exactly
matching `http://Host` and `X-CSRF-Token` from an authenticated session, including explicitly
unprotected mode. No CORS policy opens the API to other sites. Max request body: 1 MiB, headers:
8 KiB; duplicate Content-Length, Transfer-Encoding, trailing/pipelined bytes and invalid JSON fail.

## Authentication

`GET /auth` is the only unauthenticated API status: pairing/password required and authenticated
boolean. `POST /auth/login` accepts `{pairing_key}` during initial setup, `{password}` when protected,
or `{}` in explicitly selected no-password mode. It returns `{csrf}` and an HttpOnly, SameSite=Strict,
Path=/ cookie with an eight-hour lifetime. The first-pair key is shown only in the local loader console
and changes on restart. Failed attempts use bounded delays. HTTP cookies cannot honestly be marked
Secure on plain HTTP; the UI warns about transport confidentiality. Only one active UI session is
currently supported. `POST /auth/logout` expires the token/cookie.

## Read endpoints

| Endpoint | Result |
|---|---|
| `/status` | service/version/setup/port/fixture state and capabilities |
| `/capabilities` | independently gated native abilities; false has a reason |
| `/settings` | configuration with secrets removed and has-secret flags |
| `/games` | PS5-only local inventory `{user,title,slot,size}`; no game contents |
| `/jobs` | latest 200 operation states/progress/errors/results, never raw requests |
| `/backups` | latest 1000 indexed representation rows with manifests, digest and pin |
| `/export` | ordinary settings JSON without secrets/device identity; automation disabled |
| `/logs` | diagnostic route explanation; actual fixed-code events go to loader stderr |

## State changes

| Method / endpoint | Request / behavior |
|---|---|
| `PUT /settings` | `ui_style` (`gaming`/`simple`), language/theme and other whitelisted preferences, interval, representation, history, exclusions and limits; atomic persistence |
| `POST /storage` | named connection; omit ID to add another of the same type, provide ID to edit. Omitted secrets retain old values; a supplied empty string explicitly clears one. Changing provider type does not carry credentials across protocols. |
| `POST /storage/test` | `{provider}` -> 202 job ID. Real write/read-back/remove-temporary test. Only server-confirmed results set `tested`. |
| `POST /setup` | `{auth:"password",password}` or explicit `{auth:"none"}`. Requires a tested enabled destination. |
| `POST /backup` | `{mode:"changed"|"all"|"selected", users?:[],titles?:[],slots?:[],selections?:[{user,title}],providers?:[],representation?:"encrypted"|"decrypted"|"both"}` -> 202 job ID. Legacy empty/omitted identifier arrays mean all. If supplied, `selections` must contain 1–512 exact user/title pairs; an empty pair array is rejected. It intersects with the legacy filters and prevents cross-user expansion of shared Title IDs. Native snapshots return a capability error until accepted. |
| `POST /verify` | optional `{id,provider}` -> full archive-byte hash check job |
| `POST /reindex` | optional `{providers:[]}` -> paginated storage catalog reconstruction and archive validation |
| `POST /pin` | `{id,provider,pinned:boolean}` -> append/read-back durable pin event job |
| `POST /jobs/action` | `{id,action:"cancel"|"retry"}`; only supported state transitions |
| `POST /restore/plan` | capability/confirmation/safety requirements without native writes; detailed native planning pending |
| `POST /restore` | `{id,provider,representation,target_user,confirm:true,confirm_rebind?:true}` -> job, fixture only; PS5 returns native_restore_unverified |
| `POST /export/protected` | `{password}` -> encrypted settings JSON envelope, including storage secrets; excludes interface password and console identity. |
| `POST /import/preview` | `{config: exportedJSON}` or `{protected: envelope,password}` -> expiring preview token and sanitized proposed settings. Keeps local identity/protection, removes Local/USB paths, strips secrets for plain imports, retains storage secrets for authenticated protected imports, and disables connections/automation. |
| `POST /import/confirm` | `{token,confirm:true}` applies exactly the reviewed in-memory proposal atomically; five-minute expiry |
| `POST /updates/check` | `{}` -> background official stable-release check |
| `POST /updates/download` | `{check_job}` -> background download from that successful check, HTTPS allowlist + SHA-256 + ELF64 AMD64 validation; never launch |

The storage schema supports `type`, `name`, `enabled`, `representation`, `history`, and type-specific
`path`, `url`, `host`, `share`, `folder`, `username`, `password`, `domain`, `token`, `dialect`, `encryption`,
`custom_ca`. Internal USB volume IDs are bound by the service. IDs are random and not display names.
Maximum 256 connections, 512 inventory slots and 64 active queued jobs. Secrets are never included
in settings/status responses. Storage endpoints do not permit arbitrary browsing of console files.

Successes are 200 or asynchronous 202. Errors are JSON `{error:stable_code}` with non-2xx status;
UI maps codes to RU/EN. Authentication 401, CSRF/Host/Origin 403, malformed parsing 400, login
throttle 429. Some validation/conflict errors currently share 400; finer 409/422 classification is pending.
GET `/users`, SSE and public game images are not implemented; inventory user IDs populate selection.
