# Extensions and agents

Extensions are **global**: one instance per Shuttle profile, with one set of settings, shared by the user and all
agents. They act for the user. An extension and its popup don't follow the selected tab or agent.

An agent is a separate storage area (storage partition) inside that profile, not a Chrome profile of its own.
Extensions aren't built to handle several identities in one profile, so Shuttle doesn't run them per agent.

## Whose data an extension uses

Probed on 160.1.0 unless noted.

| What the extension does | Whose data |
| --- | --- |
| Works inside a page it may access (content scripts, `scripting.executeScript`, form filling) | the tab's owner: user or agent |
| Header rules (`declarativeNetRequest`) | apply to all tabs, the user's and every agent's |
| `tabs.query`, `webRequest` | see all tabs; nothing but the tab group tells an agent's tab apart |
| Requests from its background worker | the user's cookies |
| `chrome.cookies` | always the user's cookies, also for an agent's tab (known gap) |
| `chrome.storage` | one store, shared |
| `localStorage` of its own pages and frames | separate per agent |

Agent storage doesn't isolate agents from extensions: an extension with access to a site has it in every agent's tabs
too. Extension permissions and restricted pages (`chrome://`, ...) apply as in Chrome.

## New tabs

A new tab is the agent's only if it comes from one of the agent's own pages, or if somebody puts it in the agent's
group on purpose (drag, "hand to agent", `tabs.group`). The active tab and the position in the tab strip don't count,
and neither does `openerTabId`: extensions set it to whatever tab is active (1Password does, also for its own
sign-in pages).

- A tab opened by an extension or by a page in one of the user's tabs is an ordinary tab and uses the user's
  storage. If its position is inside an agent's group, it goes right after the group.
- To sign an agent in with a password manager, open the site in the agent's tab and fill the form there.
- A tab put into an agent's group reopens its page in the agent's storage, as a new navigation. If it was still loading
  its first page, the site may already have received a request with the user's cookies. If that first page is a POST
  (a submitted form) or a `view-source:` page, it isn't repeated: the tab becomes `about:blank`.

Up to 160.1.0 a tab from an extension or a user's page could join the active agent's group while it loaded, and ended
as `about:blank`.

Test: `node scripts/test-tab-owner.mjs <Shuttle.app | binary>`.
