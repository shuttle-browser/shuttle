# Feature ledger

What the fork **adds or changes in behavior** on top of Chromium (removals: `REMOVAL-LOG.md`). One row per
feature; keep it current when a fork commit adds, changes or drops a feature. Columns:

- **#**: fork commit number(s) (`REMOVAL-LOG.md` "Fork commits"); **SHA**: commit on `main` that landed it.
- **Upstream touch**: upstream files modified when it landed (excl. `tools/shuttle/`), top areas. These are the
  merge-conflict surface on every upstream merge.
- **Verified by**: the smoke probe (`scripts/smoke-all.sh`) that fails if the feature breaks; `manual` = no probe yet.

Own code lives in `chrome/browser/shuttle/` (MCP server, sessions, agents, page tools, network mode) and
`chrome/browser/resources/agents/` + its WebUI controller (`chrome://agents`).

| # | Feature | SHA | Upstream touch | Verified by | Docs |
| --- | --- | --- | --- | --- | --- |
| 1 | No first-run / default-browser prompt | 452754aa95 | 1: chrome_main_delegate.cc | smoke-browser (no dialog) | |
| 16 | Always-on CDP: no approval dialog, no automation infobar, `navigator.webdriver` false, policy removed | 48370d6639 | 17: chrome/browser/devtools 8, ui 3, blink 1 | smoke-browser | TOOLING |
| 20 | In-browser MCP server `POST /mcp` (agents = storage partitions, sessions, leased tabs); popups keep the opener's partition | 007d52a391 | 12 (+12 new): devtools 3, content devtools 4 | smoke-agents phase1/2 | MCP.md |
| 21 | Agent identity: name, color, avatar; one tab group per agent, two-way sync, adopt/transfer dragged tabs | a1b652b125 | 8 (own code at the time) | smoke-agents | MCP.md |
| 22 | No startup window (first agent tab opens it); keep-alive without a window | 00b32091df | 2: devtools, chrome_browser_main.cc | smoke-browser, close-run1/2 | |
| 23 | `chrome://agents`: agents, sessions, tabs (create/edit/delete, avatar, open/jump) | 707fa803f6 | 9 (+9 new): ui 2, ui/webui/resources 1 | smoke-browser | |
| 24 | Per-session CDP endpoints (only the session's tabs + agent storage), agent viewports, CSS-px capture | 58b6b928ab | 12 (+2): content/public/browser 2, devtools 2 | smoke-guards, smoke-agents | MCP.md |
| 25 | Tab groups are agents: no manual groups, hand/take back tabs, agent bubble, "agent" strings | 01fffd656f | 24: chrome/browser/ui 12, resources 3 | manual (UI) | |
| 26 | Page tools via the agent-browser sidecar (24 tools behind `/mcp`); avatar on the group chip | 9330681592 | 10 (+7): ui 3, resources 1 | manual (needs a signed build; open) | MCP.md |
| 27 | Rebrand to Shuttle (bundle id, internal ids `shuttle`, strings, logos, Linux names) | 8b80db862f | 526: chrome/app/resources 81, ui 33 (strings/assets; `scripts/rebrand.py` re-applies) | smoke-browser, rebrand.py check | BRANDING.md |
| 28 | Mac release: signing + DMG pipeline, official-build links | 21603b7944 | 2 (+29): framework.order/.exports, installer/mac restored | release-mac.sh | TOOLING |
| 29 | `chrome://agents` is home (Dock reopen), Quick start card with the MCP URL | 3e5d8913b8 | 6: resources 4, app_controller_mac.mm | smoke-browser | |
| 32 | Network mode: share one Shuttle across machines (`--shuttle-listen`, access token) | 571c3a4668 | 8 (+2): content devtools 2 | smoke-network (opt-in) | README |
| 36 | Fix: worker use-after-free on session CDP clients | 84718de00b | 4: content devtools 2 | manual (repro open) | REMOVAL-LOG |
| 37 | ImprovedStartupBestEffortDelay on (no 3-min startup fence without a window) | 12988c4c14 | 1: chrome_features.cc | manual | REMOVAL-LOG |
| 38-39 | Linux menu launch opens / reuses `chrome://agents` (`--shuttle-open-agents`) | 963fabcc82, 76e495c1ef | 6 (+1): ui 3, chrome_browser_main.cc | manual (Linux) | LINUX.md |
| 40-42 | Linux/WSL desktop: person launch gets `chrome://agents`; WSL own frame + dark mode; keep running while a session is open | 46479f1e55, b966481b3c, 9586a23162 | 9: ui 3, ui/linux dark_mode 2 | manual (Linux) | LINUX.md |
| 44 | Empty binders for BadgeService / on-device speech (no renderer kill) | bfd55b20e4 | 2: browser_interface_binders.cc, blink 1 | manual (probe open) | REMOVAL-LOG |
| 45 | Agents can't steal focus (no activation on bringToFront/activateTarget) | 9976b54bf0 | 5 (own code) | smoke-browser | REMOVAL-LOG |
| 46 | Agents keep session cookies across restarts (persist + restore, default on, per-agent opt-out `persistSessionCookies`) | (pending) | 2: profile_network_context_service.cc, chrome/browser/net/BUILD.gn | smoke-agents phase1/2 | MCP.md, REMOVAL-LOG |
| 47 | Build: V8 from github.com/shuttle-browser/v8 (v8.h without v8-version.h: a V8 patch bump no longer recompiles Blink) | (pending) | DEPS (v8 URL + revision), v8 gitlink | dry run after touching v8-version.h | REMOVAL-LOG |
| 50 | Agent tabs keep the agent's storage when they start blank or pass through `about:blank` (site-less SiteInstances stay in the fixed partition) | 328c36624a | 4: content/browser site_info, site_instance_impl | smoke-agents | MCP.md, REMOVAL-LOG |
| 51 | Fix: agent group headers collapse/expand again (identity sync no longer re-expands them) | d20226e891 | 0 (own code: session_manager.cc) | manual (UI) | REMOVAL-LOG |
| 52 | Agent tabs never launch external apps (no "Open app?" prompt; aborted without an error page) | d41e90fc1f | 2: chrome_content_browser_client.cc, chrome/browser/BUILD.gn | manual (log, `--vmodule`) | MCP.md, REMOVAL-LOG |
| 53 | Pinned home tab: `chrome://agents` at index 0 of every window, closes only with its window; agent-opened windows close with their last agent tab | `3976dd7c3a` | 11: tab_strip_model.{h,cc}, browser_commands, browser_command_controller, browser_tab_strip_model_delegate, views tab_strip + common tab_drag_handler, tab_list_bridge, pinned_tab_codec, session_common_utils | smoke-browser | REMOVAL-LOG |
| 54 | Home tab is the only `chrome://agents` tab (singleton navigation, stays on it) and gets focus when the active tab's group collapses or closes | `16aff23008` | 3: browser_navigator.cc + navigator BUILD.gn, tab_strip_model.cc | smoke-browser (5-6); group focus manual | REMOVAL-LOG |
| 55 | CDP `Target.closeTarget` / `Page.close` on the home tab reply an error (no false success); Shuttle icon on `chrome://agents` | `5eab0d8236` | 5: devtools inspector_protocol_config.json, protocol target_handler + page_handler, chrome_web_ui_controller_factory.cc + webui BUILD.gn | smoke-browser (2, 5b, 7); icon seen by Toby | REMOVAL-LOG |
| 56 | Session lifetime: CDP-created tabs close with their connection; idle timeout (30 min default, `--shuttle-session-idle-timeout`), `update-session`, `open-session` warning | `1a8b1958bd` | 0: own code in `chrome/browser/shuttle/` only | smoke-guards; sidecar restart checked by hand | REMOVAL-LOG |
| 59 | Throwaway agents: `create-agent { throwaway: true, idleMinutes? }`, in-memory storage, deleted after `idleMinutes` idle (default 15) with their tabs and save-text files, cap 50 (`--shuttle-max-throwaway-agents`), "Temporary" chip on `chrome://agents` | (pending) | 0: own code in `chrome/browser/shuttle/` and `resources/agents/`; `agent_partition.cc` (used by chrome_content_browser_client, browser_navigator) accepts in-memory `shuttle-tmp-` partitions | smoke-guards | REMOVAL-LOG, MCP.md |
| 67 | Agent tabs moved into popup or app windows keep their storage and session; normal-window ungrouping still takes them back | (pending) | 0: own code in session_manager.cc | smoke-agents | TOOLING, REMOVAL-LOG |
| 68 | Popup and app windows show the actual agent partition name and color in browser chrome and the agent name in the native title | (pending) | 4: location_bar_view.{h,cc}, window_feature_controller.cc, window_metadata_controller.cc | by hand (Linux/X11) | TOOLING, REMOVAL-LOG |
| 70 | Update check (notify only): daily `latest.json` check, banner on `chrome://agents`, About row + on/off toggle, Download link; off in headless, with `--shuttle-disable-update-check` and without the release `shuttle-version` file | (pending) | 5: about_page.{ts,html.ts}, about_page_browser_proxy.ts, settings_ui.cc, settings BUILD.gn | manual (browser pass, REMOVAL-LOG) | REMOVAL-LOG, TOOLING, README |
| 88 | Deleted agents purge their cache tree (`~/Library/Caches`, `~/.cache`: HTTP + code cache): renamed to trash at delete, startup sweep of agents that no longer exist, owner marker, fails closed; `create-agent` retries while an id is being deleted | d92c8f7f26 (+ fix 1-4: 113c6aafbf, b619a1198e, be2e49b5e2, c5da2d5723) | 0: own code in profile_registry.cc, mcp_tools.cc | manual (TOOLING "Agent cache purge check") | REMOVAL-LOG, MCP |
| 89-90 | WebMCP on by default (`document.modelContext`); MCP tools (`webmcp-call`, listing: see 91) run the tools a page registered, results marked untrusted | b1379aa3aa, 1579b4d5fd | 1: runtime_enabled_features.json5 | smoke-webmcp | MCP.md, REMOVAL-LOG, plans/WEBMCP-TOOLS |
| 91 | MCP client sessions and event stream; `webmcp-enable` / `webmcp-disable`: page tools as native MCP tools, per client and tab | ac7d5871b4, fixes fa1f6985fd, 2da2bc0904, 22ec896c9c, 37dc708c12 | 6: devtools_http_handler.{h,cc}, devtools_manager_delegate.{h,cc}, chrome_devtools_manager_delegate.{h,cc} | smoke-webmcp, smoke-network | MCP.md, REMOVAL-LOG, plans/WEBMCP-TOOLS |
| 92 | macOS: an app launch or a terminal start opens `chrome://agents` (programs stay windowless); Linux: Exit and Restart work after a windowless start | 3494b7f099, fix 6a51da55dd | 4: chrome_browser_main.cc, application_lifetime.cc, chrome_devtools_manager_delegate.{cc,h} | test-launch-window | REMOVAL-LOG |
| 93 | New tabs join an agent's group only from the agent's own pages; tabs opened by extensions or the user's pages stay ordinary tabs instead of ending as about:blank in the active agent's group | c00469b52f | 2: tab_strip_model.cc, browser_navigator.cc | test-tab-owner | EXTENSIONS, REMOVAL-LOG |
| 94 | An agent's pinned tab isn't saved as a startup pin, which would reopen it with the user's cookies | ca067f5b6f | 1: pinned_tab_codec.cc | test-agent-pin | REMOVAL-LOG |
| 95 | A discarded agent tab stays in the agent's storage, so a restart restores it as the agent's | c943c50f25 | 1: tab_lifecycle_unit.cc | test-agent-pin | REMOVAL-LOG; replaced by 97 |
| 97 | An agent's tab and the home tab are never unloaded (discarded) to free memory or by an extension, so the agent keeps the tab and its page | 27418f6fbc, fix 6ff59da467 | 1: tab_lifecycle_unit.cc | test-agent-pin | MCP.md, REMOVAL-LOG |
| 98 | Settings, "Use current pages": saves only the user's open pages, not the agents' and not `chrome://agents` | 415d274fa4 | 1: custom_home_pages_table_model.cc | test-agent-pin | REMOVAL-LOG |
| 99 | `delete-agent` answers at once after a start, also while a visible page keeps loading (was up to 3 min) | a8f47aca01 | 1: storage_partition_impl_map.cc (content) | by hand | REMOVAL-LOG |
| 100 | Opening `chrome://agents` while the home tab is still loading it doesn't load it again (attaching DevTools crashed the page in dev builds) | c183d09cef | 1: browser_navigator.cc | smoke-browser | REMOVAL-LOG |
| 101 | Screenshots of an agent's tab in front have the agent's viewport, not the window's area; a selector or full-page screenshot no longer ends it | 68e46ef17c | 1: emulation_handler.cc (content) | smoke-agents | MCP.md, REMOVAL-LOG |
| 102 | `navigate-tab` answers for its own navigation, no longer for a new tab's `about:blank` that was still loading; a `#fragment` navigation answers at once | 39f5511f91, fix 6826a3b6e2 | - | smoke-agents | REMOVAL-LOG |
