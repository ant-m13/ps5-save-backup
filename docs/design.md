# Design direction

Reviewed three directions before implementation: console imitation (rejected: brand confusion),
generic cloud dashboard (rejected: hides the actual operation), instrument panel (chosen).
The product is a local appliance: readiness, a primary action, a linear task record and a version
timeline. Exactly three sections. No decorative metrics or charts. System fonts support Cyrillic.

Tokens: neutral graphite/white surfaces, teal action accent, amber caution, red failure;
16 px body, 13 px secondary, 24 px section heading. Spacing 4/8/12/16/24/32; 6 px control radius,
1 px separators. Tabular numerals. No nested cards. Minimum 44 px touch targets, 3 px visible
focus ring, reduced-motion respected. Mobile single column, desktop two functional columns.
Status always includes text. Dialog focus is contained using native dialog. All user content uses
textContent; no external assets. Dangerous actions describe the exact target and remain unavailable
when the native capability is unverified.

References inspected as design literature (not installed, scripts not executed):
Impeccable 89dd7ea1627fa5a68fc528212293fa9e46ee8972 (Apache-2.0; hierarchy, meaningful empty states,
anti-template review); Taste 952435f63acece7d2fcb4b4d3c1786c1c43603e0 (MIT; consistent edges and
plain copy); UI UX Pro Max 968fb3156775cd86f2b2be8652fa25971b9ecacd (MIT; keyboard, contrast,
responsive controls). Marketing heroes, effects and installation hooks are inappropriate here.
Manual application of these principles does not imply execution of their audit commands.

## Recorded review

Initial UI: 23 Playwright tests passed on the actual host service, without API mocks.
20 screenshots cover RU/EN x light/dark x 360/390/768/1280/1440 px (960 px height).
Tests visit all three sections, check document overflow/headings/control labels, keyboard/dialog
Escape, protocol fields, actual backup/verify/settings API calls and third-party browser requests.
Mobile RU dark and desktop EN light screenshots were visually inspected. This is partial manual
review plus independent checks, not a claim of full WCAG compliance or native PS5 validation.

Review fixes: preserve selections across polling; localize dates; disable unsupported native restore;
show the synthetic-mode warning; keep secrets out of screenshots/DOM; large touch controls and
wrapped Russian navigation. Flat semantic pairs are checked at 4.5:1 by scripts/check_contrast.py.
Expanded empty/error/first-pairing/many-connections screenshots and assistive-technology review
remain pending. Impeccable's own detector/critique/audit commands were not installed or executed.

First GitHub Linux run found horizontal overflow in RU at 360 px (both themes), despite the Windows
matrix passing. Narrow navigation spacing/type and minimum widths were corrected; the assertion now
reports the exact section and overflowing elements. The check remains enabled on all viewport sizes.
