# Restoring agent tabs

Closed tabs, groups and windows retain stable agent ownership in Chromium's
existing per-tab session metadata. Eligible full-session startup entries use
the same validation and partition selection.

- Save the agent ID and its non-null creation generation, independently of group
  names and colors. Deleted, recreated, throwaway and ambiguous legacy entries
  are rejected before creating a window or starting a request.
- Explicitly mark new ordinary history so ordinary grouped tabs remain
  eligible. Legacy grouped history without an ownership marker is ambiguous
  and is refused; legacy ungrouped ordinary history remains eligible. Popup
  windows without an ownership marker are refused too: 160.0.0 saved agent
  popups that way, so ordinary popups are lost once after the update. A popup
  closed as a single tab was saved without its window and cannot be told apart.
  Neither can an agent tab that 160.0.0 saved in an app window.
- Create restored contents in the validated fixed storage partition. Capture
  and restore sessionStorage in that partition's namespace. The first request
  uses the agent's existing cookies.
- Give every restored agent tab a fresh browser-owned session before navigation.
  Historical sessions, newer sessions of the same identity and their existing
  CDP controllers do not gain the restored target. That session closes with its
  last tab; sessions opened over MCP stay open.
- Pinning an agent tab hands it to the user, as before. Agent tabs are restored
  unpinned: Chromium also saves pinned tabs as plain URLs without an owner.
- Wait for asynchronous registry startup cleanup before full-session restore,
  native reopen and extension `sessions.restore` proceed. Revalidate on resume.
  Direct synchronous helper calls made before readiness leave history intact.
- Keep Chromium's lazy renderer initialization and loading scheduler. Viewport
  emulation, sound preferences and old CDP connections are outside this change.
- Filter rejected entries before choosing an active tab or creating a restore
  window. Keep a surviving split half as a standalone tab, and do not rebuild a
  split whose tabs have different owners. Current agent group
  visuals take precedence over historical visuals.

The startup group metadata guard is a separate prerequisite, reproduced with
`scripts/test-grouped-session-restart.mjs` on unmodified main. Restoration also
skips groups removed by identity pruning.

Run from `tools/shuttle/` after a synchronized build:

```sh
python3 scripts/test-agent-restore-pruning.py /path/to/src/out/Build
node scripts/test-agent-restore.mjs /path/to/candidate
node scripts/test-agent-restore.mjs /path/to/candidate --native
```

The browser fixture owns its profile, debugging port, neutral extension and
loopback server. It covers last-tab and whole-window restore, first-request
cookies, same-process and restart sessionStorage, live throwaway refusal,
deleted/recreated identities, null/missing generations, ordinary grouped
history, current name/color, fresh leases while older controllers remain
alive, restored sessions closing with their last tab, pinned agent tabs across a
restart without session restore, and startup cleanup before a restored request. Rejected entries must
send no request. Failure profiles and synthetic request evidence are retained.

The standalone test exercises the production container-pruning header, including
partial/empty splits and nested group requests. It uses the build's compiler,
flags and Chromium allocation-token fallbacks. Chromium's normal unit/browser
test targets are pruned in Shuttle. Repeat the linked-browser fixtures on Linux
and macOS; syntax checks alone do not establish runtime behavior.
