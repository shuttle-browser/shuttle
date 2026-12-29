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

The startup group metadata guard is a separate prerequisite, reproduced on
unmodified main. Restoration also
skips groups removed by identity pruning.

Test: `node scripts/test-agent-restore.mjs <Shuttle.app | binary>` (headless): a deleted and a throwaway agent's tab
don't come back from the history; after a restart an agent's tab is the agent's again and loads with its cookies, the
user's tab with the user's. The larger original (window restore, split tabs, generations, pruning unit test) was removed
on 2026-12-29 and is in git: worth running again after a change to this code.
