# Extension-created tab destinations

A new tab's storage and lease are chosen before its first navigation. The tab
strip consumes the same resolved insertion result instead of inferring another
owner after the request has started.

An explicit extension `openerTabId` supplies its actual identity and exact
session. A newer session of that identity does not replace the opener's lease.
The extension opener remains a tab-strip relationship; no JavaScript frame
opener is fabricated. An explicit opener takes precedence over a focused group
or an index beside another identity. A split partner supplies ownership when
there is no opener; conflicting opener and split identities are refused before
loading.

An index alone never grants an agent session. Ordinary tabs requested inside an
agent group are placed at a group boundary to preserve contiguity. Pinning
changes group eligibility, not the explicit opener's storage or lease. Explicit
user adoption and dragging retain their existing behavior.

Run from `tools/shuttle/` after building:

```sh
node scripts/test-extension-tab-destinations.mjs /path/to/candidate
SHUTTLE_TEST_NATIVE=1 node scripts/test-extension-tab-destinations.mjs /path/to/candidate
```

The fixture owns a disposable browser, profile, extension and loopback server.
It covers group starts, interiors and ends, foreground/background creation,
ordinary and conflicting agent openers, an older session of the same identity,
pinned tabs, split partners and conflicts, clamped/default positions, redirects
and an ordinary control. It checks exact session ownership, cookies on every
request hop, and request counts after navigation and insertion callbacks settle.
Run it against unmodified main to record the failures, then against this branch
on Linux and macOS. Browser-wide CDP is used only to inspect this owned fixture.
