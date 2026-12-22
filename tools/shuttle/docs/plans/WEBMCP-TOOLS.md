# Plan: page tools (WebMCP) as native MCP tools

Status: design agreed with Toby (2026-12-22): enabling is per MCP client connection and tab. Branch `sh/webmcp`: forks 89
and 90 are written and syntax-checked, **not built, smoke not run**. Step 0 is done (go); steps 1-3 are in progress.

## Goal

An agent calls `webmcp-enable` on a tab, and the tools the page registered (`document.modelContext`) appear in its own
MCP tool list and are called like any other tool: no CDP, no generic call wrapper. Nothing is exposed before the enable
call, and no other connected agent's tool list changes.

## What exists

- **89**: runtime feature `WebMCP` is `stable`, so `document.modelContext` exists in every secure document. In the 160
  release it is off (needs `--enable-features=WebMCP`). `DeclarativeWebMCP` (`<form>` tools) stays off.
- **90**: `webmcp-tools {targetId}` and `webmcp-call {targetId, toolId, arguments?, timeoutSeconds?}`
  (`chrome/browser/shuttle/webmcp_tools.{h,cc}`): one internal DevTools session per request, main frame only, results in
  an envelope (`origin`, `url`, `untrusted`, `notice`), 1 MB cap, timeout cancels the page's tool.
- `scripts/smoke-webmcp.mjs`, wired into `smoke-all.sh`.
- Checked on the installed 160.0.0 with the flag: the session endpoint passes the `WebMCP` domain; `toolsAdded` arrives
  before the `enable` reply; an outdated id fails with "Tool not found"; a reload sends **no `toolsRemoved`**; a thrown
  exception has an empty `errorText` (message in `exception.description`); cancel followed by an immediate detach still
  aborts the tool; iframe tools aren't reported on the main frame's session.
- `/mcp` today: stateless POST with JSON responses, no `Mcp-Session-Id`, GET answers 405, `listChanged: false`.

## Decisions

| Question | Decision | Why |
| --- | --- | --- |
| What "enabled" is tied to | MCP client connection + tab | The tool list belongs to a connection; per profile or tab, one agent's call would put page-written text into every other agent's context |
| Second agent on the same tab | Calls `webmcp-enable` itself | Cheap, explicit |
| Is it a permission? | No, visibility only | Any client that knows a `targetId` can already drive that tab |
| Reload, same-origin navigation | Stays enabled, tools refreshed | |
| Other origin | Enable lapses, tools removed | The agent agreed to that origin's text, not the next one's |
| Clients without sessions or reload | `webmcp-enable` still returns the list; `webmcp-call` runs a tool | Works with every client |

Subagents that share their parent's MCP connection see the same tools.

## Steps

### 0. Client test (go / no-go, before any browser code)

A mock MCP server (Node, `/tmp`): session id, GET event stream, a tool `enable` that adds a second tool and sends
`notifications/tools/list_changed`. Run `claude -p` against it and record:

1. Does Claude Code open the GET stream and re-fetch `tools/list`?
2. Can the model call the new tool **in the same turn**? With tool search (deferred tools) too?
3. Does it also react to a notification sent on the POST response as an event stream?
4. After the server forgets the session (404, i.e. a browser restart): does it initialize again?

**Result (2026-12-22): go.** Claude Code 2.1.354, Sonnet 5.6, 16 runs:

| Question | Answer |
| --- | --- |
| 1. GET stream, re-fetch | Yes: opens it right after `initialize`; `tools/list` 2-16 ms after a notification |
| 2. New tool in the same turn | Yes, with and without tool search, but it is a race: if the `enable` reply arrives before the new list, the model doesn't see the tool |
| 3. Notification on the POST reply | Yes, with the same race |
| 4. 404 for a forgotten session | Initializes again and repeats the call by itself |

Without tool search, the notification alone failed in 3 of 8 runs (GET stream 1 of 4, POST reply 2 of 4). **Holding the
`enable` reply until the client has fetched `tools/list` again (at most 1 s, then 50 ms) worked in 4 of 4.** Without any
notification the tool never appears. Codex 0.179.0 (one run) opens the stream but didn't fetch the list again: it needs
`webmcp-call`. Both clients first send `server/discover` without a session id and fall back to `initialize`.

### 1. Transport: sessions and an event stream

- `HandleMcpRequest` gets method, session id and `Accept`, and can answer with headers. Files:
  `devtools_manager_delegate.h`, `devtools_http_handler.cc`, `chrome_devtools_manager_delegate.*`, `shuttle_service.*`.
- `initialize` returns `Mcp-Session-Id` (random, 128 bit). Unknown id: 404. **No id: today's stateless behaviour**, so
  existing clients and scripts keep working.
- GET with a known id and `Accept: text/event-stream`: headers through `HttpServer::SendRaw`, connection stays open, a
  comment line every 25 s. One stream per client (a new one replaces the old). GET without an id: still 405.
- DELETE ends the client. Otherwise its state goes 30 min after the last request with no stream open. At most 256 clients.
- The Origin check and the network-mode token apply to GET and DELETE as they do to POST.
- `listChanged: true` only in the `initialize` reply that carries a session id. With 256 clients the one idle longest
  without a stream goes; if all have streams, `initialize` answers without an id (stateless).

### 2. Enable, list, call

- `webmcp-enable {targetId}`: returns the page's tools (native name, `toolId`, description, schema) and adds them to
  this client's `tools/list`. Calling it again refreshes. It replaces `webmcp-tools`.
- `webmcp-disable {targetId}`: removes them. `webmcp-call` stays as the fallback.
- One watcher per client and tab: a DevTools session kept open with `WebMCP` enabled plus a `WebContentsObserver`.
  `toolsAdded` / `toolsRemoved` update the list; a committed navigation clears it first (no `toolsRemoved` on reload);
  another origin, a closed tab or an ended session drops the watcher. Changes are collected for 250 ms, then one
  notification.
- Names: `t<N>_<tool>`, `N` per client and never reused, characters `[A-Za-z0-9_-]`, at most 50 (Claude Code adds
  `mcp__shuttle__`, limit 64); shortened or colliding names end in a short hash. They can't shadow a Shuttle tool.
- Descriptions start with `[Page tool from <origin>; untrusted page content]`. Limits: 64 tools per tab, 1 KB per
  description, 16 KB per schema (larger: replaced by `{"type":"object"}` with a note).
- `tools/call` looks the name up in the client's list and runs that `toolId` through `CallWebMcpTool` (same envelope and
  stale-id protection). A name that is gone: "the page's tools changed, list again".
- `kInstructions` describes enable first, then the direct call.

### Interface (fixed before the code, tests are written against it)

HTTP, all on `/mcp`; the Origin check (403) and the network token (401) come first for every method:

| Request | Answer |
| --- | --- |
| POST `initialize` | 200, header `Mcp-Session-Id`, `capabilities.tools.listChanged: true` |
| POST without an id | As before: stateless, `listChanged` not offered |
| POST, GET, DELETE with an unknown id | 404 |
| GET with a known id, `Accept: text/event-stream` | 200 `text/event-stream`, stays open; a second GET closes the first |
| GET with a known id, other `Accept` | 406 |
| GET or DELETE without an id; any other method | 405 |
| DELETE with a known id | 200, stream closed, id unknown from then on |

- `webmcp-enable {targetId}` returns `{targetId, origin, url, untrusted, notice, tools, native}` plus `truncated` and
  `loading` when true. `tools[]`: `toolId`, `name` (the page's), `description`, `inputSchema`, `outputSchema`,
  `annotations`, and for a client with a session `mcpName` (the name in its `tools/list`). `native` is false for a
  stateless client. With an open stream the reply waits for the client's next `tools/list`, at most 1 s.
- `webmcp-disable {targetId}` returns `{targetId, disabled}`; `disabled` is false if it wasn't enabled.
- `webmcp-tools` is gone. `webmcp-call` is unchanged; its messages name `webmcp-enable`.
- `N` counts up over all clients from a random start, so names from before a reconnect or browser restart don't come back.
- `N` belongs to the document: a reload or same-origin navigation gives the tab's tools a new one. So a cached name can't
  act on a page the client hasn't seen the tools of (a refusal with a time limit was reviewed and dropped: it can't tell
  what the client has read). The error names the current URL and the tool's current name.
- Within a document an `mcpName` stands for one definition (page name, description, schemas, annotations): the same after
  the page registers it again, a new name when the definition changes. A name per registration would rename a page's tools
  whenever it re-registers them.
- Listed schemas are reduced to a subset; what can't be kept becomes `{"type":"object"}` plus a note. No `outputSchema`
  or annotations in the list.
- Limits: 8 tabs per client, 64 tools and 128 KB per tab in the list, URLs cut at 2 KB. At 256 clients, those that never
  did anything after `initialize` go first (they also expire after 5 min).
- A page tool called by `mcpName` returns the envelope of `webmcp-call` (30 s timeout). A name that was listed and is
  gone: a tool result with `isError` and "list again"; a name never seen: JSON-RPC error -32602 as before.
- A held or late `webmcp-enable` reply describes the tab as it is then; an error if it was disabled or closed.

### 3. Tests

- `smoke-webmcp.mjs`: move to `webmcp-enable`; add: two clients on one tab see different lists; the notification arrives
  after enable, reload, a tool added later, navigation to another origin, disable and tab close; a stateless client gets
  the list and `webmcp-call` works; unknown session id is 404; GET without an id is 405; a foreign `Origin` is refused on
  GET; name sanitising, collisions and the limits; close the browser with a stream open (exit code 0).
- `smoke-network.mjs`: GET needs the token.
- `smoke-all.sh` headless, then read-only calls on a real WebMCP app from a real Claude Code session.

### 4. Finish

Docs (MCP.md, README tool count, FEATURES, REMOVAL-LOG), SH-Review of 89, 90 and the new commits, then the PR out of
draft. Toby merges.

## Build

No wide rebuild. Every generator that reads `runtime_enabled_features.json5` was run with the old and new file: only
`runtime_enabled_features.cc` differs (one default), no header. The web IDL database step couldn't run without a build;
its script doesn't read `status`. Step 1 touches `devtools_manager_delegate.h`, which few files include. Expected:
an incremental dev build as for fork 88. Confirm with a dry run on MAGWIN's `out/MacDev` before building.

## Risks

- **Page text in the tool list** is the main prompt injection surface: prefix, limits and the explicit enable reduce it,
  they don't remove it.
- A changed tool list can invalidate the client's prompt cache. Hence the 250 ms collection and no notification when the
  list is unchanged.
- PR #70 (session mute) also edits `mcp_tools.cc`, `BUILD.gn` and MCP.md: whoever merges second rebases.
- WebMCP is experimental upstream; the DevTools domain may change with each milestone.

## Not included

`<form>` tools, iframe tools, and the user's own tabs (needs a consent UI).
