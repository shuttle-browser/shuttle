# MCP server and agent model

Shuttle's MCP server runs **inside the browser** (C++, `chrome/browser/shuttle/`, so upstream merges rarely touch it).
MCP manages agents, sessions and tabs and offers page tools; CDP stays the transport underneath and an escape hatch.
Many agents share one Shuttle instance. Smoke tests: `scripts/smoke-agents.mjs`, `smoke-guards.mjs`,
`smoke-browser.mjs`, `smoke-webmcp.mjs`, `smoke-network.mjs`.

## Model

| Term | Meaning | Chromium mechanism |
| --- | --- | --- |
| **Agent** | Identity (id = kebab slug `^[a-z0-9]+(-[a-z0-9]+)*$`, ≤64; name, color, optional avatar) + its own persistent storage (cookies, logins, local storage). Created/updated/deleted over MCP or `chrome://agents`. | One persistent, non-default `StoragePartition` per agent (`StoragePartitionConfig::Create(profile, "shuttle-<id>", "", false)`) inside the single Chrome profile; list persisted in the pref `shuttle.profiles` (partition dirs are hashed and can't be listed back). |
| **Throwaway agent** | `create-agent { throwaway: true, idleMinutes? }`: generated id `tmp-<12 hex>`, name/color as usual, no avatar, no `persistSessionCookies`. Deleted with its tabs and save-text files after `idleMinutes` (1-1440, default 15) without activity (MCP calls, CDP messages, a running call, a person looking at a tab; with no session the clock runs from the last session's end). At most 50 live (`--shuttle-max-throwaway-agents`, 0 = off). `state-save`/`state-load` refused. Shown on `chrome://agents` with a "Temporary" chip; `list-agents` adds `throwaway`, `idleMinutes`, `expiresAt`. | In-memory `StoragePartition` (`StoragePartitionConfig::Create(profile, "shuttle-tmp-<id>", "", true)`), registry entry in memory only: nothing survives a restart. Deletion empties the partition (`ClearData`; Chromium never unloads it). Chromium still writes the partition's GPU shader caches to `Storage/ext/shuttle-tmp-<id>/def/`; they go with the agent and at startup. Ids are never reused in a run (a reused id would find the old in-memory partition). Plan: `plans/THROWAWAY-AGENTS.md`. |
| **Session** | One MCP client working as one agent. | In memory only (agents re-open after a restart; session restore isn't relied on). |
| **Tab** | Leased to exactly one session. | `WebContents` created with `SiteInstance::CreateForFixedStoragePartition`; lease data in `AgentTabLease` (`WebContentsUserData`). |
| **Tab group** | The agent's visible identity: one group per agent (all its sessions' tabs), label = name, color = agent color, avatar on the chip. | Upstream tab groups, user-facing strings renamed to "agent"; C++ `TabGroup` ids unchanged for cheap merges. |

- One Chrome profile only; profile-wide state (content settings, history, downloads, extensions) is shared. Accepted.
- Several sessions may share an agent: shared storage (last writer wins), exclusive tab leases.
- No incognito anywhere, CDP included: `Target.createBrowserContext` fails by design.
- Groups exist only as agents: manual group creation (menus, shortcuts, history "open in group") is a no-op; restored
  tabs come back ungrouped. Renaming/recoloring a group writes back to the agent.
- Tab menu "Hand tab to agent ▸" / dragging a tab into an agent's group = adopt (reopened in the agent's storage,
  leased to its latest session); "Take back from agent" reopens it in the user's storage. Dragging out leaves it
  leased but ungrouped (known gap).
- Startup window: decided by how Shuttle is started, not by who does it. An app launch (macOS Dock, Finder, `open -a`,
  also `open -g`; Linux app menu) and a start with a terminal on stdin (also from a script run there) open
  `chrome://agents`, in place of any startup pages from the settings. Every other start without URLs is windowless until
  the first agent tab or the user creates a window. Automation should pass `--no-startup-window`
  (`open -na Shuttle --args --no-startup-window`) or redirect stdin.
- "+" (clicked or activated from the keyboard; Linux middle-click still pastes a URL) while an agent's tab is shown
  opens a blank tab for that agent (its storage, its latest session or a new one, in its group), on both tab strips;
  Cmd/Ctrl+T, File > New Tab and the menus' "New tab" stay a plain user tab (a personal search shouldn't land in the
  agent's storage or in a tab its session drives). Right-click on "+" lists "New tab in <agent>" (agents with open
  sessions; the rest under "New tab in another agent"). "New tab to the right" / "New tab in group" inside an agent's
  group open an agent tab at that position. Such tabs belong to the session and close with it.

## Activity, keep and cleanup

- `lastActiveAt` (`list-agents`): the latest of the agent's recorded activity and its open sessions' activity. Recorded
  in `shuttle.profiles` when a session opens, at most once a minute while it is in use (the session activity signals,
  see "Session lifetime"), when it closes and at browser shutdown; a crash loses at most a minute. Agents from before
  this was recorded start at the first start of the version that added it. Throwaway agents have their own clock.
- `keep: true` (`create-agent` / `update-agent`, toggle "Keep this agent" on `chrome://agents`): never deleted in bulk.
  `delete-agent` still deletes it. Refused on throwaway agents.
- `delete-agent` wipes the agent's storage partition and its cache dir in the separate cache tree
  (`~/Library/Caches/<product>/<profile>/Storage/ext/shuttle-<id>`, `~/.cache/...` on Linux; fork 88). Until both
  are gone the id is reserved: `create-agent` with it answers "still being deleted: retry in a second". At startup,
  cache dirs of agents that no longer exist are swept; `create-agent` answers "still starting up" until then.
- `delete-idle-agents { olderThanDays, exclude?, ids?, dryRun? }` deletes persistent agents that have no open session,
  aren't kept and were last active at least `olderThanDays` (integer 1-3650) days ago; `exclude` = ids or names with
  `*`/`?` wildcards. Returns `{ agents: [{id, name, lastActiveAt}], deleted, dryRun, skipped? }`.
  - `dryRun: true` only lists. Without it the call lists and deletes in one step (the set is fixed inside the call).
  - `ids` (the list from a dry run) limits the call to those agents: each is checked again and the ones no longer
    eligible (used again, kept, gone) come back in `skipped`. Nothing outside `ids` is deleted. `chrome://agents`
    "Clean up" confirms this way, so the dialog deletes at most what it showed.
  - Every argument is type-checked: a present `dryRun` that isn't a boolean, a non-integer `olderThanDays` or a
    non-string-array `exclude`/`ids` is an error (nothing deleted).

## Resource usage per agent

- Agents are storage partitions, and Chromium never shares a renderer process between storage partitions, so every
  renderer process (main frames, out-of-process iframes, workers) belongs to exactly one agent or to the user's default
  storage: per-agent usage is measured over whole processes, not estimated. Browser, GPU, network, utility processes
  are "Browser (shared)". `AgentUsageService` (`chrome/browser/shuttle/agent_usage.*`) sums the task manager's numbers
  per agent (memory footprint and CPU per process, network per task) every 2 s, only while something subscribes.
- Task Manager: an "Agents" tab with one row per agent plus "You" and "Browser (shared)": memory, CPU, network,
  processes, tabs; "Close sessions" ends an agent's sessions (storage kept).
- `chrome://agents`: memory and CPU on each agent row, sort by Memory / CPU, "Task Manager" opens the Agents tab.
  The page samples while visible (stops ~10 s after it stops asking).
- `list-agents { usage: true }` adds `memoryBytes`, `cpuPercent` (of one core) and `processes` per agent (zeros
  without processes). Waits for a sample with CPU (the second completed task-manager refresh, ~2-3 s, at most 6 s) unless sampling already runs; a metric not measured by then is left out (never reported as 0). Tab counts are per tab (out-of-process iframes don't add).
  Linux: a person starting it (tty/desktop) gets `chrome://agents`; it keeps running windowless while a session is open.

## Endpoint and protocol

- Same port as CDP (9222, or a free port; see `DevToolsActivePort`), path `/mcp`. Hook in
  `content/browser/devtools/devtools_http_handler.cc` → `DevToolsManagerDelegate::HandleMcpRequest` →
  `ChromeDevToolsManagerDelegate` → `shuttle::ShuttleService` (KeyedService on the default profile).
- JSON-RPC 2.0 over POST, plain `application/json` responses; notifications → 202. `initialize` returns an
  `Mcp-Session-Id` (fork 91). A client that sends it back gets its own tool list (page tools, below) and may open an event
  stream (GET, `Accept: text/event-stream`: `notifications/tools/list_changed`, a comment every 25 s; a new stream closes
  the old one). DELETE ends the session. An unknown id → 404: initialize again.
- A client that ignores the id works as before (stateless). GET and DELETE without an id → 405.
- Client sessions end 30 min after the last request without an open stream (5 min if the client only ever sent
  `initialize`); at most 256. They are not agent sessions (`open-session`).
- Requests with an `Origin` not in `--remote-allow-origins` are rejected for every method (web pages can't call `/mcp`);
  the Host check is upstream's `RequestIsSafeToServe`.
- Default: localhost only, no auth (same trust as the CDP port). Network mode (`--shuttle-listen`, `network_access.cc`)
  requires a token for remote clients; plain HTTP.
- Service pieces: `mcp_tools` (tool table + schemas), `mcp_clients` (client sessions, streams, enabled page tools), `profile_registry` (agents ↔ partitions), `session_manager`
  (sessions, groups, leases, capture handles, viewports), `session_cdp_filter`, `page_tools` + `agent_browser_sidecar`,
  `avatar_cache`.

## Agent on another machine

Shuttle runs on the computer with the screen, the agent for example on a server. Two ways:

- **SSH tunnel**, for a server that can't reach the computer (the usual case with a cloud server). Check two
  things first:
  - **Only for a server you trust and don't share.** Requests through the tunnel count as local, so they need no token:
    every user and program on the server can control the browser and use the agents' logins while the tunnel is open.
  - **Not with `GatewayPorts yes`** in the server's sshd settings (the default is `no`; it can be set for single users). It
    opens the port on all interfaces, whatever the command says, so anyone who can reach that port gets the same access.
    Test it with the same user and server as the real tunnel. This forwards to an unused port, not to Shuttle, and closes by
    itself:

    ```bash
    ssh -S none -o ExitOnForwardFailure=yes -R 127.0.0.1:9222:127.0.0.1:1 user@server "ss -ltn | grep :9222"
    ```

    (`ss` is in the package `iproute2`.) It must print one line, with `127.0.0.1:9222`. With `0.0.0.0:9222`, `*:9222` or `[::]:9222`, or if you can't check it,
    don't use the tunnel.

  Then keep this open on the computer that runs Shuttle:

  ```bash
  ssh -N -o ServerAliveInterval=15 -o ExitOnForwardFailure=yes -R 127.0.0.1:9222:127.0.0.1:9222 user@server
  ```

  The agent on the server then uses `http://127.0.0.1:9222/mcp`, as if Shuttle ran there. The CDP URLs from the MCP tools
  work too: they repeat the host and port of the request. Another port on the server is fine
  (`-R 127.0.0.1:9333:…`): use it in the test above too, also after `grep`.
  - "remote port forwarding failed for listen port 9222" after a dropped connection: the server still holds the port for
    the dead one. Wait or end that `sshd` process, then connect again.
- **Network mode** (`--shuttle-listen`, see above: remote clients need the token, traffic is plain HTTP), when the server can
  reach the computer: same LAN, Tailscale, WireGuard.

**Without an MCP client** (an agent that is already running loads new MCP servers only at its next start): every tool can
be called with a plain POST, without `initialize`:

```bash
mcp() {  # mcp <tool> '<arguments as JSON>'
  curl -sS http://127.0.0.1:9222/mcp -H 'Content-Type: application/json' \
    -d "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"$1\",\"arguments\":$2}}"
}
mcp create-agent '{"id":"scout","name":"Scout"}'
mcp open-session '{"agent":"scout"}'                                       # returns sessionId
mcp allocate-tab '{"sessionId":"<sessionId>","url":"https://example.com"}'  # returns targetId
mcp snapshot '{"targetId":"<targetId>"}'
mcp close-session '{"sessionId":"<sessionId>"}'
```

`{"jsonrpc":"2.0","id":1,"method":"tools/list"}` lists all tools with their arguments. A failed tool call is still HTTP 200,
with `"isError":true` in the result.

## Agent tabs

- `allocate-tab`: background tab in the profile's normal window (created if none), in the agent's group.
- **Unthrottled while leased:** the lease holds `IncrementCapturerCount(stay_hidden=false, stay_awake=true)`, so
  background agent tabs report `visible`, run rAF at full rate and don't throttle timers.
- **Never unloaded** (fork 97): the browser doesn't discard agent tabs to free memory, and extensions can't either. They close with their
  session.
- **Viewport:** applied as an emulation override owned by the lease (`Emulation.setDeviceMetricsOverride` through an
  internal DevTools client), so it survives activation and works below Chrome's 500 px window minimum.
- **Opened tabs stay in the partition:** popups, `noopener`/`target=_blank` and Cmd/middle-click tabs from a leased tab
  (upstream leaks the last two to the default partition; patched in `WebContentsImpl::CreateNewWindow` and
  `browser_navigator.cc`). They join the same session and group. CDP-triggered popups need `userGesture: true`.
- **Blank tabs stay in the partition:** a tab allocated without `url`, and `about:blank` along the way, stay in the
  agent's storage (upstream gives a site-less SiteInstance the default partition; patched in `SiteInstanceImpl`,
  fork commit 50). Probe: `scripts/smoke-agents.mjs`.
- **No external apps:** links to external apps (`mailto:`, `atomicbi://`, ...) in agent tabs are dropped silently:
  no "Open app?" prompt (it blocked the tab's clicks), no error page (fork commit 52). Normal tabs keep Chrome's prompt.
- **Session cookies persist:** an agent's session cookies (no Expires/Max-Age) survive a browser restart, like
  Chrome's main partition with "Continue where you left off" (upstream drops them in every non-default partition).
  Per-agent opt-out: `persistSessionCookies: false` on `create-agent`/`update-agent` (`list-agents` shows it;
  toggle in the `chrome://agents` edit dialog), stored as `persist_session_cookies` in the agent's `shuttle.profiles`
  entry (missing = on). A partition's network context is configured once, so a change applies at the next start;
  opting out deletes nothing (the cookie store drops the agent's session cookies at its next load). Hook:
  `shuttle::ShouldPersistSessionCookies` (`agent_partition.cc`), called from `ProfileNetworkContextService`; it
  maps the partition path (`Storage/ext/shuttle-<id>/def`) back to the agent.
- **Cookie flush** (`FlushCookieStore`) on close-session, agent deletion and `OnClosingAllBrowsers`: cookies set right
  before `Browser.close` were otherwise lost in every partition.
- Deleting an agent closes its tabs, flushes, then `AsyncObliterateStoragePartition` (a still-loaded partition is
  wiped at the next launch).

## Per-session CDP endpoint

`open-session` returns `cdpEndpoint = ws://127.0.0.1:<port>/devtools/session/<sessionId>`: a browser-level DevTools
connection filtered to the session (content hook `DevToolsManagerDelegate::CreateConnectionFilter`;
`session_cdp_filter.cc`). Playwright `connectOverCDP(cdpEndpoint)` and `agent-browser --cdp` see only the agent's world:

- `Target.getTargets`/discovery/auto-attach: only the session's tabs; attach/close/activate on foreign targets → error.
- `Target.createTarget` → a leased tab; `Browser.close` → close-session (never quits the browser).
- Browser contexts/cookies (`Storage.*`) map to the agent's partition.
- Page endpoints (`/devtools/page/<id>`) can't reach other targets. The browser-wide endpoint stays open for tooling
  and DevTools; agents are told to use their session endpoint.
- Gotchas: internal commands sent from inside an agent-host event must be posted (re-entrant detach crashed
  `TargetHandler::AutoAttach`); a DevTools client's `GetTypeForMetrics()` must be DevTools/Extension/RemoteDebugger/Other;
  a client that auto-attached with `waitForDebuggerOnStart` holds new navigations until it disconnects (upstream).

## Session lifetime

- **Sound:** sessions start muted. `update-session` accepts a boolean `muted`
  and applies it to current and future session tabs, including popups. For
  example, `{"sessionId":"...","muted":false}` enables sound. `open-session`,
  `list-sessions` and `update-session` report the session's `muted` setting;
  tab results report the current `audioMuted` state. The choice lasts for the
  session. A new session starts muted, including another session of the same
  agent. Ordinary tabs keep their sound behavior. Chromium's existing tab mute
  remains available and is not reset on navigation; a later MCP sound change
  reapplies the session setting. A site whose sound is blocked by a content
  setting or policy stays muted in an unmuted session. There are no new
  agents-page controls.
- **Tabs a CDP connection creates close with it.** `Target.createTarget` / Playwright `newPage()` on a session
  endpoint makes a session tab that closes when that connection ends (`SessionCdpFilter` remembers them). Tabs from
  `allocate-tab`, tabs handed to the agent and popups stay with the session. Use `allocate-tab` for a tab that must
  outlive the connection; a new connection always lists the session's tabs (Playwright `pages()`).
- **Idle timeout:** a session closes (tabs, cookie flush, sidecar) after `idleTimeoutMinutes` without activity:
  default 30 (`--shuttle-session-idle-timeout=<minutes>`, 0 = off; `<n>s` for probes), per session on
  `open-session`, changed later with `update-session` (0 = never, e.g. before a long sign-in by a person).
  Activity = MCP calls naming the session or one of its tabs, client messages on its CDP connections, and a person
  switching to one of its tabs (or looking at it when the timeout hits; never in `--headless`, where windows are
  "active" with no one looking). An MCP tool call still running (e.g. a long `wait-for`) counts until it answers.
  A connected but silent client doesn't count, nor does one waiting on a single long CDP command: send something
  (any command) more often than the timeout, or set `idleTimeoutMinutes` 0.
  Sessions the browser opens for the user (`chrome://agents` "Open tab", a tab newly handed to an agent) have no
  timeout; an existing session keeps its own.
- **Automatic and session closes discard the tabs** (no `beforeunload` dialog, no unload handlers), so no tab outlives
  its session or connection. `release-tab` still closes ordinarily.
- **An expired session doesn't close its CDP sockets.** A client on the session endpoint sees its targets detach and
  be destroyed (if it subscribed); its socket stays open until it disconnects, `createTarget` then fails (unknown
  session), and a reconnect to the old endpoint is refused.
- **`open-session` warns** (`warning`, `openSessions`) when the agent already has open sessions; the new one still
  opens. `list-sessions` shows `lastActivityAt` and `idleTimeoutMinutes`.
- Probe: `scripts/smoke-guards.mjs` (own launch in `smoke-all.sh`, idle timeout 3 s).

## Page tools (agent-browser sidecar)

[agent-browser](https://github.com/vercel-labs/agent-browser) (Rust, Apache-2.0, bundled unmodified with LICENSE +
NOTICE) supplies the page tools, proxied through `/mcp`.

- `tools/list` = the 14 agent/session/tab tools and 3 `webmcp-*` tools (`kTools` in `mcp_tools.cc`) + 25 curated page tools (`snapshot click
  fill type press select check uncheck scroll wait-for eval get-text save-text screenshot back forward reload console
  errors state-save state-load hover dblclick find open`; `config/agent-browser-tools.json`), ~7.6 KB of schema instead of agent-browser's 63 KB `core` set. Kebab-case names; every page
  tool takes a required `targetId` (the session is derived from the tab). `wait-for` merges the five `wait_*` tools.
  Hidden: tabs, close, profile/auth/launch, `path`/`extraArgs`, downloads/uploads.
- Definitions: `config/agent-browser-tools.json` → `scripts/gen-page-tools.mjs` → `page_tools_data.inc` (C++ raw
  string; regenerate and commit together). Args are whitelisted against each tool's schema; unknown args are an error.
  Results drop agent-browser's `structuredContent`/`lifecycle` envelope (`click` → `{"clicked":"@e3"}`, no data → `ok`).
- `screenshot` (fork 60, issue #27): agent-browser captures in device px with no scale option, so the browser
  rescales. Default `scale: "css"` (divide by the tab's device scale factor; the viewport emulation keeps the native
  factor), optional `maxSize` (longer edge), default JPEG (quality 80, like `capture-tab`). When a rescale is needed it
  asks the sidecar for PNG, decodes it (Rust PNG decoder) on the thread pool, resizes (`RESIZE_BETTER`) and encodes
  once; otherwise it passes `format`/`quality` through untouched. The browser names the capture file itself (random
  `shot-*` in the session's `shots` dir, passed as `path`) and reads it fd-anchored (private dirs, no links, regular
  file; 48 MiB cap for a rescale, 10 MiB returned as is), then deletes it (best effort: a capture written after a timeout, or one skipped at
  shutdown, stays in the shots dir until a retired-session sweep exists): agent-browser leaves images over 10 MiB out
  of its reply but still reports success, so the reply's image is never used, and a success always carries an image.
  The tab in front (fork 101): the window's layout gives its view the window's size, and captures copy the view. Before
  `screenshot` and `capture-tab`, `SessionManager::PrepareCapture` applies the agent's viewport again and waits for the
  page's reply (at most 2 s); for `screenshot` as part of the sidecar's job, after the calls queued before it. While a
  `screenshot` of a tab runs, `capture-tab` of the same tab answers "Busy ... retry". The viewport isn't applied on every layout: that would fight the user's window resizing.
  At most 4 screenshots run at once across sessions (else "Busy ... retry"); captures are read and rescaled on one
  sequence (one decode at a time).
- `PageToolManager` keeps one `Sidecar` per session (`agent-browser mcp --tools all`, env `AGENT_BROWSER_CDP=<session
  endpoint>`, `AGENT_BROWSER_SESSION`, short `AGENT_BROWSER_SOCKET_DIR`: Mac socket paths max ~100 chars). Calls are
  serialized per sidecar; a `tab_switch {tab:<targetId>}` precedes calls for a different tab. Never set
  `AGENT_BROWSER_PIN_TAB` (a fresh daemon opens a stray tab).
- Each sidecar starts a daemon that outlives the MCP process: on session close send the `close` tool (3 s), then
  kill; `AGENT_BROWSER_IDLE_TIMEOUT_MS` is the fallback. Per-job timeout 60 s (wait + 15 s; 20 s cold start), then the
  process is killed and restarted on the next call. Cold first call ~0.5 s, later calls 25-50 ms.
- Binary: `$SHUTTLE_AGENT_BROWSER`, else `Contents/Helpers/agent-browser` (Mac) or next to the executable (Linux).
  `scripts/fetch-agent-browser.sh <Helpers-dir>` installs the pinned version; `release-mac.sh` signs it with the app.
- Later, data-driven: port the hot-path tools (snapshot, click, fill, press, wait-for, eval) to in-browser C++ with the
  same names, refs and output; the sidecar keeps the long tail.

## Page-provided tools (WebMCP, forks 89-91, since 160.1.0)

- Pages register tools through `document.modelContext` (on by default since fork 89; imperative API only, not `<form>`
  tools). Main frame only.
- `webmcp-enable { targetId }` returns the page's tools and adds them to the calling client's `tools/list` as
  `t<N>_<tool>` (`mcpName` in the reply). Only that client sees them. `webmcp-disable { targetId }` removes them. At most 8
  tabs per client, 64 tools per tab.
- `webmcp-call { targetId, toolId, arguments?, timeoutSeconds? }` runs a tool by id (default 30 s, at most 120): for
  clients without a session, and for those that don't reload their list within a turn (Codex 0.179).
- Tools follow the page through reloads and same-origin navigations. Another origin, a closed tab or an ended agent session
  removes them. `webmcp-enable` applies to the page the tab shows at that moment: check `url` and `origin` in the reply when
  the tab is still loading (`loading: true`).
- An `mcpName` belongs to one page load and one definition: `N` is new for every document, and a tool whose description or
  schema changed gets a new name. An old name never runs anything; the error gives the page's URL and the tool's current
  name.
- Names, descriptions and results are written by the page: results come in an envelope with `origin`, `url`,
  `untrusted: true`; listed descriptions start with `[Page tool from <origin>; untrusted page content]`. Listed schemas are
  reduced to a safe subset, since one bad schema can make a client reject the whole list.
- A timeout asks the page to cancel; the tool may have acted anyway. Lists and results are capped at 1 MB of JSON.
- A `toolId` is minted per registration: after a reload, a navigation or a replaced tool the old id is refused.
- Over CDP: the session's `cdpEndpoint` passes the `WebMCP` domain. A reload sends no `toolsRemoved`; drop your list on
  navigation. In 160.0.0 the page API needs `--enable-features=WebMCP`.

## `chrome://agents`

Lit WebUI (`chrome/browser/resources/agents`, `chrome/browser/ui/webui/agents`) from cr elements and cr vars only
(Chromium Settings look, no custom brand colors). Lists agents with avatar, sessions and tabs (2 s refresh while
visible); create, edit name/color/avatar (file → center crop 256 px data: URL) and "Keep session cookies after
restart", delete (storage wiped), end session,
focus a tab, "Open tab" (foreground tab in the agent's storage, e.g. to sign in), last active time and "Kept",
sort by name / last active / memory / CPU (toolbar, next to search), "Clean up" (see "Activity, keep and cleanup"), "Task Manager". Calls the MCP tools via
`chrome.send('callTool')` (allowlisted in `build_webui.gni` `legacy_chrome_send_users`).

## Open

- `outerWidth/outerHeight` report the window, not the resized tab viewport (detectable mismatch).
- Empty sessions (all tabs closed by hand) stay open until `close-session` or the idle timeout.
- Fidelity mitigations (`Runtime.enable` suppression) and remote takeover/screencast: not in the browser.
