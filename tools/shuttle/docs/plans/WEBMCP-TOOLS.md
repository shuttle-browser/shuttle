# Plan: page tools (WebMCP) as native MCP tools

Status: design agreed with Toby (2026-12-22): enabling is per MCP client connection and tab. Branch `sh/webmcp`: forks 89
and 90 are written and syntax-checked, **not built, smoke not run**. The rest of this plan is not started.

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

**Stop and ask Toby if 2 is no.** Codex: same test if it is quick, otherwise note it as unknown.

### 1. Transport: sessions and an event stream

- `HandleMcpRequest` gets method, session id and `Accept`, and can answer with headers. Files:
  `devtools_manager_delegate.h`, `devtools_http_handler.cc`, `chrome_devtools_manager_delegate.*`, `shuttle_service.*`.
- `initialize` returns `Mcp-Session-Id` (random, 128 bit). Unknown id: 404. **No id: today's stateless behaviour**, so
  existing clients and scripts keep working.
- GET with a known id and `Accept: text/event-stream`: headers through `HttpServer::SendRaw`, connection stays open, a
  comment line every 25 s. One stream per client (a new one replaces the old). GET without an id: still 405.
- DELETE ends the client. Otherwise its state goes 30 min after the last request with no stream open. At most 256 clients.
- The Origin check and the network-mode token apply to GET and DELETE as they do to POST.
- `listChanged: true` only in the `initialize` reply that carries a session id.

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
