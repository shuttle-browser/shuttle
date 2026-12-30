# Removal log

What each removal batch deleted, how the build was fixed, and what it left behind.
Strategy: `docs/TOOLING.md` "Fork strategy".

**Kept on purpose:** the engine and web-platform backends (Web Speech, FedCM, Shape Detection: web compat; WebNN went
in fork 75, off by default upstream), DevTools/CDP, extensions, printing (CDP `Page.printToPDF`; the PDF viewer and
print preview went in fork 74), downloads, tracing, themes (too coupled), devices (Bluetooth, HID, USB, serial),
the GCM driver + Web Push, minimal profiles, tab groups (they are the agents). Safe Browsing is off by default with the
safe cuts made (incident reporting, extension telemetry, Mac signature evaluator); `safe_browsing_mode=0` is a possible
later step. Windows/Linux branches inside shared files stay (Linux is a target again; Windows only via WSL2).

## Fork commits (`git log chromium..main`)

1. Skip first-run and default-browser prompt (forced in `ChromeMainDelegate::BasicStartupComplete`).
2. Remove the missing-API-keys infobar.
3. Prune non-macOS platforms (94k files).
4. Prune dead directories (20.5k files).
5. Prune dead single files (3.9k files).
6. Restore resources with undeclared build inputs (~7.3k files back).
7. Fix the PDF viewer TS build with `enable_pdf_ink2=false`.
8. Batch A: bookmarks, commerce, Google AI stack, PWAs/apps, translate, Cast, sharing,
   payments UI, feedback/HaTS (~10.9k files).
9. Batch B1: AI mode, composebox, Omnibox Everywhere, WebUI NTP, Customize Chrome
   (1,067 files deleted + ~250 edited; 197k lines removed).
10. Cleanup sweep 1: leftovers of A and B1 (Instant stack, NTP backgrounds, …; 323 files,
    25k lines).
11. Batch B2a: sign-in, sync service, profile UI, incognito product, saved tab groups
    (2,014 files deleted + 353 edited; 424k lines removed).
12. Batch B2c: password manager, autofill, passkeys/GPM, SB password reuse, affiliations,
    actor login/form tools, data importer (5,572 files deleted + 299 edited; 1.18M lines removed).

13. Remove test targets wholesale (`scripts/prune-tests.py`; 2,301 testonly targets, 37,368 files,
    6.07M lines). Commit `6a6b76ceb7`.
14. Cleanup sweep 2: 924 policies, 13,918 IDS strings + 34 grdps, WebUI/C++ leftovers, two
    runtime crash fixes (1,309 files changed, 90k lines removed). Commit `b54b7c7b9c`.
15. Restore Linux: 2,166 files back, 27 edited, 1 deleted (441k lines added), build fixes, the
    `ExtensionConfigMapFactory` registration fix. Commit `9866fcd92b` (post-rewrite history, on
    `main`; squash of branch `ac/linux`).
16. Always-on remote debugging, no approval dialog, no automation infobar, `navigator.webdriver`
    always false, `RemoteDebuggingAllowed` policy removed. Commit `48370d6639`.
17. Batch B2d: sync, reading list, trusted vault, OTR/guest/system profiles. Commit `aaeb882acf`.
18. Batch B2b: user education/IPH, side panel (entries, `chrome.sidePanel`, framework), experimental
    WebUI browser, `chrome.gcm`/`instanceID` + invalidation, on-device AI consumers (GCM + Web Push
    kept). Commit `3482a77af5` (squash of `ac/b2b`).
19. First rebrand (interim name, replaced in commit 27; Silkweave; the signing team; `<old bundle id>`; logo v2),
    applied by `scripts/rebrand.py`. Commit `033bb9b90b` (single commit, fast-forwarded). Mac + Linux
    green, smoke clean. Details: `docs/BRANDING.md` "Tooling".
20. In-browser MCP server at `POST /mcp` on the CDP port (now `chrome/browser/shuttle/`, 11 tools:
    agent profiles = storage partitions, sessions = tab groups, leased tabs) + new tabs/noopener windows
    keep the opener's storage partition. Commit `007d52a391` (squash of `ac/mcp`). Mac + Linux green,
    `smoke-mcp.mjs` 27/27 + persist-check; the first live MCP test 2026-10-08 passed. Design:
    `docs/MCP.md`.
21. Agent identity: an agent (= profile) has a name, group color and optional avatar; one tab group per
    agent (shared by its sessions), two-way sync with the tab strip (rename/recolor; an emptied title is
    restored); tabs the user drags into an agent's group are adopted (reopened in its storage, leased to
    its latest session), moved between agents = transfer. Commit `a1b652b125` (squash of
    `ac/agent-identity`, 3 commits). Mac + Linux green, smoke-mcp + persist-check, 3-mode smoke clean.
    Behavior changes: MCP tools `*-profile` renamed to `list/create/update/delete-agent` (`update-agent`
    new), `open-session` takes only the agent id; session groups show the agent's name (was
    `<profile> · <agent>`). Design: `docs/MCP.md`.
22. No startup window: `--no-startup-window` is the default for the process's own launch (unless URLs or
    `--restore-last-session`); the first agent tab creates the window. The remote-debugging keep-alive no
    longer needs a `--remote-debugging-*` switch (Linux/headless stay alive without windows); not taken
    for headful macOS (AppController keeps the app alive and releases on Quit, so Cmd-Q works). Commit
    `00b32091df` (squash of `ac/no-startup-window`, 2 commits). Mac + Linux green, smokes clean,
    `scripts/linux-nsw-check.sh` OK on X11/Wayland/headless; confirmed Dock click + Cmd-Q.
23. `chrome://agents`: the user's view of agents, sessions and tabs (Settings-style cr elements; create, edit,
    delete, avatar, open a tab as the agent, jump to a tab). Commit `707fa803f6` (squash of `ac/agents-page`).
24. Per-session CDP endpoints (`open-session` → `ws://…/devtools/session/<id>`: only the session's tabs and the
    agent's storage; page connections to leased tabs filtered too), agent viewports via device emulation,
    CSS-px capture, `WebContentsImpl::SetDeviceEmulationSize` null-view crash fix. Commit `58b6b928ab`
    (squash of `ac/session-cdp`). Design: `docs/MCP.md`.
25. Tab groups are agents: no manual groups; "Hand tab to agent" / "Take back from agent"; agent bubble;
    user-facing "group" strings say "agent"; restored tabs come back ungrouped. Commit `01fffd656f` (squash
    of `ac/agent-groups`).
26. Page tools via an agent-browser sidecar (24 curated kebab-case tools behind `/mcp`, one child per session,
    binary in `Contents/Helpers`, clean error without it); agent avatar on the group chip; dragging a tab out
    of its agent's group takes it back; `list-agents` summarizes uploaded avatars. Commit `9330681592`
    (squash of `ac/next`'s rest). Mac + Linux green on 23-26's final tree (3-mode smokes clean).
27. **Rebrand to Shuttle** (2026-10-09: `Shuttle.app`, `dev.silkweave.shuttle`, internal ids `shuttle`,
    logins reset): own code moved to `chrome/browser/shuttle` (namespace, prefs `shuttle.*`,
    partitions `shuttle-<id>`, MCP `serverInfo` `shuttle`), BRANDING/profile dirs/keychain, all remaining
    "Chromium" UI strings (translations remapped; the credit link keeps "Chromium"), help links →
    shuttlebrowser.com, dark toolbar logo + Settings "About" glyph, Linux binary/WM_CLASS/app_id/desktop
    name `shuttle`, About page without the update-check error (basic updater on macOS). Commit `8b80db862f`
    (squash of `ac/rebrand-shuttle` + `ac/rebrand-shuttle-linux`). Mac green + all smokes; Linux green
    (3 modes + windowed brand checks). Tooling: `scripts/rebrand.py` (parameters + earlier-brand rename),
    a one-off rename script (since removed). Behavior changes: existing agents/logins not migrated (fresh
    `~/.shuttle/profile`); MCP server key `shuttle` (tools `mcp__shuttle__*`).
    Behavior changes: no window or tab at launch (headless too); a second launch or URL args still open
    a window; on Linux closing the last window no longer quits (Browser.close or kill; accepted).
28. **Mac release: signing + DMG pipeline, official build links** (2026-10-11): `chrome/installer/mac/signing`,
    `sign_chrome.py`, `pkg-dmg`, entitlements back (parts: agent-browser sidecar; no app_mode_loader/shortcut
    copier); `chrome/app/app.exports` restored; removed symbols out of `framework.exports`/`framework.order`; no
    pre-notarization spctl (macOS 26), `import subprocess` fix. Commit `21603b7944` (squash of `ac/release-mac`).
    First notarized DMG built from it (`scripts/release-mac.sh`). Mac release + dev green, Linux green.
29. **`chrome://agents` is home** (2026-10-11): Dock reopen (no windows) opens `chrome://agents`, not an empty New
    Tab; Quick start card (Claude Code/Codex `mcp add` commands, MCP URL with the real port from
    `DevToolsActivePort` via `getMcpUrl`, example prompt, copy buttons; open while no agents, choice remembered).
    Commit `3e5d8913b8`. Mac + Linux green, smokes clean (Linux headless: cdp, mcp + persist, agents-page).
30. **Batch B3** (2026-10-11): en-US-only UI, Google actor framework, on-device/remote model execution (B2b 4b),
    Chrome Apps, experimental frames (waap/InitialWebUI, WebUI toolbar), profile leftovers, Safe Browsing cuts +
    SB off by default, on-device speech, test/string sweep (4,774 files changed, 4,366 deleted incl. 3,027 `.xtb`;
    −2.11M lines). Commit `c97374a5fc` (squash of `ac/prune-b3` + `ac/prune-b3-linux`). Mac release + dev and Linux green, smokes clean.

History rewrite (2026-10-06, for GitHub): the 15 commits were replayed unchanged onto a snapshot
root commit (`8690039f`); hashes above are the pre-rewrite ones (pre-rewrite branch, since deleted).
New hashes: commit 13 = `c96f7470bd`, commit 14 = `72b994abe1`.

Since the rewrite, `main` on `github` is the fork's trunk; topic branches are `sh/*`.

Tree: 502,677 → 334,159 tracked files at commit 14 (335,244 at commit 13 (before: 371,543). Before B2c: 377,115; before B2a: 379,129; text lines 64.6M → ~48.1M; Chromium's own code
(excl. vendored third_party, incl. Blink) −31.5%.

## Batch A (fork commit 8, 2026-10-04) — manifest `prune/features.txt`

Removed bookmarks, commerce, the four Tier 1 bundles, the Google AI stack (glic,
contextual_tasks, Lens, Compose, `services/{on_device_model,passage_embeddings,screen_ai}`,
on-device translation), payments/wallet UI, PWAs/apps, translate, media router/Cast,
sharing/send-tab-to-self/data_sharing/collaboration, feedback and HaTS.

Fix patterns from the 48 compile failures: missing includes that came through deleted
headers; removed generated `buildflags.h` includes where the flag is still used; stale
members/locals/unused functions (`-Werror`); `#if`/`#endif` mismatches; literal `false`
conditions (`-Wunreachable-code`); strings/overrides only present under a disabled buildflag
(screen_ai/OCR); upstream `#error` on Mac for `enable_browser_speech_service=false`.

Link/runtime fixes: unexportable-key sources restored and wired to
`enable_device_bound_sessions`; `UnexportableKeyServiceFactory` registered;
`kWebUIOmniboxAimPopup` default DISABLED (superseded by B1, which deleted it).

Behavior changes (agreed): no bookmark bar, web apps or Cast; Sad Tab shows only Reload;
`--app`, `--app-id`, `--load-apps` removed; `chrome://crashes`, `chrome://system`,
support_tool deleted; no HaTS; passkey QR codes don't render; File System Access extended
permissions need an explicit grant.

Deferred out of A: autofill credit-card payments (`components/autofill/**/payments`),
`content/browser/payments`, `services/on_device_model` (with the B optimization_guide stub),
`components/manta` (`services/image_annotation` needs it), `chrome/browser/performance_manager`.

## Batch B1 (fork commit 9, 2026-10-05) — manifest `prune/ai-mode.txt`

Decisions (user, 2026-10-04): Omnibox Everywhere deleted (hard-depends on AIM);
`searchbox.mojom` pruned in the same pass; WebUI NTP replaced by a blank page now; Customize
Chrome side panel deleted with the NTP; `components/touch_to_search` left for a dead-code
batch (Android-era legacy, not AIM).

Deleted: AIM eligibility/button services, AIM popup (views + WebUI), AI-mode page action and
toolbar toggle, `chrome://omnibox` AIM pages, AIM eligibility component extension;
composebox (`cr_components/composebox`, `components/omnibox/composebox`,
`composebox_features`), fusebox, `components/contextual_search`,
`chrome/browser/ui/contextual_search`; Omnibox Everywhere (all); WebUI NTP
(`new_tab_page{,_third_party}`, footer, new_tab_shared, customize_buttons, NTP modules,
one_google_bar, microsoft_auth, most_visited, ntp_tiles_internals UI, NTP page-load metrics,
NTP preload, browser_ntp_promos, `chrome/browser/ntp_customization` Android res); Customize
Chrome side panel; wallpaper search; `ChromeColorsService`/factory (only the NTP used it).

Kept on purpose: classic omnibox + WebUI popup, `components/ntp_tiles` +
`chrome/browser/ntp_tiles` (zero-suggest), `chrome/browser/search` (InstantService),
`chrome/browser/new_tab_page/{chrome_colors,prefs}`, `cr_components/{theme_color_picker,
customize_color_scheme_mode}` (Settings), NTP color mixers, `RealboxHandler` (WebUIBrowserUI
uses it), `chrome/browser/resources/new_tab_page_instant`.

Blank NTP: `NewTabURLDetails::ForProfile` (`chrome/browser/search/search.cc`) returns an
invalid URL for every profile, so `chrome://newtab` is not rewritten and `NewTabUI` serves it;
`NTPResourceCache` returns an empty page for `NORMAL` windows. Incognito/guest NTPs unchanged.

Surgery highlights:
- `searchbox.mojom`: only the classic surface remains (no attachments, tool/model modes, input
  state, AIM button, `kFocusedButtonAim`, `SuggestInventory`, contextual flags).
- `OmniboxPopupSelection::FOCUSED_BUTTON_AIM`, `OmniboxPopupState::kAim`,
  `OmniboxClient::{GetAiModeButtonService,IsAimPopupEnabled,IsOmniboxNextAimPopupEnabled}`,
  `AutocompleteProviderClient::{GetAimEligibilityService,GetAiModeButtonService}`,
  `OmniboxView::{ApplyFocusRingToAimButton,AimButtonVisible}` deleted.
- `omnibox_next_features` keeps classic/full WebUI popup, simplification, caret, energy flags.
- ~50 AIM/composebox/AskG features removed from `omnibox_features`; ~40 about:flags entries.
- `GetDisabledStarterPackIds` lost its AIM parameter; `@aimode` starter-pack data removed
  (enum id kept). `kShowAiModeOmniboxButton` pref and its synced-pref entry removed.
- Toolbar mojom: `LocationBarFlags.force_aim_button_focus_ring` removed.

Behavior changes: blank NTP; no Customize Chrome panel (themes via Settings, pinning via
context menus); omnibox placeholder not shown while focused; popup placeholder text no longer
cycles; AIM server suggestions always dropped.

How it went: scout (1 Sonnet) → manifest → `prune.py --apply` → `fix-gn-refs.py` → manual
GN/pak/grdp fixes → `gn gen` → 3 parallel Sonnet surgery agents with file ownership and a
shared brief (verified with `scripts/syntax-check-file.sh`) → one `-k 0` build: every compile
passed, one link error (orphaned `ChromeColorsFactory`). GUI smoke test passed (omnibox,
suggestions, keyword mode, blank NTP, Settings).

## Cleanup sweep 1 (fork commit 10, 2026-10-05) — manifest `prune/cleanup-1.txt`

Deleted: Instant/embedded search (InstantService, BrowserInstantController, InstantController,
SearchTabHelper, SearchIPCRouter, ChromeSearchNavigationThrottle, most_visited_iframe_source,
search_engine_base_url_tracker, `chrome/common/search`, `chrome/renderer/searchbox`, Instant
process model, `chrome-search://` scheme, new_tab_page_instant); NTP custom background services
and policy handler; `chrome://new-tab-page*` constants; ~60 ntp_features + 33 NTP flags; Omnibox
Everywhere virtual focus + Lens element ID; `kAimEligibilityServiceName`; ntp_tiles internals
WebUI; `cr_components/search`; `components/touch_to_search` + IPH; `components/apps`; shopping
segmentation model; `bookmark_bar.mojom`; about_sys/support_tool resources; dead
`ENABLE_COMPOSE` blocks; dead Settings/History load-time keys; translate-pref reads in Settings.

Kept: `search.cc` basics (`IsNTPURL`, `IsNTPOrRelatedURL` = `chrome://newtab`,
`GetNewTabPageURL` only for tests), `ui/search/omnibox_utils`, NTP color mixers (extension themes,
blank NTP, searchbox CSS), composebox paths in zero-suggest (shared helpers), NTP pref names theme
sync reads (now registered by ThemeService), policy templates.

How it went: manifest (172 files) → `fix-gn-refs.py` + 6 manual GN fixes (empty proto target,
empty source_set, 3 paks, a grdp) → 3 parallel Sonnet agents (brief:
`_docs/agent-briefs/cleanup1-surgery-brief.md`; agent 3 reused for agent 1's out-of-area list)
→ one `-k 0` build: green on the first pass. Smoke test found one runtime CHECK:
`OmniboxTabHelper` was created only by SearchTabHelper (ToastController CHECKs it); now attached
in TabHelpers. Lesson: deleted tab helpers can create other helpers as a side effect; grep their
constructors for `CreateForWebContents`.

Behavior changes: blank NTP has a localized title; theme color picker never shows a background
image; `NTPCustomBackgroundEnabled` policy is inert; the `SimpleMenuModel::AddSeparator`
NOTIMPLEMENTED log is upstream behavior on Mac (spacing separator in the app menu), not ours.

## Batch B2a (fork commit 11, 2026-10-05) — manifest `prune/b2a.txt`

Decisions (user): remove incognito entirely; password manager and autofill: full removal (batch
B2c); sync model/protocol layer: clean removal, but in the next batch together with B2c and the
OTR Profile type (CDP `Target.createBrowserContext` may break until the MCP service exists);
B2c extras accepted (delete Safe Browsing password reuse, `components/affiliations`; add a
Credential Management stub binder). `trusted_vault` and the sync engine moved to the next batch
(entangled with WebAuthn/passwords, which B2c deletes). Import Data dialog dropped with the
People page.

Deleted: sign-in UI/services (DICE, AccountReconcilor, investigator, account preview, intercept
bubbles, promos, all signin WebUIs, signin-internals, inline_login, gaia_auth_host,
`chrome/browser/enterprise/signin`, signin/Mirror header helpers, Google Accounts private API);
`chrome/browser/sync` except stub `SyncServiceFactory` (always null),
`DataTypeStoreServiceFactory`, `sync_start_util`, `chrome_syncable_prefs_database`;
`ui/sync`, sync-internals, `browser_sync`, `sync_sessions`, `sync_device_info`,
`sync_user_events`, `sync_tab_context`, `cross_device_pref_tracker`, cross-device theme
tracker; profile UI (`ui/views/profiles`, ProfilePicker, FirstRunService, customization,
profile_internals, guest pages, GAIAInfoUpdateService, downloader/statistics/shortcuts, Cocoa
profile menu); incognito product (menus, dock, Cmd-Shift-N, context-menu items, clear-data
dialog, enterprise incognito, connectability); saved/shared tab groups (+ Mac Tab Groups menu,
deletion dialog, comments and tabs-from-other-devices side panels, omnibox provider, IPHs);
Settings People/sync/manage profile/sign-out/account card/Import Data; History foreign sessions
and promos; feature_showcase; `chrome.syncFileSystem` + `sync_file_system`.

Kept (next batch): `components/sync/**`, `sync_preferences` core, `trusted_vault`,
`IdentityManager` (always signed out), OTR Profile type (CDP contexts), `IncognitoModePrefs`
(reports disabled), password manager, autofill, `extensions/sync`, policy YAMLs. Strings
(`saved_tab_groups_strings.grdp` etc.) stay.

How it went: 2 Sonnet scouts (B2a + B2c, reports in `_docs/agent-briefs/b2{a,c}-scout-report.md`)
→ manifest (1,737 files) → `fix-gn-refs.py` + manual GN/pak/grdp fixes (Chrome Apps generated
schemas made conditional because `sync_file_system.idl` was the last one) → surgery in 3 waves
of 3 agents (W/P/U ownership; Sonnet, then Opus, then Sonnet again with the user raising the
Sonnet cap to 8). Every agent hit ~70% context before finishing its area; handoff reports with
"Remaining work" lists made the relay work. Coordinator finished the rest (settings TS/C++,
extensions, tab-strip views). `-k 0` build: 3 compile errors, 2 grit/GN leftovers, 2 link
errors (W3 had deleted `BrowserLiveTabContext` methods by accident; SystemConfiguration
framework had only been linked via `sync_device_info`). Smoke test: one startup DCHECK —
factories that were only registered through `SyncServiceFactory::DependsOn()`
(TrustedVault, PasskeyModel, password sharing, SecurityEventRecorder, GCM, FamilyLink,
IdentityManager) are now registered explicitly. Then: all WebUI pages load without JS
exceptions, deleted pages 404, `Target.createBrowserContext` works, Settings menu has no
"You and Google".

Lessons: (1) stubbing a factory drops its `DependsOn()` edges, which also registered other
factories — diff the old DependsOn list against the registry; (2) agents sized for "one area"
need ~2 waves for a batch this big — split ownership finer (5–6 areas) next time; (3) `-k 0`
stops at generator/link failures ("cannot make progress"), so check grd/GN inputs
(`siso query inputs` for missing sources, grd `<part>`/`<include>` scans) before building.

Behavior changes: startup always opens a browser window (no picker); closing/ungrouping tab
groups never prompts; `sessions.getDevices` is empty and foreign restore fails; extensions'
`chrome.identity` sign-in flows fail with SigninFailed; the dock "last profile locked/guest"
path just opens a window; idle-timeout "show profile picker" action does nothing; policies
BrowserGuestModeEnabled, ProfileReauthPrompt, OIDC/token managed sign-in are inert.

## Batch B2c (fork commit 12, 2026-10-05) — manifest `prune/b2c.txt`

Decisions (user, B2a session): full removal of password manager and autofill, delete Safe
Browsing password-reuse protection and `components/affiliations`, Credential Management stub.
This session: delete the data importer entirely (its only UI, Settings Import Data, went in
B2a); 6 Sonnet agents, no relays. Coordinator: `components/trusted_vault` +
`chrome/browser/trusted_vault` stay until B2d (16 files in `components/sync/service` use them).

Deleted: `components/{autofill,password_manager (except credential_manager_types +
credential_manager_mojom_traits),affiliations,device_reauth,credential_management,
one_time_tokens,sensitive_content,user_data_importer}`; `chrome/browser/{password_manager,
autofill,affiliations,device_reauth,touch_to_fill,facilitated_payments,importer}`,
`ui/{autofill,passwords}`, `ui/views/{autofill,passwords,importer}`, password-manager /
autofill-internals / autofill-ml-internals / reset-password WebUIs, Settings `autofill_page`,
`passwordsPrivate`/`autofillPrivate` APIs, CDP `Autofill` domain, renderer password/autofill
agents, `chrome/{common,utility}/importer`; GPM/enclave/passkey model/CMTG/passkey import in
`components/webauthn` and `chrome/browser/webauthn` (+ GPM sheets, PIN views, recovery window,
create-user sheet, Touch ID GPM view, `unexportable_key_utils`, `ui_readiness_barrier`); SB
password protection (core + content + chrome service, telemetry signal, modal, page-info
change-password UI); actor `attempt_login` / `attempt_form_filling` / `attempt_otp_filling`;
amount-extraction + zxcvbn component installers; autofill/password grdps.

Kept: core WebAuthn (security keys, hybrid/caBLE, Touch ID / iCloud Keychain, request dialog,
Settings security keys, `passkey_detail_view` for the Touch ID create sheet); CSD phishing
detection (minus autofill observation); `components/webdata` (keyword + token tables);
`BrowsingDataType` enum values; `ToastId`/command/action IDs; policy YAMLs (handlers removed).

How it went: manifest generated by script from the B2c scout report (5,402 + 145 importer
files) → `fix-gn-refs.py` + a gn-gen loop that strips unresolved deps (`/tmp/b2c/fixdeps.py`)
→ pak/grdp/grd/d.ts fixes → 6 parallel Sonnet surgery agents (W wiring/renderer, P
profiles/prefs/flags/extensions, U browser UI/WebUI wiring, S Settings, A WebAuthn/SB/page info,
X actor/login/context menu). W, P, U, S finished; A and X stopped at 70% within 5–10 min and the
coordinator finished their areas. Build blockers: `components_strings.grd.gritdeps` still
listed the deleted grdps (siso schedule failure); one stale `IDS_` use (syntax check passed on
the stale grit header). Smoke-test fixes: clear-browsing-data handler DCHECK on null counters
(passwords/form data), Credential stub returned no `CredentialInfo` (blink DCHECK; now an
EMPTY credential → `null`), `AppSessionServiceFactory` registered late at shutdown (its
explicit registration went in batch A; a deleted factory's `DependsOn` had covered it).

Lessons: (1) `*.grd.gritdeps` must follow grdp deletions; (2) never leave `gn gen` broken while
agents run (`syntax-check-file.sh` silently reports "no object"); (3) syntax checks pass on stale
generated grit/mojom headers — grep kept code for removed `IDS_*` IDs before building;
(4) smoke tests must include a clean `Browser.close` (late factory registrations show up at
shutdown); (5) heavy-reading areas (WebAuthn dialog model/controller) need half the scope.

Behavior changes: no password saving/filling or autofill of any kind; `navigator.credentials.get`
(password/federated) resolves `null`, `store()`/`preventSilentAccess()` succeed; WebAuthn
`isConditionalMediationAvailable()` is false and conditional/ambient/passkey-upgrade requests
show no UI (they stay pending until aborted); WebAuthn Signal API is a no-op; GPM passkeys and
password credentials never appear in the WebAuthn dialog; CDP `Autofill` domain is gone; HTTP
auth dialog never pre-fills or saves; no "Import bookmarks and settings" (menus, first run,
initial-preferences import keys ignored); actor login/form-filling/OTP actions return
unsupported and critical-action logging is a no-op; FedCM auto-reauthn is gated only by its
content setting; Clear browsing data's passwords/autofill checkboxes have no counters; Gemini
anti-scam metadata no longer reports form-field types.

## Test target removal (fork commit 13, 2026-10-05) — `scripts/prune-tests.py`

User decision: remove tests wholesale (DEEP-FORK: only `chrome` must build). Why wholesale: about
1,600 test files were already broken. Only ~400 of those broke from feature removal; the other
~1,000 broke because the dead-files prune (commit 5) deleted test helpers the chrome target never
reads, such as `extension_builder.h` (used by 217 tests).

Scope: chrome, components, content, extensions, services, ui, device. Kept: 123 testonly targets
that blink/cc/net/headless test targets still use, and files the chrome build reads.

Manual fixes: unused GN variables; content_shell's Mac bundle block; the
`web_ui_mojo_test_resources` grit; root `gn_all` deps.

Mistakes caught on the way:
- Deleted `.gitignore` files un-ignored CIPD dmg test data, which `git add -A` then staged.
- Submodule gitlinks were deleted.
- A read-only CIPD `BUILD.gn` was overwritten (reconstructed by hand; `gclient sync` restores it).

The build was green after rebuilding mtime-touched files; the smoke test passed.

## Cleanup sweep 2 (fork commit 14, 2026-10-06) — `prune/policies-sweep2.txt` + scripts

Reports: `_docs/agent-briefs/sweep2-{scout-report,surgery-brief,report-C,report-W}.md`.

Removed:
- 924 policy YAMLs for removed features (`scripts/prune-policies.py`; ids blanked as `N: ''`)
  and their C++ handlers/refs.
- 13,918 unused `IDS_*` messages and 34 emptied grdps (`scripts/prune-strings.py`), incl.
  platform-off ones; `<part>` and `.gritdeps` lines fixed.
- Dead `webui_url_constants`, 11 empty GN targets, `ui/webui/profile_helper`, StrikeDatabase,
  the cross-device theme flag, 237 flag descriptions, 456 stale flag-metadata entries, the AI
  settings page + `experimentalAiData` API, `kDeletePasswords`/`kDeleteFormData` prefs, dead
  loadTimeData keys and icons (settings, history, side panels).

Build: one incremental `-k 0` build at `-j 12` (~2.9k steps, 11 min), 0 FAILED.

Runtime fixes (both bugs came from earlier batches; the extended smoke test found them):
- `FluentLanguageModel::GetLanguages()` was stubbed to `{}` in batch A (it read translate's
  never-translate list). Read Anything calls `.front()` on it and aborted (libc++ hardening).
  It now returns the accept languages.
- `ExtensionMojoBinderRegistryFactory` was only registered via `DependsOn()` from the
  contextual-tasks (A) and AIM-eligibility (B1) bridge factories. Extension service worker
  startup hit the late-registration DCHECK. Now registered in
  `extensions/browser/core_browser_context_keyed_service_factories.cc`.

Smoke test: 49 pages without JS errors (list extended with site settings, search engines,
languages, performance, reset, history/grouped, reading list, Read Anything, policy,
management, components), `Target.createBrowserContext` works, clean `Browser.close`, no FATAL.

## Linux restore (fork commit 15, 2026-10-06) — `scripts/linux-*.py`, `docs/LINUX.md`

Squash of `ac/linux` (7 WIP commits; the Mac session on the Mac, the Linux session on the build host). Workflow and
scripts: `docs/LINUX.md`.

- 2,160 files a Linux chrome build reads, minus removed features; gn gen fixes; restored test
  targets removed again. Build-driven: headers via generated code / typemaps / other-platform
  `#if`s, ~110 Linux strings under their upstream `<if>` stacks (`restore-strings.py`,
  `grd-if-check.py`), Floss fake clients, `ui/gtk/log_noop.h`, `apps/ui/views`, chrome://sandbox.
- Linux remnants of removed features dropped (web-app shell integration, Aura bookmark drag,
  create-app-shortcut dialog, appmenu profiles submenu, SpellcheckLanguage policy handler, removed
  side panels in the code-cache map).

Build: Linux first `-k 0` build ~53k steps, 234 min at `-j 12`, 67 FAILED → fixed in 3 incremental
rounds. macOS incremental at `-j 6`.

Runtime fix: `ExtensionConfigMapFactory` was only registered via `DependsOn()` from the removed
contextual-tasks/AIM bridges (same class as sweep 2's `ExtensionMojoBinderRegistryFactory`, which
had been missed); the first extension frame FATALed. Now registered in the core factories. Both
were already broken on macOS at commit 14 (the commit-14 smoke test didn't load an extension frame
early enough to hit it).

Smoke: macOS 50/50, Linux headless + WSLg X11 + Wayland 50/50, sandbox adequate, clean close.
Not covered: GTK/portal file dialogs (manual), dbus appmenu (no registrar in WSLg), custom frame on
GNOME/KDE. Upstream bug noticed: `read-anything-side-panel` loaded as a plain tab segfaults.

## Agent control without prompts (fork commit 16, 2026-10-06) — `scripts/check-automation.mjs`

The goal: agents (e.g. chrome-devtools-mcp) connect without any approval and the browser never
shows "Chrome is being controlled by automated test software"; the built-in MCP server's
authentication will be the safety measure later.

- `RemoteDebuggingServer::Start()` (was `GetInstance()`): HTTP server always on, localhost only,
  `--remote-debugging-port` or 9222 with a free-port fallback; `DevToolsActivePort` always written
  to the user data dir; pipe handler with `--remote-debugging-pipe`. No policy / default
  user-data-dir gate. WebSocket origin check (`--remote-allow-origins`) unchanged.
- Approval mode gone: `kDevToolsAcceptDebuggingConnections` disabled (chrome://inspect toggle
  hidden), `DevToolsConnectionDialog` + `DevToolsRemoteServerInfobarDelegate` deleted,
  `ChromeDevToolsManagerDelegate::AcceptDebugging`/`SetActiveWebSocketConnections` overrides
  removed (content keeps its defaults).
- Infobar gone: `AutomationInfoBarDelegate`, its migrated-infobar spec, the startup trigger;
  `Emulation.setAutomationOverride` is a no-op. `--enable-automation` still suppresses the other
  startup infobars.
- `Navigator::webdriver()` returns false (content's AutomationControlled mappings untouched).
- `RemoteDebuggingAllowed` policy deleted (`prune/policies-automation.txt`), its pref stays
  registered (default true) for inspect_ui/devtools metrics readers.

Verified: macOS + Linux builds green; `check-automation.mjs` (no flags → port answers,
DevToolsActivePort, no approval, webdriver false before/after override, no infobar by UI height,
chrome://inspect clean); second instance falls back to a free port; Linux WSLg X11 window capture
shows no infobar; smoke 50/50 both platforms.
Gotcha: a running Google Chrome with remote debugging enabled holds 9222; the fork then picks a
free port, so read `DevToolsActivePort` instead of assuming 9222.

## Batch B2d (fork commit 17, 2026-10-07) — manifests `prune/b2d.txt` + `prune/b2d-policies.txt`

Decisions (B2d scout Q&A): no Google account sync, no incognito, no guest or system
profile; agents get isolated contexts from storage partitions instead (`docs/MCP.md`).
`chrome.storage.sync` stays as a local-only area. 4 Sonnet surgery agents (A1 profile core /
prefs / IdentityManager / wiring, A2 components + non-UI sync consumers, A3 extensions /
enterprise / OTR-loop services, A4 browser UI / policy / WebUI). 1,554 files changed, −151k lines;
335,326 tracked files.

Deleted: `components/sync` (except `syncer::StringOrdinal`), `components/sync_preferences`,
`chrome/browser/sync`, all data-type bridges (history + journeys sync, extension sync,
storage.sync processors, theme syncable service, security events, account settings, desks
storage, family link controller, SB sync observer); reading list everywhere (components,
chrome, extension API, side panel, `chrome://read-later`, menus); `WebHistoryService`, tailored
security, `gapis`, `UnifiedConsentService`; trusted vault (components, chrome, renderer
extension) and `device/fido/enclave`; OTR profile impl, `IncognitoModePrefs`, incognito policy
handlers, incognito/guest NTP; guest/system profile APIs; IdentityManager
`GaiaCookieManagerService`, `AccountsCookieMutator`, OAuth multilogin, token binding;
11 policies (SyncDisabled, SyncTypesListDisabled, RoamingProfile*, Incognito*,
MandatoryExtensionsForIncognitoNavigation, BrowserGuestModeEnforced, BrowserAddPersonEnabled);
17 flags.

Kept: `Profile::IsOffTheRecord()`/`IsIncognitoProfile()` (return false; 650+ callers) and the
`ProfileSelections` builder API; `IdentityManager` core (primary account, token service, account
tracker), `GetAccountsInCookieJar()` (empty, no network); pref-based URL-keyed consent;
`PrefRegistrySyncable` + `SYNCABLE_*` flags (profile prefs are a plain `PrefService`);
command/action/side-panel IDs and histogram enums.

How it went: scout → the decisions → manifests → `prune.py` + `prune-policies.py` →
`fix-gn-refs.py` → 4 agents with disjoint ownership and a shared brief → Linux build first
(green on `203c0e29b2`), Mac build later. Fixes after surgery:
Linux-only build errors (`android_rsa` include, sync pin reason, upgrade detector guest check),
`url_keyed_anonymized_data_collection.enabled` must stay registered (startup crash), and a
**shutdown `DanglingRawPtrDetected` trap** (pre-existing since commit 16):
`VisitedURLRankingServiceFactory` passed `TemplateURLService` to `SearchEngineURLStripHandler`
without `DependsOn(TemplateURLServiceFactory)`, so shutdown order freed it first (the ordering had
come transitively through a pruned factory).

Lessons: (1) when deleting factories, check every remaining factory that hands another service's
raw pointer to a member: missing `DependsOn` shows up only at shutdown, so the smoke test must
check the exit status (SIGTRAP = 133), not just the log; (2) Siso's first step count after a start
is before its up-to-date scan (34,689 → 1,902); wait ~30 s before judging a resume.

Behavior changes: `Target.createBrowserContext` errors (default context only, until the MCP
server's partitions); no incognito window anywhere (menus, AppleScript, `--incognito` ignored);
no guest/add-person; no reading list; Google sign-in may remain but never syncs; app menu has no
Bookmarks/Reading-list submenu; Manage Sync / Launch Incognito omnibox pedals gone; UKM consent is
driven by the MSBB pref only (no sync gate); extension `incognito` manifest key and APIs remain
but there is never an incognito profile; `chrome.storage.sync` is local-only.

Verified: macOS + Linux Dev builds green; CDP smoke clean on macOS and Linux headless / WSLg X11 /
Wayland (48/48), `check-automation.mjs` 7/7, clean `Browser.close` exit on both platforms.

## Batch B2b (fork commit 18, 2026-10-08) — manifests `prune/b2b.txt` + `prune/b2b-sp.txt`

Decisions (B2b scout Q&A, `_docs/agent-briefs/b2b-scout-report.md` section 10): delete user
education and feature engagement outright (no shim); remove `chrome.sidePanel` and then the whole side
panel framework; remove invalidation but **keep GCM + Web Push** (GCM starts lazily); remove the
experimental WebUI browser (off by default); delete on-device AI consumers; the orphaned
model-execution stack (`prune/b2b-4b.txt`) is deferred. Phase 1: 4 Sonnet agents (A1 profile/prefs/
binders/flags, A2 WebUI TS + WebUI C++, A3 components + non-UI services), then B1/B2 (views frame/
toolbar/tabs, rest of the UI shell); phase 2: S1 (views layout, browser window, color) and S2 (settings,
WebUI, devtools, webui_browser). 1,557 files changed (1,142 deleted), −178.6k lines; 334,184 tracked files.

Deleted: `components/user_education`, `components/feature_engagement` and every chrome/ UI consumer
(IPH, help bubbles, new badges, product-messaging queue in chip selector, `chrome://user-education-
internals`); side panel entries (history, history clusters, Read Anything + Read Aloud + reading mode
services, phrase segmentation, WASM TTS installer, About This Site, extension side panels) and
`chrome.sidePanel`; the side panel framework (`ui/side_panel`, `ui/views/side_panel`, loading
voter/policy, animations, material side panel color mixer, `web_view_side_panel_*`) and the
experimental WebUI browser (`ui/webui_browser`, its resources, renderer part, pak, devtools BrowserUI
target type); `chrome.gcm` + `chrome.instanceID` + `chrome://gcm-internals`; `components/invalidation`
and every policy/remote-commands invalidator + FM token uploader, SB notification telemetry, device
identity provider; on-device AI consumers (`chrome/browser/ai`, `on_device_ai`, Finds +
`chrome://finds-internals`, Gemini anti-scam, CSD intelligent scan, notification content detection);
24+ flags (IPH, read-anything, finds, antiscam, side panel flyover, …); 26 orphaned `IDS_*`.

Kept: GCM driver + Web Push (`PushManager.subscribe()` works, FCM endpoint; GCM checks in only when a
site subscribes), PDF viewer's in-page side panel, pinned toolbar actions, `ViewType::kExtensionSidePanel`
and histogram/menu enums, `IDS_SIDE_PANEL_TOOLBAR_BUTTON_CXMENU_PIN/UNPIN`, `components/surface_embed`,
`components/browser_apis/tab_strip`.

How it went: phase 1 built green on the Mac after two fixes (gcm custom bindings resource entry,
`ExtensionsToolbarDesktop::GetViewForId` restored). Phase 2 needed four leftovers (flyover flag
entries, `kSidePanelInset` case, webui_browser pak line, unused `inSidePanel_` TS6133) and one link
fix: `//chrome/browser/ui/views:find_bar_owner` had been linked only through webui_browser's deps.

Lessons: (1) removing ids from a low-level shared header (S1 deleted 2 entries from
`ui/color/color_id.h`) rebuilds most of Blink and content/ (~2 h); queue such edits with other
big changes or leave dead ids; (2) a `.grd` string prune regenerates `generated_resources.h` (~5k steps,
much of it restat-skipped); (3) when deleting a target, check whether it was the only dep path to a
still-used source_set (link errors show up only at the final link).

Behavior changes: no IPH/promos anywhere; no side panel (window contents use the full width; Settings
> Appearance has no side panel position, persisted `side_panel.*` prefs are ignored); no Read
Anything/Reading mode; no About This Site in page info; extensions can't use `chrome.sidePanel`,
`chrome.gcm`, `chrome.instanceID`; no policy invalidation (cloud policy refreshes on its timer only);
persistent web notifications skip the on-device content check; SB real-time lookups report
NOT_SUPPORTED intelligent scan; page action chips show immediately (no messaging queue); `BindAIManager`
drops the receiver (built-in AI APIs unavailable); no `chrome://webui-browser`.

Verified: macOS Dev build green; CDP smoke clean (51 pages, no JS exceptions),
`check-automation.mjs` 7/7, push subscribe OK, net-log without GCM/invalidation traffic at startup,
clean `Browser.close`. Linux (the build host `out/Dev`, no Linux-only fixes): headless / WSLg X11 /
Wayland smoke clean (48 pages each), push subscribe resolves (~30 s after launch), exit 0. Linux
net-log shows two startup `c2dm/register3` calls (PHONE_REGISTRATION_ERROR) + MCS login 401 before any
page subscribes: follow-up for the lean-startup goal.

## Batch B3 (fork commit 30, 2026-10-11) — manifests `prune/b3-{actor,frames-apps,sb}.txt` + `scripts/prune-locales.py`

Decisions (2026-10-11, scouts `_docs/agent-briefs/b3-scout-{actor,ask}.md`): UI locales en-US only; remove the
orphaned model-execution stack (`prune/b2b-4b.txt`), the Google `actor` framework (Shuttle's MCP doesn't use it), Chrome
Apps, the experimental frames, profile avatar/theme leftovers; Safe Browsing: only the cuts that are safe in mode 1, and
**SB defaults to off**. Sub-agents: 2 Sonnet scouts + 2 Sonnet surgery (S1 actor + shared hot files, S2 frames/apps/
profiles); the Mac session did locales, model execution, speech, SB, the sweep and the build fixes.

Deleted:
- **Locales**: `build/config/locales.gni` is en-US only; per-locale grit outputs and translations stripped, 3,027 `.xtb`
  files and the per-language Google ToS files deleted (`scripts/prune-locales.py`, rerun after each upstream merge,
  before `scripts/rebrand.py`; rebrand.py no longer remaps xtb ids). `scripts/clean-stale-lproj.sh` removes the stale
  `.lproj` dirs from existing out dirs (release-mac.sh calls it).
- **Actor**: `chrome/browser/actor`, `components/actor`, renderer tool executor/journal/page-stability monitor
  (`ChromeRenderFrame` tool methods), `chrome://actor-internals`, actor overlay + border + tab UI controllers, actor
  safety-list component, ScriptToolHost binder, 13+ actor flags, 9 `kColorActorUi*` color ids.
- **Model execution** (`build_with_model_execution=false`, `use_on_device_model_service=false`): on-device model
  service clients, model broker, model quality logging, model validator, on-device speech recognition (Gemini Nano /
  small-expert ASR installer; SODA stays).
- **Chrome Apps** (`enable_platform_apps=false`, `enable_hosted_apps=false`): `apps/ui/views`, `app.window`,
  `app.runtime`, `app.currentWindowInternal`, `fileSystem` APIs, app-window desktop capture, hosted-apps counter.
- **Experimental frames**: waap (InitialWebUI manager, window metrics, prewarm), WebUI toolbar (+ its code-cache pak,
  WebUI page-action/permission-chip views, `browser_apis` toolbar/controls), reload-button metrics.
- **Profiles**: avatar icon images, high-res avatar downloads, `ProfileThemeColors` API.
- **Safe Browsing**: `incident_reporting`, `extension_telemetry` (+ tabs/cookies API telemetry hooks), Mac signature
  evaluator, SB Android leftovers.
- **Sweep**: `prune-tests.py` (219 files), `prune-strings.py` (76 messages).

Kept on purpose: `services/on_device_model` (Blink's AI mojoms import its public mojoms; the service is unbuilt);
`chrome/browser/optimization_guide/model_execution/optimization_guide_global_state.*` (prediction manager for TFLite
models; on-device parts cut); `feature_registry/feature_registration.*` reduced to the GenAI policy/settings prefs
(`RegisterGenAiFeatures` from browser_prefs.cc); `chrome/browser/safe_browsing/suspicious_site_warnings` (wired into
page info); the `FeatureOptInState` enum (multistep filter); `TabAlert::kActor*` enum values (strings now Glic's);
the `ExtensionWebRequestReporter` binder (registered, drops the receiver: renderers still request it). Left dead for a
later sweep: ~60 `kGlicActor*`/`kActor*` and ~15 `kWebUI*`/`kInitialWebUI*` features in `chrome_features.{h,cc}`,
their flag descriptions, `theme_service.h` friend decls.

How it went: one Mac Dev `-k 0` build after surgery + fix rounds; Linux-only gn error
(`webui_toolbar_code_cache_resources.pak` in `chrome_paks.gni` under `enable_webui_generate_code_cache`). Gotchas
added to `docs/TOOLING.md` (prune-locales, what the on-device stack still feeds, renderer-requested interfaces,
fix-gn-refs on partly deleted dirs).

Behavior changes: UI is en-US only (`navigator.language` en-US); Safe Browsing off by default
(`safebrowsing.enabled=false`; can be enabled in Settings); no Chrome Apps / app windows; no actor (all "actor acting"
checks false; `window.open` never converts to a same-tab navigation); profile avatar index always 0, no profile theme
colors; Views toolbar only; fewer `chrome://flags` entries; extension telemetry and SERP FCP observer are no-ops; built-in
on-device AI / speech APIs unavailable.

Linux fix (the Linux session, `ac/prune-b3-linux`): the test sweep had deleted 78 Linux-only stub/fake sources that production
Linux targets compile (`ui/ozone` stub input controller/pixmap factory/overlay manager, x11 `hit_test_x11`, stub keyboard
layout engine, `fake_input_method_context`, `device/bluetooth/{dbus,floss}/fake_*`): restored. `prune-tests.py` now skips
files an enclosing BUILD.gn still names (its scan only sees the Mac's targets).

Verified: Mac release build (`out/Release`, official) green; Mac Dev green with the final args; fresh headless
profile: smoke-cdp (only the known createBrowserContext / Autofill.enable errors), check-automation 6/6, smoke-mcp ALL OK +
persist-check, smoke-session-cdp, smoke-agents-page 14/14, `navigator.language` en-US, no FATAL, clean `Browser.close`.
Linux (the build host `out/Dev`, headless): smoke-cdp 48 clean pages, smoke-mcp + persist-check ALL OK, smoke-agents-page 14/14,
en-US, no FATAL, clean exit.


## Fork commits 31-33 (2026-10-11): Linux release, open source, network mode

- **31 `612634a758`** Linux official release build (the Linux session, `ac/linux-release` squashed): `gn_all` skips
  `service_discovery_sniffer` without service discovery; `generate_permission_element_grd.py` handles zero translations
  (en-US-only UI makes an empty `MakeFixedFlatMap`, which can't deduce N; hits the Mac too on a fresh regen); drop the
  stale side panel code cache include in `webui_util_desktop.cc` (only `enable_webui_generate_code_cache` builds compile
  it); restore `sandbox/linux/suid/*` so `chrome_sandbox` ships as `chrome-sandbox` (Ubuntu 23.10+ AppArmor blocks
  unprivileged user namespaces).
- **32 `1f9522401f`** Open source: Shuttle README (Chromium's moved to README.chromium.md), LICENSE-SHUTTLE (BSD-3),
  SECURITY.md (GitHub private advisories).
- **33 `571c3a4668`** Network mode: `--shuttle-listen=<ip>` binds the DevTools/MCP server there
  (`chrome/browser/devtools/remote_debugging_server.cc` socket factories). Non-loopback peers must present the access
  token (`Authorization: Bearer` or `?token=`, stripped from the path before the handlers), checked in
  `ServerWrapper::CheckAccess` (`content/browser/devtools/devtools_http_handler.cc`); for them the token replaces the
  Host check, the Origin checks stay. Token: `chrome/browser/shuttle/network_access.{h,cc}` (`<udd>/ShuttleAccessToken`,
  0600, created on first use in `BrowserProcessImpl::CreateDevToolsProtocolHandler` under ScopedAllowBlocking, or
  `--shuttle-access-token`), handed to content via a new `DevToolsSocketFactory::GetAccessToken()` (no command-line switch,
  so it never shows in chrome://version). MCP `cdpEndpoint`/`cdpUrl` and the page-tools sidecar endpoint carry `?token=`.
  Behavior change: none without the flag.

Verified: Mac Dev + official `out/Release` green; `scripts/smoke-network.mjs` 18/18 on the Dev build and on the
notarized DMG app; smoke-mcp ALL OK and smoke-cdp clean without the flag. Linux (the build host official, from the tarball):
smoke-cdp 48 pages, smoke-mcp + persist ALL OK, smoke-agents-page 14/14, page tools, smoke-network 18/18, "adequately
sandboxed".

## Fork commits 34-35 (2026-10-11): v0.1.0 release docs

- **34 `0dcd561917`** README/SECURITY.md: 0.1.0 is a regular release, not a beta . Tag `v0.1.0` points here
  (binaries were built from 33; 34 is docs only).
- **35 `ae2d19c8bf`** README demo: the website hero clip as a GIF (`docs/shuttle/hero.gif`, 1280 px, 20 fps, 5.8 MB),
  replacing `demo.gif`. GitHub strips `<video>` with external `src`, so an inline player needs a GitHub user-attachments upload.

## Fork commit 36 (2026-10-12): v0.1.1 worker use-after-free fix

- **36 `84718de00b`** Fix a use-after-free when a session CDP client discovers a new worker (`ac/worker-uaf`,
  fast-forwarded). Worker and tab `DevToolsAgentHost`s start at refcount 0 and call `NotifyCreated()` from their
  constructor; with `Target.setDiscoverTargets` on a per-session CDP connection, `Target.targetCreated` reached
  `SessionCdpFilter::Owns()` synchronously, which took and dropped a temporary `scoped_refptr` via `GetForId()` and so
  deleted the half-built host (`MakeRefCounted` then AddRef'd freed memory). Crashed a user's Shuttle on shared workers
  and the reddit.com service worker. New `DevToolsAgentHost::GetWebContentsForId()` (no reference taken), used in
  `SessionCdpFilter::Owns()` and `SessionManager::FindTab()`. Rule: TOOLING gotcha "No `scoped_refptr` in DevTools
  target notifications". Behavior change: none.

Verified: Mac Dev build green; repro `/tmp/site-tools/uaf-repro.mjs` no longer crashes; smoke-mcp, smoke-session-cdp,
smoke-cdp clean.

## Fork commit 37 (2026-10-12): no 3-minute startup fence

- **37 `12988c4c14`** Enable `kImprovedStartupBestEffortDelay` by default (`chrome/common/chrome_features.cc`, "// Shuttle:"
  comment; root cause found by the Linux session). BEST_EFFORT and after-startup tasks are fenced until "startup complete", which
  Chrome marks when a visible tab reaches loaded-idle. Shuttle has no startup window (fork commit 22), so only the 3-minute
  failsafe released it: the first `delete-agent` after every launch took ~180 s (its reply waits on a BEST_EFFORT
  `BlockingObliteratePath`). The upstream feature stops waiting after 5 s without a visible tab (meant for the profile
  picker / Mac zero-window mode).
  Behavior change: work that used to wait ~3 min after launch now runs after ~5 s (or once the first visible tab is
  idle): pending agent deletes from the last run clear their partition dirs; StoragePartition GC/obliterate; Chrome's
  after-startup tasks (print backend service, media permission refresh, prerender prewarm, old blob dir removal, push
  messaging cleanup, downgrade cleanup); BEST_EFFORT UI/IO queues and ThreadPool jobs (history/DB cleanup). No UI change.

Verified: Mac `out/Release` (7 steps): first delete-agent 1.4 s after launch (was ~180 s), later ones 1-35 ms;
smoke-mcp ALL OK, smoke-session-cdp all ok, check-automation 7/7, worker UAF repro alive. Linux `out/Dev` (the Linux session):
first delete 179 s → 4.6 s, smoke-mcp, smoke-session-cdp, smoke-agents-page 14/14, smoke-cdp 48/48, UAF repro alive.

## Fork commit 38 (2026-10-13): Linux menu launch opens chrome://agents

- **38 `963fabcc82`** New switch `--shuttle-open-agents` (`chrome/browser/shuttle/switches.h`, GN target `//chrome/browser/shuttle:switches`,
  kept out of `chrome_switches.h` so it doesn't rebuild half the tree). With no URL arguments, `StartupTabProviderImpl`
  treats it as a command-line tab for `chrome://agents/` (chrome:// URLs passed as arguments are rejected by
  `ValidateLaunchUrlWebUnsafe`, so it can't be a plain argument). `PreEarlyInitialization` doesn't add
  `--no-startup-window` when it's set. The Linux desktop entry runs `shuttle --shuttle-open-agents %U`.
  Behavior change: a launch from the Linux app menu (and a menu launch while Shuttle already runs) opens a window with
  chrome://agents, like a Dock click on macOS. Terminal and agent launches stay windowless; links opened through the
  desktop entry still open the link only.

Verified: Mac Dev build (150 steps): fresh profile without the switch has no tabs; with it, `chrome://agents/`; a
second launch with the switch forwarded to a running browser opens `chrome://agents/`; smoke-cdp clean (known
`createBrowserContext` / `Autofill.enable` lines). Linux `out/Dev` (the Linux session, 3 steps): linux-smoke 48 clean x3,
linux-nsw-check unchanged in all modes; WSLg x11 + wayland: switch → agents window, switch + URL → URL only.

## Fork commit 39 (2026-10-14): menu relaunch reuses the agents tab

- **39 `76e495c1ef`** `StartupBrowserCreator::ProcessCommandLineWithProfile`: a forwarded `--shuttle-open-agents` launch with no
  URL arguments activates an open chrome://agents tab of the profile (and its window) and returns. It opens a new one
  only if there is none. Behavior change: a second Linux menu click no longer adds a duplicate agents tab (found by the
  Linux session on WSLg).

Verified: Mac Dev build: launch with the switch → agents; agent tab added; second launch with the switch → still
one agents tab, focused; second launch with switch + URL → URL only; smoke-cdp 48 clean. Linux: pending (the Linux session).

## Fork commits 40-42 (2026-10-14): Linux/WSL desktop behavior

- **40 `46479f1e55`** Linux: a person starting `shuttle` gets chrome://agents. `PreEarlyInitialization` adds
  `--shuttle-open-agents` when there are no URL arguments, a display (`DISPLAY`/`WAYLAND_DISPLAY`) and a terminal on
  stdin, and none of `--headless`, `--remote-debugging-pipe`, `--no-startup-window`, `--restore-last-session`. Programs
  (agents, scripts, Puppeteer) start it without a tty and stay windowless. The process singleton forwards a second
  launch before that code runs, so `ProcessCommandLineWithProfile` treats a plain forwarded launch as
  `--shuttle-open-agents` too (reuse/focus the agents tab); `--new-window` keeps the stock window (the desktop entry's
  "New Window" action now passes it).
  Behavior change: terminal launch on a desktop → agents window; a second `shuttle` while running → agents tab
  (was: New Tab window).
- **41 `b966481b3c`** WSL (kernel release contains "microsoft"): `GetCustomFramePrefDefault()` returns true. WSLg's Weston
  isn't a window manager Chrome knows, so the X11 default fell back to the system title bar: a light Weston frame that
  ignores dark mode, with the window as tall as the screen (bottom edge behind the taskbar). `DarkModeManagerLinux`
  reads the Windows app mode (`reg.exe query HKCU\…\Themes\Personalize /v AppsUseLightTheme`) on the thread pool, at
  startup and once a minute, and applies it like the portal's color-scheme (WSL has no settings portal). The user's
  explicit Light/Dark choice still wins.
  Behavior change (WSL only): Shuttle's own frame by default; follows Windows dark/light mode.
- **42 `9586a23162`** Linux: `SessionManager` holds a `ScopedKeepAlive` + `ScopedProfileKeepAlive` while any session is open
  (the profile one keeps the profile, and with it the sessions, from being destroyed with its last window). A
  `QuitWatcher` (GlobalBrowserCollection observer) drops both once `browser_shutdown::IsTryingToQuit()`, so menu Exit /
  chrome://quit still quits. macOS unchanged (AppController keeps the app alive; an extra keep-alive blocks Cmd-Q).
  Behavior change: closing the last window with an agent session open keeps Shuttle (and MCP) running; closing that
  session then quits it; with no session, closing the last window quits as before.

Verified: Linux `out/Dev` (MAGWIN): tty+display start → agents; no tty → windowless; `--headless` windowless; forwarded
tty / non-tty launch → reuses the agents tab; `--new-window` → New Tab; windowless start then tty launch → agents.
WSLg fresh profile: own dark frame, page dark (Windows in dark mode; winshot). Keep-alive: session open + windows
closed → alive (MCP 200), close-session → exit; session open + chrome://quit → exit; no session + windows closed → exit.
linux-smoke headless/x11/wayland 48 clean each, exit 0; linux-nsw-check x11+wayland clean; linux-mcp-smoke clean.
Mac Dev build: smoke-cdp 48 clean, smoke-mcp ALL OK. One flaky nsw-check x11 run hit a Browser.close hang (137)
right after a forwarded launch opened the agents window; not reproduced in 4 later runs.

## Fork commit 43 (2026-10-14..16): Chromium 155 merge (branch `sh/merge-155`, fast-forwarded into main)

Base moves from 154.0.8037.129 to **155.0.8059.80** (snapshot `359941b91f` on `chromium`). Merge `09d02349f3`:
12,877 modify/delete conflicts → deletion, 3 upstream deletions taken, 453 content conflicts keep the fork's removals
and additions. Follow-ups: `eb103744e8` gclient hooks (dangling DIR_METADATA mixins, `tast_control` only on
ChromeOS; first fork change to DEPS), `1bad6d0f6b` gn gen (910 upstream additions in fully removed dirs re-pruned,
dead deps, moved `ui` targets re-added), `86ad29b82d` prune-tests rerun, `009df56910`
`Profile::IsPrimaryOTRProfileWithRegularParent()` back (always false), `87590c4c62` build round 1 fixes.

Removed with the merge (`172d44b468`, manifest `prune/m155.txt`, Toby's calls): **browser_actuator** (Chrome's own
agent actuation service; Shuttle uses CDP/MCP), **critical_actions** (glic's critical-action store, linkouts,
internals WebUI; the history page shows no critical actions or Gemini links), **sync_tab_context** and the tab context
decryption token extension, **Journeys** (sync-only; history DB stays at version 70, existing DBs keep unused tables),
upstream's top-level **agents/** (Chromium coding-agent prompts; 2 gitlinks + DEPS entries), leftovers of
geic/ttc/indigo.

Later fixes on the branch: Mac-only build errors (`a0cd1a86d1`, `062af1f303`: Keystone promotion infobar gone with
`enable_updater=false`), `07023fcbd3` prune manifests re-run (11 upstream additions in other-platform areas; Linux-built
files, fcm and files referenced from other-platform branches stay).

Verified: Mac Dev build smoke-cdp, check-automation ×2, smoke-mcp + persist, agents-page, session-cdp, network all
green; Mac `out/Release` (official) built (7 h 19 min), smoke-cdp clean, signed + notarized DMG;
Linux `out/Dev` (MAGWIN) all smokes green.

## Fork commit 44 (2026-10-16): no renderer kill on setAppBadge / on-device speech

- **44 `bfd55b20e4`** Empty binders for `blink.mojom.BadgeService` and `media.mojom.OnDeviceSpeechRecognition` in
  `content/browser/browser_interface_binders.cc` (next to upstream's empty binders, "// Shuttle:" comment). Batch A
  (`d7b43186e8`) removed `chrome/browser/badging` with its binder and `c97374a5fc` the on-device speech binder, but
  Blink still exposes `navigator.setAppBadge`/`clearAppBadge` and `SpeechRecognition.available`/`install` to pages.
  A request with no binder is a bad message (`ReportNoBinderForInterface`), so the browser killed the renderer: a
  user's reddit.com/notifications tab crashed (minidump: `DumpWithoutCrashing` from `ReceivedBadMessage`). The speech
  callbacks get `WrapCallbackWithDefaultInvokeIfNotRun` (unavailable / false) in `speech_recognition_controller.cc`,
  so the promises settle when the empty binder drops the pipe. Headless keeps its own stub `BadgeService` (later
  `Add` wins). The other removed frame binders (SubApps, ModelBroker, translate, screen_ai, glic/geic) have no
  page-reachable caller. Behavior change: `setAppBadge` resolves and does nothing; speech `available()` →
  "unavailable", `install()` → false.

Verified: Mac `out/Release` (5 min, 2 compiles + link): headless fresh profile, `setAppBadge(3)`/`clearAppBadge()`
resolve, `available()` → unavailable, `install()` → false, tab alive, no crash events; smoke-cdp clean (known
`createBrowserContext` / `Autofill.enable` lines). Linux `out/Dev` (`d5c5b7bbec`, 28 steps): `setAppBadge`/
`clearAppBadge` resolve, `available()` → unavailable, `install()` → false, no renderer kill (localhost +
reddit.com/notifications); linux-smoke headless/x11/wayland 3×48 clean.

## Fork commit 45 (2026-10-16): agents can't steal focus

- **45** Agents switch tabs with `Page.bringToFront` (the bundled agent-browser does on every tab switch) and
  `Target.activateTarget` (its unresponsive-tab recovery). Upstream both end in `ActivateContents` → window
  `Activate()`, which on macOS activates the app: Shuttle jumped in front of the user's work while an agent ran.
  `SessionCdpFilter` now answers both for agent sessions (session and page endpoints) with success and calls
  `SessionManager::SelectTab`: the tab becomes active in its strip only if its window isn't the active one (never
  switches the tab the user is looking at), and the window and app are never activated. Agent tabs render while
  hidden anyway (capturer count, `session_manager.cc`), so the page stays `visible`. The browser-wide endpoint
  (`/json/version`) keeps upstream behavior. Ownership check unchanged: `activateTarget` on another session's tab
  still errors.

Verified: Mac `out/Release` (107 steps, 3 min): headless and windowed (`open -g`), fresh profile: `bringToFront`
(child session ×3, page endpoint) and `activateTarget` ×3 return `{}`, tab stays visible, foreign tab refused;
windowed, the frontmost app stayed the editor throughout. Linux `out/Dev` (7 steps): same checks 10/10 headless and
X11 (WSLg), active window unchanged; linux-smoke 48 clean.

## Fork commit 46 (2026-10-18): agents keep session cookies across restarts

- **46** Agent partitions persist and restore session cookies (no Expires/Max-Age) across a browser restart, like
  the main partition with "Continue where you left off"; upstream turns both off for every non-default partition, so
  agents lost logins that use session cookies. Hook: `ProfileNetworkContextService::ConfigureNetworkContextParamsInternal`
  (on-disk branch only) calls `shuttle::ShouldPersistSessionCookies(profile, relative_partition_path)`
  (`chrome/browser/shuttle/agent_partition.cc`, own `agent_partition` source set, dep added to
  `chrome/browser/net:impl`). It maps the path back to the agent (`Storage/ext/shuttle-<id>/def`, the layout of
  `StoragePartitionImplMap::GetStoragePartitionPath`) and reads the agent's pref entry: default on, per-agent opt-out
  `persist_session_cookies: false` (MCP `persistSessionCookies` on `create-agent`/`update-agent`, shown in
  `list-agents`; toggle in the `chrome://agents` edit dialog). Read once per partition: a change applies at the next
  start. In-memory partitions and other partitions keep upstream behavior. Opting out deletes nothing; an opted-out
  agent's session cookies end with the browser (the cookie store drops them at the next load).

Verified: (pending build) smoke-mcp phase 1/2: session cookie survives the restart in `smoke-persist`, not in
`smoke-nopersist` (`persistSessionCookies: false`, its persistent cookie survives).

## Fork commit 47 (2026-10-18): V8 from github.com/shuttle-browser/v8 (no v8-version.h fanout)

- **47** `v8/include/v8.h` included `v8-version.h`, and nearly every Blink TU includes `v8.h`, so each V8 patch-level
  bump (most stable respins) recompiled ~6,700 files (155.0.8059.80→.85: 6,728 of 7,834 dirty CXX). The fork now
  takes V8 from `github.com/shuttle-browser/v8`: branch `upstream` = snapshot commits of upstream V8 (no history,
  same model as `chromium`), `main` = upstream + one commit that drops that include. Outside V8 only 3 files use the
  version macros (`V8_VERSION_STRING`: devtools_http_handler.cc, browser_handler.cc, version_ui.cc), all via
  `v8-version-string.h`, which includes `v8-version.h` itself; V8's `src/utils/version.cc` includes it directly, so
  code-cache/serializer version checks still invalidate. DEPS: `src/v8` URL + `v8_revision`, and the `v8` gitlink
  (`git_dependencies = 'SYNC'`). Review: `_docs/reviews/V8-FANOUT-2026-10-18.md` (private).
- **V8 bump on a respin** (`TOOLING.md` "Upstream merges"): snapshot the new upstream V8 on `upstream`, merge it into
  `main` of shuttle-browser/v8, point DEPS `v8_revision` + the gitlink at the merge. Existing checkouts: switch the
  `v8` remote to the new URL before the first `gclient sync` (else gclient moves `v8/` aside and reclones: every V8
  file gets a new mtime).

Verified 2026-10-19 (clean `out/Release`): a real content edit of `v8/include/v8-version.h` on a settled
tree rebuilds **16 steps** (50 s; the siso deps log lists 7 objects that read the header), not ~6,700;
`/json/version` "V8-Version" = 15.5.35.25. Notes: `touch` alone = 0 steps (siso hashes content) and siso `-n`
reports 0 steps even for real header edits, so measure with a real build (and a fresh edit: siso's local cache
replays outputs for content it has seen). A first attempt ran 19,570 steps: that build also re-ran gn after
`.gclient`/PGO pin changes made since the last `gn gen`; a settled tree (no-op build = 0 steps) is required.

## Fork commit 48 (2026-10-20): PGO profile pins back

- **48** `chrome/build/mac-arm.pgo.txt` and `chrome/build/linux.pgo.txt` restored from tag 155.0.8059.87. They were
  pruned by `88eb6fe43a` ("Prune directories the macOS build never reads"): with `chrome_pgo_phase = 0` nothing reads
  them. `chrome_pgo_phase = 2` (opt-in `config/args-lto.gn`) reads the pin via `tools/update_pgo_profiles.py`, and V8's
  `v8_enable_builtins_optimization` follows `chrome_pgo_phase == 2` (`v8/gni/v8.gni`). The profiles themselves come
  from `checkout_pgo_profiles = True` in `.gclient` `custom_vars` + `gclient runhooks` (Chrome's profile and V8's
  builtins profiles).
- **Keep them current:** at each upstream merge take both files from the new upstream tag (`git checkout <tag> --
  chrome/build/mac-arm.pgo.txt chrome/build/linux.pgo.txt`); a stale pin names a profile for another version.

Verified: official arm64 ThinLTO + PGO build of 155.1.1 (155.0.8059.87): smoke-all 9/9, Speedometer 3.1 +36.8 % vs
the plain release (`docs/BENCHMARK.md`).

## Fork commit 49 (2026-10-20..): Chromium 156 merge (branch `sh/merge-156`, in progress)

Base moves from 155.0.8059.87 to **156.0.8078.48** (Mac full stable 2026-10-20; Linux stable is .47). Snapshots on
`chromium`: `35e4fd23c3` (156.0.8078.36, parent the .87 snapshot `e40c7ff1b3`), `2ae8704e14` (156.0.8078.48).
Merge `d04dfef776` (.36): 14,050 modify/delete conflicts → deletion, 1 upstream deletion taken, 600 content
conflicts (1,324 hunks after the script) resolved by 6 agents; clean-merged upstream code in kept files that used
removed features (glic, AIM, ttc, skills, contextual tasks, actor) removed or stubbed. Respin merge `dce7bb6404`
(.48): 211 modify/delete, 4 content. V8 from shuttle-browser/v8 `94cea95873` (V8 15.6.75.19 + the v8.h patch);
PGO pins from the .48 tag; `config/mojom-salt.txt` MAJOR=156.

Follow-ups: `8d5d2e0a44` gn gen green (1,319 upstream additions in removed dirs; orphan deps of deleted test targets;
`components/cbor:cbor` and `components/web_package:mojom_mapped_types` back after the clean merge dropped them; new
upstream test targets; `ssl_config_overlay` back; theme sync files, `tab_search_bubble_host`, origin_gating
`task_policy_config` dropped; no side panel pak; `searchbox.mojom` without `show_aim_activity_link`),
`9a5c055434` prune manifests re-run (+20 new Android/Windows files, dead glic files, history platform handlers),
`f181f0a548` 14 strings back that kept code uses.

Pruned (Toby, 2026-10-21; `prune/m156.txt`): `child_module` (dynamic patching: Google-staged patched renderer
binaries; GlobalFeatures member, browser-client switch and renderer path cut, `GetChildProcessPath` back to 155's
form), `chrome/browser/origin_gating` (unreferenced), Enterprise Proxy (`enterprise_proxy = false` in
`args-common.gn`; `chrome/browser/enterprise/net` + `components/enterprise/net` + the error-page resources and 6
strings removed; unguarded uses cut in profile factories, tab features, HTTP auth coordinator, browser client, proxy
service factory/config monitor, managed browser utils; upstream's `#if BUILDFLAG(ENTERPRISE_PROXY)` blocks stay,
inert). Kept (Toby): ephemeral tab groups (tab focus mode), the app-menu notification section (update/global
error/default-browser rows), the kWebAuthFlow infobar-internals entry. Removed while fixing the builds:
the Gemini Enterprise settings policy handler (needed the pruned glic) and the unbuilt settings `geic_page`;
`chrome/browser/ttc`, `chrome/browser/selection`, `components/skills` are already gone.

Verified (2026-10-21): macOS arm64 release build + `smoke-all --with network,automation` 13/13 PASS (DevTools theming identical to 155); Linux x64 release build + package + headless `smoke-all` (incl. sandbox) PASS. Fixes after the first builds: see the `156 merge:` commits (dropped includes, `Register*Prefs`, `#endif`s, removed-feature uses, `saveGuestChoiceText`).

## Fork commit 50 (2026-10-29): agent tabs keep their storage across blank pages

- **50** A tab allocated without a url (blank) or navigated through `about:blank` left the agent's StoragePartition
  for the default one: a SiteInstance without a site got `SiteInfo(BrowserContext*)` (default partition), and the
  next navigation derived its SiteInstance's partition from it. Agents then shared cookies/localStorage with each
  other and with the profile. Fix in `content/browser`: `SiteInstanceImpl::CreateForUrlInfo` binds the
  BrowsingInstance to a fixed StoragePartition from the start (not only once a SiteInstance gets a site), and
  `SiteInstanceImpl::UnassignedSiteInfo` gives site-less SiteInstances of such a BrowsingInstance that partition
  (new `SiteInfo(BrowserContext*, const StoragePartitionConfig&)`). Upstream touch: `site_info.{h,cc}`,
  `site_instance_impl.{h,cc}`.
- Probe: `scripts/smoke-isolation.mjs` (in `smoke-all.sh`): blank-start agents see only their own storage, an
  `about:blank` hop keeps it.

Verified: macOS dev build, `smoke-all` 10/10 PASS (incl. isolation); the probe fails on 156.0.0 (2 of 4 checks).
Review: SH-Review adversarial review (after the merge, 2026-10-30), `_docs/reviews/REVIEW-fork50-agent-blank-isolation.md`:
no defects; coverage gaps noted (default-tab control, subframe/popup/error-page cases in the probe).

## Fork commits 51-52 (2026-10-30): group collapse works; agent tabs don't launch external apps

- **51** Clicking an agent's group header collapsed the group and re-expanded it at once (only the tab switch was
  visible): collapsing is a visuals change, `SessionManager::OnTabGroupChanged` took it for a rename/recolor and
  posted `RefreshGroups`, which re-applied name + color with the default `is_collapsed = false`. Now collapse-only
  changes are ignored, and `RefreshGroups` keeps the group's collapsed state. Own code (`session_manager.cc`).
- **52** A link to an external app (e.g. `atomicbi://`) in an agent tab raised Chrome's "Open app?" prompt, which
  agents can't answer and which swallowed every later real click in the tab. `ChromeContentBrowserClient::
  HandleExternalProtocol` now returns "handled" without a launch for agent tabs (`shuttle::IsAgentWebContents`,
  `agent_partition.cc`: the main frame's storage partition is an agent partition): the navigation is aborted
  without an error page, `VLOG(1)` logs the scheme. Normal tabs keep Chrome's prompt. Upstream touch:
  `chrome_content_browser_client.cc`, `chrome/browser/BUILD.gn` (dep on `shuttle:agent_partition`).

Verified: macOS dev build, `smoke-all` 10/10 PASS; 51 by hand (header click collapses and expands two agent
groups); 52 via the browser log (`--vmodule=*/chrome_content_browser_client.cc=1`): an unregistered scheme in an
agent tab logs the block and the page stays, in a normal tab Chrome's handler runs.
Review: SH-Review adversarial review (2026-10-30), `_docs/reviews/REVIEW-fork51-52-collapse-external-protocol.md`: no
defects; the `google-chrome://` path runs before the agent-tab guard; no automated external-protocol probe yet.

## Fork commit 53 (2026-10-30): pinned home tab

- **53** Every normal window of the Shuttle profile gets a home tab: `chrome://agents`, pinned at index 0. Design
  and Toby's decisions: `_docs/design-home-tab.md` (private).
  - Own code: `chrome/browser/shuttle/home_tab.{h,cc}` (WebContentsUserData marker, `IsHomeTab`) and
    `home_tab_manager.{h,cc}` (owned by `SessionManager`).
  - The manager watches the window collection and each window's tab strip. After the window's first tab it adds
    the home tab, or adopts a `chrome://agents` tab the window opened with (`--shuttle-open-agents`).
  - A window an agent's `AllocateTab` opened closes once only its home tab is left. Windows the user opened stay.
  - Updates are coalesced per window. While a tab drag holds the strip (`IsTabStripEditable()` false) they retry
    every 250 ms until the drag ends or the window is gone.
  - Adoption skips grouped and split tabs.
  - Guards, all in `TabStripModel` unless noted:
    - `IsTabClosable` is false for the home tab except during `CloseAllTabs()` (window close or quit). This covers
      the close button, Cmd+W, context-menu and group close, `window.close` and `Browser::CloseContents`, so also
      CDP `Target.closeTarget` / `Page.close` / `/json/close`.
    - `BrowserTabStripModelDelegate::CloseTab` refuses before the view starts its close animation.
    - Cmd+W on the home tab alone is a no-op (no pinned-tab toast).
    - It can't be unpinned (`SetTabPinnedImpl`) or moved (`MoveWebContentsAt`, `MoveSelectedTabsTo`). Other pinned
      tabs stay to its right (`ConstrainInsertionIndex` / `ConstrainMoveIndex`).
    - Its context menu disables close, duplicate, pin, group, split and move-to-window. `CanMoveTabsToNewWindow`
      also refuses it.
    - No drag that contains it: `TabStrip::MaybeStartDrag` (horizontal) and `TabDragHandlerImpl::InitializeDrag`
      (vertical/common tab strip). macOS has no per-tab detach veto, so the guard sits where the drag starts.
    - Never split:
      - `chrome::NewSplitTab` returns, and `IDC_NEW_SPLIT_TAB` is disabled while it is active.
      - `BrowserTabStripModelDelegate::NewSplitTab`, `TabListBridge::CreateSplit` (extensions `tabs` API) and
        `TabStripModel::UpdateTabInSplit` refuse it.
  - Restore: `ShouldTrackURLForRestore` drops `chrome://agents` (session service and TabRestore), and
    `PinnedTabCodec` skips it. Restored windows get a fresh home tab.
  - Upstream touch: `tab_strip_model.{h,cc}`, `browser_tab_strip_model_delegate.cc`, `browser_commands.cc`,
    `browser_command_controller.cc`, `views/tabs/tab_strip.cc`, `views/tabs/common/tab_drag_handler.cc`,
    `tab_list_bridge.cc`, `pinned_tab_codec.cc`, `sessions/session_common_utils.cc`.
- Probe: `scripts/smoke-home-tab.mjs` (in `smoke-all.sh`, plus `--after-restart` on the second launch):
  - one home tab per window;
  - the browser endpoint's three close methods leave it alive;
  - an agent window closes with the agent's last tab;
  - a user window keeps its home tab;
  - no duplicates after a restart.

Verified: macOS dev build, `smoke-all` 12/12 PASS (incl. home-tab, home-tab-restart). The agent-window close was
checked by a standalone probe run on a fresh browser; inside `smoke-all` the browser already has a window, so the
probe checks the joined-window case. CDP `Target.closeTarget` still replies `success: true` (Chromium's close is
fire-and-forget) while the tab stays (fixed in fork 55: it now replies an error).
Review: SH-Review adversarial review (2026-10-30), `_docs/reviews/REVIEW-fork53-home-tab.md`: request changes, three
P2 findings, all fixed in the commit:
- F1: the vertical/common tab-strip drag could detach the home tab into another window.
- F2: split creation bypassed the context-menu guard (keyboard command, extensions `tabs.split`, tab-strip service
  `ReplaceTabInSplit`; the link drop could hit a duplicate-index CHECK if the home tab showed another page).
- F3: the drag retry gave up after 30 s.
Re-review of the fixed commit: F1-F3 fixed for the reported paths.
The renderer context-menu "open link in split view" path needs a link in the home tab's page; `chrome://agents`
has none, and fork 54 keeps the tab on it.

## Fork commit 54 (2026-10-30): home tab is the only chrome://agents tab, gets group focus

- **54** Three changes:
  - `NavigateImpl` (browser_navigator.cc) handles navigations involving a window with a home tab. NEW_WINDOW,
    popups and off-the-record are left alone.
    - A navigation to `chrome://agents` switches to the window's marked home tab and loads the requested path or
      ref there. Chrome's SINGLETON_TAB URL match isn't used: it starts at the active tab, so an ordinary
      `chrome://agents` tab could win. With no target window, the most recently active window with a home tab is
      used. Navigations from agent tabs (`shuttle::IsAgentWebContents`) are left alone, so an agent never switches
      the user's active tab.
    - CURRENT_TAB and NEW_SPLIT_VIEW navigations from the home tab to other URLs (omnibox, link drop) open a new
      foreground tab.
    - A navigation that bypasses `Navigate()` (CDP `Page.navigate` from the browser-wide endpoint) is sent back to
      `chrome://agents` by the home-tab marker, now a WebContentsObserver (`home_tab.cc`).
  - Focus on collapse: `TabStripModel::GetNextExpandedActiveTab(group)` returns the home tab.
  - Focus on close:
    - `CloseAllTabsInGroup` activates the home tab before the group's tabs close. They close one by one, so the
      next-tab rule only sees one at a time and could pick an opener outside the group.
    - `SessionManager::Close` does the same when the active tab belongs to the closing session.
    - `DetermineNewSelectedIndex` picks the home tab when the closing block takes the rest of a group (its last
      tab).
  - Upstream touch: `browser_navigator.cc`, `ui/navigator/BUILD.gn` (deps on `//chrome/browser/shuttle` and
    `:agent_partition`), `tab_strip_model.cc`.
- Probe: `smoke-home-tab.mjs` steps 5-6:
  - `Target.createTarget chrome://agents/` adds no second agents tab;
  - with an ordinary `chrome://agents` copy active, it returns the home tab's target;
  - `Page.navigate` away is undone.

Verified: macOS dev build, `smoke-all` 12/12 PASS. Group focus on collapse/close needs the tab-strip UI: manual
check by Toby (2026-11-02: works; drag, unpin, close and Cmd+W on the home tab do nothing).
Review: SH-Review adversarial review (2026-10-30), `_docs/reviews/REVIEW-fork54-home-tab-nav.md`: request changes, two
P2 findings, both fixed in the commit:
- an active ordinary `chrome://agents` tab won the URL match;
- per-tab group closing could pick an opener outside the group.
Re-review of the fixed commit: both findings fixed, no further blocker. If a tab's beforeunload cancels the group
close, the home tab stays selected (focus moves when the close starts).
Known limits: the bounce leaves a history entry; an ordinary `chrome://agents` copy can still be made with CDP
`Page.navigate` on a normal tab (the switch ignores it).

## Fork commit 55 (2026-11-02): CDP close of the home tab replies an error; Shuttle icon on chrome://agents

- **55** Two changes, no `content/` code:
  - CDP close guard. `Target.closeTarget` and `Page.close` on the home tab used to reply `success: true` while
    the tab strip kept the tab (Chromium's close is fire-and-forget), so a CDP client (Playwright, Puppeteer)
    thought it was gone.
    - Chrome's own DevTools handlers now take both commands (`inspector_protocol_config.json`):
      `TargetHandler::CloseTarget` and `PageHandler::Close`.
    - For the home tab (`shuttle::IsHomeTab`) they reply the error "The home tab closes only with its window".
    - Every other target falls through (`Response::FallThrough()`) to content's handler, which runs as before.
    - `/json/close` (HTTP, in content) still answers "Target is closing"; the tab stays.
  - Icon: `ChromeWebUIControllerFactory::GetFaviconResourceBytes` returns the Shuttle mark for `chrome://agents`:
    1x `IDR_PRODUCT_LOGO_16`, 2x the 1x file of `IDR_PRODUCT_LOGO_32` (a real 32 px PNG on every platform). The page
    had no icon. The factory path gives the icon without a load and also serves history and tab search.
  - Upstream touch: `devtools/inspector_protocol_config.json`, `devtools/protocol/{target,page}_handler.{h,cc}`,
    `ui/webui/chrome_web_ui_controller_factory.cc`, `ui/webui/BUILD.gn` (dep on `//chrome/browser/shuttle`).
- Probe: `smoke-home-tab.mjs`:
  - step 2 expects the exact home-tab error from `Target.closeTarget` and `Page.close`;
  - step 5b checks that `Target.closeTarget` still closes an ordinary tab (the fall-through);
  - step 7 checks the icon's pixel size per scale via `chrome://favicon2` (16 px at 1x, 32 px at 2x).

Verified: macOS dev build, `smoke-all` 12/12 PASS (incl. the new checks); Toby saw the Shuttle icon on the home tab.
Review: SH-Review adversarial review (2026-11-02), `_docs/reviews/REVIEW-fork55-home-tab-cdp-close-icon.md`: one P2,
fixed in the commit:
- Linux has no 2x `product_logo_16`. Its 200% pack entry is the 16 px file plus a GRIT scale marker, which the
  raw-bytes path doesn't apply, so the 2x favicon was a 16 px PNG advertised as 32 px. 2x now loads
  `IDR_PRODUCT_LOGO_32` at 100%.
No close-dispatch defect: SH-Review traced browser, page, tab, flattened and untrusted auto-attach sessions, OOPIF and
worker targets; every reply is single, and ordinary closes reach content unchanged. Noted, not a defect: an
untrusted client naming an inaccessible home target gets the home-tab error instead of "not allowed".
Re-review of the fixed commit: P2 resolved (`IDR_PRODUCT_LOGO_32` has no Linux override; its 1x file is a real
32 px PNG), no further finding. Desktop registers only 1x/2x resource scales; a future 3x would need its own asset.


## Fork commit 56 (2026-11-03): session lifetime guards

- **56** Agent sessions no longer leak tabs or stay open forever (backlog item 3, plan
  `docs/plans/CDP-TAB-GUARDS.md`). All code is in `chrome/browser/shuttle/`; no upstream file is touched.
  - Tabs a session's CDP connection made with `Target.createTarget` close when that connection ends
    (`SessionCdpFilter` records them in `created_`; its destructor posts `SessionManager::CloseCreatedTabs`, skipped
    while the browser quits). Tabs from `allocate-tab`, and popups, stay with the session.
  - Idle timeout: a session closes after `idleTimeoutMinutes` without activity. The default is 30 min, or the value of
    `--shuttle-session-idle-timeout=<minutes|Ns>`; `0` = never. Sessions opened for the user (`OpenTabForUser`,
    `AdoptTab`) have no timeout. A 5 s timer checks only while some session has a timeout.
    - Activity: a CDP client message on the session endpoint, an MCP tool call naming the `sessionId` or one of its
      tabs' `targetId`, and a switch to one of its tabs.
    - A session tab that is the active tab of the active window when the timeout hits counts as activity.
  - MCP: `open-session { idleTimeoutMinutes }`; its reply adds `warning` + `openSessions` when the agent already has
    open sessions. New tool `update-session { sessionId, idleTimeoutMinutes }`. Session descriptions add
    `lastActivityAt` and `idleTimeoutMinutes`.
- Probe: `smoke-tab-guards.mjs` (own launch in `smoke-all` with `--shuttle-session-idle-timeout=8s`): createTarget
  tab closes with its connection, allocate-tab tab and session stay; second-session warning; MCP activity keeps a
  session open, an idle one closes with its tabs; `update-session` validation and `0`.

Verified: macOS dev build, `smoke-all` 14/14 PASS. Manual: the agent-browser sidecar creates no targets; killing its
MCP process and daemon and restarting it with a page tool closed no tab.
Review: SH-Review adversarial review (2026-11-03), `_docs/reviews/REVIEW-fork56-session-lifetime.md`: three P2s and
one P3, all fixed in the commit:
- A `beforeunload` dialog could keep a tab whose session was already gone (idle close, close-session), or a
  connection's created tab. These closes now discard the tab (`DiscardTab` = `DetachAndDeleteWebContentsAt`, no
  unload handlers); `release-tab` still closes ordinarily.
- A long running tool call (e.g. `wait-for` of 2 min on a 1 min timeout) was cancelled by the idle close. A call naming
  a session now counts as activity until it answers (`BeginWork`/`EndWork`, ended by a `ScopedClosureRunner` even if
  the callback is dropped). A single long raw CDP command still doesn't count (documented in MCP.md).
- `--headless` windows are "active" with no one looking, so the in-front-of-user check now returns false there.
- `created_` kept every target id the connection ever created. It now drops ids on `targetDestroyed` and prunes closed
  tabs on each `createTarget`.
Also: `CheckIdle` skips while the browser quits and looks sessions up with `find`; `:impl` depends on `:switches`
(`gn check`). Documented, not changed: an expired session leaves its external CDP sockets open (targets detach).
Probe additions: wait-for longer than the timeout, `beforeunload` on both close paths, headless activated tab; tab
existence checked on `/json/list`.

## Fork commit 57 (2026-11-04..): Chromium 157 + 158 merge (branch `sh/merge-157`, in progress)

- **57** Merge of Chromium 157.0.8103.39 (log in the private merge notes) plus the m157 prune
  (`prune/m157.txt`, Toby's calls 2026-11-04..06):
  - **Wave A** (`5b984cc1ed`): Platform Runtime / request-header-integrity, history clusters leftovers, VR browser
    side, vertical tabs, picture-in-picture browser UI, site token provider.
  - **Wave B batch 1** (`0ff02c9d57`): optimization_guide (kept: the CDP `Page.getAnnotatedPageContent` path and the
    TFLite op resolver), page content annotations, permission prediction (also the crowd-deny / abusive-origin quiet
    UI), omnibox ML scoring + on-device tail model, multistep filter, page image service, v8 compile hints (chrome
    side), segmentation platform, visited URL ranking, language-detection model service (blink's LanguageDetector
    reports "unavailable"), supervised users / Family Link. Behaviour: no client-side phishing model (URL checks stay),
    heuristic omnibox scoring, local loading predictor, no child accounts, FedCM passive volume default.
  - **Wave B batch 2** (`ea240ae0b7`): enterprise connectors (content analysis, real-time URL checks, event
    reporting), enterprise/cloud reporting, device trust + device signals, DLP / data controls / data protection,
    watermarking, Isolated Mode, client certificate provisioning, platform auth (SSO), idle timeout actions, profile
    management, network header injection, cache encryption, enterprise groups/webstore, connectors-internals and
    watermark WebUIs, enterprise extension APIs; cloud policy (CBCM + enrollment dialog, DM server client,
    user/machine/profile cloud policy, component cloud policy, remote commands, invalidation); `components/reporting`
    (encrypted reporting); 49 policies (`prune/policies-m157-enterprise.txt`). Kept: local/platform policy,
    chrome://policy, chrome://management (generic disclosure), ProfileIdService (same device id as before).
    Behaviour = no admin configured anything: default-allow for clipboard, drag-drop, print, file pickers,
    screen/tab sharing; downloads get the plain Safe Browsing verdict (**no cloud deep scanning, including the
    consumer Enhanced Protection "scan this file" prompt; download feedback no longer uploads**); profiles are
    never cloud managed; cloud-only policies can't be set.
  - Follow-ups: `cd02980136` restores `color_change_listener/resources.grdp` in `ui/webui/resources:build_grd` (the
    merge kept the dep but lost the grdp entry when upstream moved it into the `!is_ios` block, so
    `chrome://resources/cr_components/color_change_listener/colors_css_updater.js` was missing and
    chrome://management + chrome://certificate-manager rendered blank); `4aa1e3568f` drops 260 `flag-metadata.json`
    entries (+7 never-expire entries) for flags no longer in `about_flags.cc`.

- **158** (Toby 2026-11-06: straight on, one PR): merge of Chromium 158.0.8127.18 (`7eb0c2ebb4`, V8 15.8.62.9) into
  this branch; follow-ups: rebrand strings, gn fixes (`51a046a78e`, `d8557d9b2c`), build round 1 (`3b1b352eb9`).
  Removed with it: upstream's new NTP component extension (`new_tab_page_extension`, the fork has no NTP), the AIM/NTP
  component-extension installer, views examples, composebox / contextual search / contextual tasks leftovers.
  Certificate manager: a loader-less client cert source answers an empty list (`bf32255f67`, SH-Review P2).
  Build to green (`817508f0fe`): upstream 158 code in kept files that called removed features was cut or the fork's
  pre-merge version restored (web-app app-shim notification permission, device API web-app trust, devtools web-app
  capture, user-education badges + the tab-group focus IPH controller, HaTS surveys (scheduled restart stubbed,
  suspicious-site warning), sync / sync_file_system backend, supervised-user download filter, enterprise proxy
  affiliation helper (inlined into `proxy_override_rules_policy_handler.cc`), Indigo context-menu item, child_module,
  site token provider metrics, screen_ai PDF OCR, vertical-tab layouts and organizer embedding, NTP instant process /
  new-tab-page allowlists, initial-WebUI fonts, actor file upload backend, remote-actor credential sharing and
  autofill OAuth2 flags). Top Chrome WebUI shared profile: `TopChromeWebUIProfileImpl` deleted (an OTR profile
  without an original profile; the fork has no OTR profiles), `webui::` API stubbed to the user profile, so
  `kTopChromeWebUISharedRenderer` has no effect. Organizer action keeps the fork's View/Hide Organizer label. Merge
  damage fixed: nested infobar strings in `generated_resources.grd`, orphan fragments in `flag_descriptions.h`,
  unbalanced `#if` in `device_service_impl`, TabFeatures lost the session/zoom/infobar helpers (startup crash).
  Pruned (`67f0f10273`, Toby 2026-11-06): `chrome/browser/text_detection` + `enable-text-detection-api` (needs
  screen_ai), Settings Search 2026 (`chrome/browser/ui/webui/settings/search` + mojom, search tag strings,
  `plural_string_provider`), the tabs-from-other-devices side panel (references), `contextual_tasks_private`
  (references). Kept on purpose: scheduled restart, tab-group focus toasts, history time/device filters,
  organizer-panel segmentation, window.open split tab, infobar count pill, persistent widget API, page-colors
  settings. Behaviour (OK'd by Toby): no crowd-deny / abusive-origin quiet permission UI, no consumer cloud deep
  scanning.

Verified: macOS dev build (158) green, `smoke-all` 14/14; chrome://management, certificate-manager, history,
settings privacy/security, agents and version render without console errors; Linux `gn gen` +
`check-ninja-inputs` green (dev and release configs). SH-Review of the 158 merge: no P0-P3 in the highlighted paths
(broad hunk audit not complete). Open: Linux 158 release build.

## Fork commit 58 (2026-11-06): page tools: snapshot filter, covered-click retry, save-text

- **58** (`2528fcbb8c`, on `sh/merge-157`) Three page-tool improvements from SWP-Lead's Stripe onboarding run
  (all in `chrome/browser/shuttle/page_tools.cc` + `config/agent-browser-tools.json`):
  - `snapshot { filter }`: case-insensitive regex; keeps matching lines with their ancestors and children. Searches
    the full tree (text too) unless `interactive` is set (agent-browser's default snapshot is interactive-only).
  - `click` / `dblclick` / `hover`: when agent-browser reports the element "is covered by" another, scroll it into
    view and retry once; the result says "(Was covered: scrolled into view and retried.)".
  - New tool `save-text { selector, regex?, to: file|clipboard, name? }`: writes an element's text (e.g. a one-time
    API key) to `<profile>/shuttle/secrets/<agent>/<name>.txt` (dir 0700, file 0600) or the clipboard (marked
    confidential) and returns only its length and a 12-hex SHA-256, so the secret never enters the agent's context.

Verified: macOS dev build, by hand through MCP (filter on headings and text, a button under a fixed bottom bar, file
modes, clipboard content, hash), `smoke-all` 14/14. Review: SH-Review 3 P2s (save-text followed links and truncated
existing files, ignored chmod failures, forwarded sidecar error text) fixed in `8b61c68bd3`: private dirs opened with
`O_NOFOLLOW` (owner + mode checked), a new `O_EXCL` 0600 file renamed over the destination, any permission failure
fails the call, errors never carry sidecar text, the clipboard write commits before success. Clipboard
"confidential" is honoured on macOS only (Linux Ozone ignores it; the tool description says so). Re-review: the
error-text and permission/inode P2s closed; the ancestor P2 (a pre-placed `<profile>/shuttle` symlink) fixed in
`34d4ae3d33` (the profile dir is the anchor, `shuttle/` is opened like `secrets/<agent>`), verified by hand on 158
(symlinked `shuttle/` → error, nothing written through it); SH-Review: all three P2s closed. Follow-up (2026-11-07,
branch `sh/states-dir`): `state-save` / `state-load` check `shuttle/states/<agent>` the same way on every call (profile
dir anchor, `OpenPrivateDir` per component, error on failure); the sidecar no longer creates it with
`base::CreateDirectory`. Verified by hand (dirs 0700, save/load work, a symlinked `states/` → error, nothing written
through it); SH-Review: clean (directory traversal only; agent-browser still opens the final `.json` by path). Open:
the sidecar socket dir `<tmp>/acab/<session>` sits in the shared `/tmp` on Linux.

## Fork commit 59 (2026-11-07): throwaway agents

Nothing removed. New: `create-agent { throwaway: true, idleMinutes? }` (plan `plans/THROWAWAY-AGENTS.md`, maintainer's
decisions 2026-11-07).
- `ProfileRegistry`: throwaway entries in memory only (never in prefs), generated `tmp-<12 hex>` ids never reused in a
  run, in-memory `StoragePartition`; delete = `ClearData` + remove `shuttle/secrets/<id>` (opened without following
  links) + the partition's GPU shader caches under `Storage/ext/shuttle-tmp-<id>` (Chromium writes those even for
  in-memory partitions); leftovers of all throwaways are removed at startup.
- `ShuttleService`: expiry timer while throwaways exist (10 s; timeout/4 with `--shuttle-throwaway-idle-timeout=<n>s`
  for probes), cap `--shuttle-max-throwaway-agents` (default 50, 0 = off), `DeleteAgent` shared with `delete-agent`.
- `SessionManager`: `LastActivityOf` / `IsAgentBusy`; a closing session touches its throwaway agent.
- `agent_partition.cc` / `IdForConfig`: an in-memory partition counts as an agent's only for `shuttle-tmp-` domains
  (external-protocol block and home-tab navigation rule apply to throwaway tabs too).
- MCP: `create-agent` / `update-agent` / `list-agents` fields; `state-save` / `state-load` refused for throwaways.
- `chrome://agents`: "Temporary" chip with the expiry in its tooltip; the edit dialog hides avatar and cookie settings.
- Probe `smoke-throwaway.mjs` (own launch in `smoke-all`).
- SH-Review (post-merge, 2026-11-07): one P1 (ids `tmp-*` were valid for persistent agents before: startup cleanup and
  the in-memory switch hit existing ones) and three P2s (startup cleanup races a new throwaway; partition-dir cleanup
  follows a symlinked `Storage`/`ext`; a save-text write already posted can recreate `secrets/<id>` after deletion).
  Fixed in `50f2c9ad5c` (PR #25, SH-Review re-review clean): throwaway-ness is the registry entry, not the prefix
  (PartitionConfig by `IsThrowaway`; IdForConfig / IsAgentWebContents accept on-disk `tmp-` configs, in-memory only for
  `tmp-`; the state-path refusal asks the registry); the startup cleanup skips ids in prefs, runs on the registry's file
  sequence, and `create-agent { throwaway }` is refused until it ran; partition dirs are deleted fd-anchored
  (`OpenOwnDir` per component, `DeleteTreeAt` relative to opened dirs, links unlinked); save-text writes go to the
  same sequence after an `Exists` check, so a throwaway's cleanup runs after its last write. Probe: startup checks on a
  profile seeded by `smoke-throwaway-seed.mjs` (legacy `tmp-legacy` agent kept, stale files removed, links removed as
  links). Shipped in 158.0.0.

## Fork commit 60 (2026-11-10): screenshot scale, agent-browser 0.41.2

Nothing removed. Issue #27: the `screenshot` page tool returned device-px PNGs (2x on Retina, 4x the pixels), while
`capture-tab` already captured CSS px JPEG.
- `screenshot` takes `scale` (`css` default, `device`) and `maxSize` (longer edge); JPEG by default (quality 80). If a
  rescale is needed, `PageToolManager` asks the sidecar for PNG, then decodes, resizes and re-encodes on the thread pool
  (`ProcessScreenshot`); otherwise format and quality go straight to agent-browser. Details in `MCP.md`.
- Tool descriptions point to `capture-tab` as the cheaper viewport capture.
- Sidecar pin 0.38.2 → 0.41.2 (`fetch-agent-browser.sh`: tarball sha512 + four binary sha256s). Every tool we call keeps
  its arguments (0.41 adds only shared props such as `useSystemCa`). Upstream fixes we get: selector-scoped snapshots
  no longer duplicate elements (#2043, our `DedupeSnapshot` stays as a guard), full-page screenshots on high-DPI
  screens (#2125), selector screenshots outside the first viewport (#2126), undeclared MCP args are an error (#2175).
- SH-Review (post-merge, 2026-11-10, PR #28): two P2s. (1) The forced intermediate PNG can exceed
  agent-browser's 10 MiB inline image limit; upstream then leaves the image out but reports success with a path, and
  Shuttle passed that on as a successful screenshot without an image. (2) Rescale tasks were unbounded across sessions
  (up to 256 MB decoded each). Fixed in "60 page tools: review fixes" (branch `sh/screenshot-fixes`): the browser names
  the capture file (`path` = random `shot-*` in the session's `shots` dir) and reads it fd-anchored (private dirs, no
  links, regular file, 48 MiB cap for a rescale, 10 MiB returned as is), then deletes it (best effort after timeouts/shutdown); the reply's image is never
  used, and a success always carries an image. At most 4 screenshots run at once across sessions (else a "Busy" error,
  checked before the capture, released when the result is sent); reads and rescales run on one sequence. Probe
  `smoke-page-tools.mjs` (own 2x launch in `smoke-all`): a noise page whose 2x PNG is over 10 MiB returns images (CSS,
  device + maxSize 1568), device PNG is a clear error, a burst of six gets "Busy" for the extras, no files left.

## Fork commit 61 (2026-11-10): surface snapshots don't wait forever for ForceRedraw

Nothing removed. Linux headless screenshot hang (docs/LINUX.md "Known issues", found 2026-11-10, also in 158.0.0):
every second `Page.captureScreenshot` on a background tab never answered. `RenderWidgetHostImpl::GetSnapshotFromBrowser`
(from surface) asks the renderer to `ForceRedraw` and copies the surface only when that is acknowledged; for a tab
that isn't its window's active tab in headless mode on Linux, the forced frame is sometimes never presented, so the
acknowledgement never comes. Stock Chrome for Testing 158.0.8127.31 shows it too (background tab: one 10 s hang, one
6 s stall, then normal); Shuttle hit it on every second capture because agent tabs are background tabs. Foreground
tabs and new windows never hung; the Mac was never affected. `capture-tab` (CopyFromSurface only) was unaffected.
- `content/browser/renderer_host/render_widget_host_impl.{h,cc}`: `ForceRedrawTimedOut` copies the newest surface if
  the snapshot is still pending 3 s after the ForceRedraw (`kSurfaceSnapshotRedrawTimeout`; normal acks take tens of
  ms, the first frame of a fresh background tab ~2.5 s). A late acknowledgement copies again and finds nothing left to
  complete. The `CDPScreenshotNewSurface` path (disabled by default) is unchanged.
- Only in headless mode on Linux (`BUILDFLAG(IS_LINUX)` + `--headless`), after SH-Review (P2, 2026-11-10): the
  fallback can return the previous frame when a renderer is merely slow to paint (>3 s after a DOM change), where the
  upstream path waited for the fresh one. Headed and Mac keep the upstream wait. Accepted for Linux headless: in the
  hang case nothing new is presented, so the newest surface is current, and the alternative was a 30 s client
  timeout. The copy itself has no timeout (`CopyFromSurface` with zero), as upstream; in the tests it answered at once.
- Result on the VM (linux-lto, headless): the former hangs answer in ~3.0 s (`3006 42 3005 45 ...`), smoke-all 19/19
  with `smoke-page-tools` active on Linux headless again. Repro: `scripts/repro-screenshot-hang.mjs` (raw / sidecar
  with a logging CDP proxy / replay / plain tab modes).
- Upstream: worth a crbug (background tab + headless + ForceRedraw); not filed yet.

## Fork commit 62 (2026-11-18): zero-suggest cache factory built at startup

Nothing removed. Crash (DCHECK, dev builds with `dcheck_always_on`) found in the issue #36 preview: "+" on a blank
agent tab aborted in `DependencyManager::AddComponent` while `ZeroSuggestCacheServiceFactory::GetInstance()` ran for
the first time from `ZeroSuggestProvider::OnPrefetchURLLoadComplete` → `StoreRemoteResponse` →
`ChromeAutocompleteProviderClient` (macOS reports `Shuttle-2026-11-18-09*.ips`). Upstream builds the factory at startup
only as a `DependsOn` of `ChromeBrowsingDataRemoverDelegateFactory` and `PageContentAnnotationsServiceFactory`; the fork
pruned page content annotations (0ff02c9d57) and trimmed the remover factory, so nothing built it before the
keyed-service graph was sealed. Latent since the 157 merge; official builds (no DCHECKs) built it late silently.
- `chrome/browser/profiles/chrome_browser_main_extra_parts_profiles.cc`: `ZeroSuggestCacheServiceFactory::GetInstance()`
  next to the other autocomplete factories.
- Verified: "+" on a blank agent tab, no crash (out/Sccache, 2026-11-18). Same class of bug to expect when a prune
  drops the last `DependsOn` of a factory that is still used lazily.

## Fork commit 63 (2026-11-18): agent management UX (issue #36)

Nothing removed. The five items Jeremiah Church proposed in issue #36, reworked after review (co-authored; their
branch `JeremiahChurch/shuttle sh/agent-ux-fixes`). Needs fork commit 62 (the "+" menu's blank agent tab hit its
DCHECK). One upstream file changed: `cr_toolbar.html.ts` gets a `center-end` slot after the search field and a
`centered-content` part (chrome://agents puts its sort select there; unused elsewhere). Plan and decisions:
`plans/AGENT-UX-ISSUE-36.md`; behavior: `MCP.md` "Activity, keep and cleanup", "Resource usage per agent".
- Activity: `SessionManager::Touch` persists `last_active` at most once a minute per session, `RecordAllActivity` at
  shutdown; `ProfileRegistry::RecordActivity` only moves forward.
- `delete-idle-agents`: strict types (`dryRun`, `olderThanDays`, `exclude`, `ids`), `ids` pins the set from a preview
  and reports `skipped`; chrome://agents confirms with the previewed ids.
- New tab in agent: `TabPlacement` (window, index, foreground) through `OpenTabForUser` / `AllocateTab`;
  `AddAndReturnTabAt` returns the created tab; dead `AddNewTabInGroupItem` removed.
- `AgentUsageService` (`chrome/browser/shuttle/agent_usage.*`): per-agent memory/CPU/network from the task manager by
  storage partition, sampling only while subscribed. Task Manager "Agents" tab (`AgentUsageTableModel`, second
  `TableView`, "Close sessions", `chrome::ShowTaskManagerOnAgentsTab`); `list-agents { usage: true }`.
- chrome://agents rebuilt in the Settings look (full-height panel, full-width list like chrome://settings/content,
  expandable rows with favicons, search + sort select in the toolbar center, Help dialog for Quick start, toolbar New
  agent + ⋮ menu, totals footer; one-line toolbar down to the 500 px window minimum).
- SH-Review (2026-11-18, before the PR): B1-B3 of the contributor-branch review resolved; three new findings fixed
  in this commit. (F1, P2) Usage samples were taken when a task-manager refresh started, so a cold `list-agents
  {usage}` answered with the first CPU calculation (NaN, shown as 0): samples now come from
  `OnTasksRefreshedWithBackgroundCalculations`, CPU counts from the second, unmeasured metrics are left out.
  (F2, P2) One group per agent: opening the agent in a second window replaced the first window's group, which then
  no longer resolved to the agent ("New tab to the right" there opened in default storage); now every group maps
  back to its agent (`group_agents_`), one per window. (F3, P3) Out-of-process iframes counted as extra tabs: tabs
  are counted once per tab id. Fork 62: no findings.

## Fork commit 64 (2026-11-22): "+" opens in the shown agent on both tab strips (issue #36 follow-up)

Nothing removed. Jeremiah Church's 0b6bcad046 (author), from their review of #39: on the classic tab strip "+" goes
`TabStrip::NewTabButtonPressed` → `BrowserTabStripController::CreateNewTab`, not `kActionNewTab`, so it opened a plain
tab next to an agent's tab. `CreateNewTab(kNewTabButton)` now takes the agent path; `AgentOfTab(nullptr)` returns "".
On top (Toby's decision, 2026-11-22): only "+" opens in the agent. Fork 63 had hooked `kActionNewTab`, but under the
default `CommandActionUpdater` (`kUseActionsForBrowserCommands`) `IDC_NEW_TAB` runs that action too: Cmd/Ctrl+T, File
> New Tab, the app menu's and the "+" menu's plain "New tab" all opened in the agent. `kActionNewTab` is upstream
again; the shared strip's "+" opens the agent tab in `shared::NewTabButton::NotifyClick` before the action (Linux
middle-click still pastes a URL, as upstream). Their doc change ("Cmd/Ctrl+T opens in the agent", true for fork 63)
was replaced by the new rule. The "+" menu's "New tab in another agent" is a string (`IDS_NEW_TAB_IN_ANOTHER_AGENT`,
both title cases; a new message, so no translations yet). Sessions opened from the "+" menu keep no idle timeout
(user-opened, like chrome://agents "Open tab").
- SH-Review (2026-11-22, before the PR): F1 (P2) the first version only excluded the `kAppMenu` and
  `kKeyboardShortcut` invocation sources; native Mac Cmd+T, File > New Tab, the default `AppMenuModel` and the "+"
  menu's "New tab" pass none and still opened in the agent. Fixed by moving the agent path into the button.
  Re-review: F1 closed; F2 (P3) `shared:impl` lacked the `//chrome/browser/shuttle` dep (also for the existing menu
  model include): added. Skipping `Button::NotifyClick` on the agent path also skips its ElementTracker activation
  (no new-tab tutorial consumer; noted only).

## Fork commit 65 (2026-11-28): agent sessions can't record the browser window (159)

Nothing removed. Chromium 159 adds `Page.startScreenRecording` `captureArea: "browserWindow"`: it records the tab's
top-level window (tab strip, omnibox and whichever tab is shown, possibly another agent's or the user's), on Aura
(`DesktopMediaID::RegisterNativeWindow`) and Mac (`devtools_desktop_media_id_mac.mm`). The page handler's trust check
doesn't stop it (session clients are trusted; flattened child sessions inherit it). `SessionCdpFilter` now answers any
`captureArea` other than `target` with an error, on session endpoints (flattened child sessions included) and leased
page endpoints, and inside non-flattened `Target.sendMessageToTarget` envelopes (they reach the agent host without
passing the filter again; nested envelopes checked to depth 3, deeper refused). Messages the filter can't parse are
refused instead of forwarded (outer: error with id null; wrapped: Shuttle error): `base::JSONReader` stops at depth 200,
the CDP parser accepts 300 and ignores unknown params, so padding made commands pass unchecked (predates 159). `Target.exposeDevToolsProtocol` is
refused on filtered connections: it handed the page a binding to a fresh browser-level connection outside the filter
(all targets; predates 159). Recording the own target is unchanged, browser-wide CDP stays unrestricted. Found by
SH-Review in the 159 merge review (F1, re-reviews F1/F2/F3, P2). `smoke-session-cdp.mjs` expects the filter's error
for all six routes, so a platform where upstream refuses anyway can't hide a missing guard.

## Fork commit 66 (2026-11-28): screenshot fallback on all of Linux (X11, Wayland)

Nothing removed. Fork 61's 3 s ForceRedraw fallback was gated to `--headless` (SH-Review P2, 2026-11-10: a renderer
slower than 3 s to paint can get the previous frame). The first X11 run of `smoke-page-tools` (159, WSLg, SH-MagWin)
hung on a full-page capture of a session tab; the raw repro without agent-browser hangs on X11 too (`164 62 64 66 66
3421 HANG 52` ms), so headed Linux had the same hang (not new in 159: no build had the fallback on X11). Toby
(2026-11-28): fallback on all of Linux, accepting a rare previous frame over a 20-30 s client timeout. `#if
BUILDFLAG(IS_LINUX)` only; the Mac keeps the upstream wait. `ui/gfx/switches.h` include dropped (only kHeadless used it).

## Fork commit 67 (2026-11-28): agent tabs moved into popup windows keep their storage

Jeremiah Church's PR #42 (author; written on 158, applied on 159).

`SessionManager` records the containing browser in `TabLocation`. Moving a leased tab into a popup or app window
no longer triggers `TakeBackTab` just because that window has no visible tab group. The original WebContents,
agent session and storage partition survive the move. Popup and app windows do not receive invisible tab groups.
Explicit ungrouping in a normal tabbed window still takes the tab back into ordinary profile storage.

Regression probe: `scripts/check-popup-cookies.mjs` uses its own browser, profile, debugging port, neutral loopback
pages and the small `test-data/popup-extension` fixture. It checks cookie isolation, target/session preservation,
a child popup's first request, explicit ungrouping and session cleanup. It requires no accounts or sign-in.

## Fork commit 68 (2026-11-28): agent identity in popup and app windows

Jeremiah Church's PR #43 (author; written on 158, applied on 159). Toby (2026-11-28): the location bar in agent app
windows is wanted (only when the active tab is in agent storage).

`ShuttleService::IdentityOfTab` reads the actual storage partition and resolves its name and color through the
existing `ProfileRegistry`. `LocationBarView` draws a read-only label in popup chrome. `WindowFeatureController`
keeps the location row visible for agent app windows. `WindowMetadataController` appends the agent name to the
native window title. `SessionManager::RefreshGroups` refreshes open windows when an agent is renamed or recolored.

The label follows the cookie partition even when a popup has no session lease. Ordinary profile windows keep their
current appearance. This change adds no credential-manager settings, extension grants or navigation hooks.
The Linux/X11 `check-popup-agent-label.mjs` probe checks native chrome on neutral local pages.
- Applied on 159 (SH-Lead): conflicts in `LocationBarView` (159 removed the `tab_features.h` include; the chip refresh
  sits after 159's new early return in `Update`). BUILD deps for the new includes (gn check).
- SH-Review (2026-11-28), fixed here; F1 belongs to fork 67's logic, folded into this commit because both forks
  touch the same `session_manager.cc` lines and ship together:
  - F1 (P2): a tab moved popup → normal window stayed ungrouped (fork 67 ended `TakeBackIfUngrouped` for popups and
    nothing regrouped it). `SessionManager` now observes popup/app tab strips holding leased tabs and regroups a
    leased tab that leaves one for another window (`kInsertedIntoOtherTabStrip`); normal-window moves keep their
    ungroup/take-back semantics. `check-popup-cookies.mjs` checks the round trip.
  - F2 (P2): `check-popup-agent-label.mjs` reused `<dir>/profile` and a released port; it now uses a fresh
    `mkdtemp` profile, `--remote-debugging-port=0` and `DevToolsActivePort`, and deletes only that profile.
  - F3 (P2): a user-set window title stays exactly as set (the agent suffix only decorates page titles).
  - F4 (P3): the agent suffix no longer bypasses the platform title rules (Mac: no " - Shuttle").
  - Also: the chip's accessible name is localized (`IDS_SHUTTLE_AGENT_CHIP_ACCESSIBLE_NAME`, outside the title-case
    blocks), and `RefreshGroups` skips browsers without a window yet.
  - Toby (2026-11-28, hand test on Mac): the chip sits at the right edge of the location bar (outermost trailing
    decoration, at most 160 px, never collapsed), so the origin and security indicator keep the leading edge.
  - Noted, not changed: `SupportsWindowFeatureImpl` finds its browser by scanning all windows (only for popup/app
    windows and the location bar); popup leases, like all leases, don't survive a browser restart.

## Fork commit 69 (2026-11-28): chrome://agents toolbar spacing

Nothing removed. Toby (2026-11-28): on smaller windows "New agent" touched the sort select (the centered search and
sort fill the toolbar up to the buttons). `#create` gets 12 px and the compact `#createCompact` 8 px leading margin;
measured headless at 540-1100 px widths: the gap is 12 px (8 px with the compact icon) at every width.

## Respin 159.0.8154.53 (2026-11-28, PR #46)

Base moves from 159.0.8154.34 (beta tag) to **159.0.8154.53** (newest 159 tag, 2026-11-27), ahead of the 12-08
full-stable tag, for the 159.0.0 release. Snapshot `64d86e63b5` on `chromium` (parent `chromium-159-34`). Merge
`167d17a094`: 1,014 modify/delete → deletion, 49 upstream additions in fork-deleted dirs dropped, 105 conflict hunks
in 59 files (16 by script, the rest by 2 agents); flags/strings/stubs for removed features (AIM, glic,
omnibox_everywhere, contextual tasks, actor, per-app notification dispatchers) dropped, upstream fixes in kept code
kept (omnibox popup drag/drop hardening, infobar tab-switch fix, speech service). gn-fix-loop: 1 glic dep;
prune-tests: 5 files. Merge fix `40f563d3ba`: site data dialog test API drops `OnRelatedApplicationLinkToAppSettings`
(`webapps::AppId`). V8 15.9.128.11 → 15.9.128.46 (shuttle-browser/v8 `bb2e8e9010`, fork patches unchanged).
CVE-2026-134401 (Variations, fixed in 158.0.8127.88): both fixes were already in `main` since the 159 merge.
Review: `_docs/reviews/REVIEW-respin-159-53.md` (SH-Review, clean, incl. a byte-compare of 175 kept upstream-touched
files).

## Fork commit 70 (2026-11-30): update check (notify only)

Nothing removed. Toby (2026-11-29): tell the user when a newer Shuttle is out; no self-update, no Sparkle, no Windows;
an indicator on `chrome://agents` and the About page, a clear on/off toggle (on by default), a link to
`https://www.shuttlebrowser.com/download`.

`shuttle::UpdateChecker` (owned by `ShuttleService`, profile prefs `shuttle.update_check.{enabled,latest_version,
last_check,dismissed_version}`) fetches `https://www.shuttlebrowser.com/latest.json` (`{"version":"X.Y.Z"}`) about a
minute after startup, then once a day; a failed check retries after an hour. The request omits credentials and the
cache, times out after 30 s, reads at most 16 KiB and is parsed with `base::JSONReader`; only a three-part version
is stored. The running version comes from a `shuttle-version` file in `base::DIR_ASSETS`, written only by the release
scripts (Mac: the framework's `Resources`, before signing, in `release-mac.sh`; Linux: next to the binary, in
`package-linux.sh`). No file (dev and test builds), headless mode, `--shuttle-disable-update-check` or the pref off:
no request. `--shuttle-update-check-url=<https, or http on localhost>` points it elsewhere for probes. Traffic
annotation `shuttle_update_check`.

UI: `chrome://agents` shows a banner ("Shuttle X is available", Download, dismiss; dismissing hides it until a newer
version). The About page shows a status row (not checked yet / available / up to date / couldn't check / off) with
Check now or Download, and a "Check for updates" toggle (`ShuttleUpdateHandler`).

Upstream touch: `about_page.{ts,html.ts}`, `about_page_browser_proxy.ts` (row, toggle, proxy calls; `OpenWindowProxy`
import no longer behind `_google_chrome`), `settings_ui.cc` + settings `BUILD.gn` (handler).

Verified (Mac dev build, 2026-11-30): smoke-all green. Browser pass against a local `latest.json`: the banner, Download
opening `/download`, dismiss surviving a reload and returning for a newer version, every About state, the toggle off
stopping requests across a restart. No request in headless mode, with the switch or without the version file (server
log, with a parallel control profile). A server that accepts the connection and never answers fails the check after
30 s. Malformed WebUI messages are ignored.
Verified (Linux, 2026-12-01): cloud VM `linux-lto` test tarball, headless smoke 19/19. On the VM (one local server,
`?run=<tag>` per instance): a headful control under Xvfb made one request 60 s after startup; headless, the switch and
a copy without the version file made none. WSLg X11 (MAGWIN, same tarball): one request at +60 s, the banner and the
About row, dismiss surviving a reload, no extra requests.
- SH-Review (2026-11-30), fixed here: F1 (P2) the three new promise handlers indexed `args[0]` unchecked (browser
  CHECK on a malformed message); they now require exactly one string callback id. F2 (P2) no request timeout (a
  stalled server kept the check running forever); `SetTimeoutDuration(30 s)`. Re-review clean.
- Noted, not changed: older `chrome://agents` handlers (`openTab` etc.) index `args[0]` the same way (separate
  cleanup). While an update is shown, the About row offers Download instead of Check now; the daily check picks up
  a newer one.

## Fork commits 71-75 (2026-12-04): third_party pruning (branch `sh/prune-third-party`)

Toby (2026-12-04), from the website's /pruned map, where third_party was the largest kept block: drop what the build
never reads, and remove Chromium features Shuttle doesn't need when they free a dependency. "Read by the build" = the
siso inputs + deps log of `out/Sccache` (Mac, 2026-11-30).

- **71: third_party data nobody builds** (`prune/third-party-data.txt`): `blink/web_tests` (193k files incl. the WPT
  copy; run_web_tests.py + content_shell, Shuttle builds no test targets), `webxr_test_pages`,
  `google-closure-library`, `grpc`, `google_input_tools`, `liblouis` (+ DEPS/gitlink), `win_build_output`. Kept:
  `closure_compiler` (its `.gni` files are imported by `mojom.gni`), `libdmg-hfsplus` (release DMG). `gn gen` dropped
  6 test `data_deps` in `//BUILD.gn`. Rerun after every merge: upstream adds web tests each milestone.
- **72: Cast mirroring** (`prune/cast-mirroring.txt`; Media Router and the Cast UI went in Batch A): `components/
  mirroring`, `openscreen_platform`, `access_code_cast`, `media/cast`, `media/remoting`, the dead mirroring host and
  remoting bridges, `third_party/openscreen` (DEPS). The utility process drops the mirroring service; about:flags its
  four `mirroring::features` flags. Presentation API / Remote Playback stay in content with no delegate (availability
  unavailable, start rejected: upstream's behavior without Media Router). `enable_media_remoting` can't be turned
  back on.
- **73: private metrics upload + private insights** (`prune/private-metrics.txt`): `DwaService`, `PumaService` and
  their upload/encryption parts, `components/private_insights` (federated learning "contextual cues" client, new in
  159), `third_party/oak` and `third_party/federated_compute` (DEPS). The DWA recorder API stays: the recorder starts
  disabled and only the deleted services enabled it, so content/cc/storage-access callers are untouched.
  `MetricsServicesManager`'s DWA/PUMA updates are no-ops; chrome://metrics-internals shows no encryption key.
- **74: PDF viewer, PDFium, print preview** (`enable_pdf = false`, `enable_print_preview = false`;
  `prune/pdf-printpreview.txt`): `pdf/` down to the buildflag header, `pdf_accessibility_constants.h` (tagged PDFs
  from the print compositor) and empty groups; `components/pdf/{browser,renderer}`, `chrome/browser/pdf`,
  `chrome/browser/ui/pdf` (PDF infobar), the print preview WebUI, `pdf_viewer_private`, `chrome/services/pdf`,
  `third_party/pdfium` + `ink` (DEPS). Printing core stays: `Page.printToPDF` (print compositor + Skia PDF, no
  PDFium) and basic printing (native dialog); `print_view_manager_basic.cc` restored (pruned as unread in 22fc4a0ef0),
  AppleScript print goes through `StartPrint`. New fork code: `window.print()` is a no-op in every tab, and in an
  agent tab Cmd+P / AppleScript print are too (`PrintViewManagerBase::IsPrintingEnabled` answers false, which only
  the renderer's script-print check asks, so nothing else runs; agent tabs also get default settings and scripted
  print refused like disabled printing), so the modal system dialog can't block a page or the CDP client driving
  it (Toby, 2026-12-04: no-op everywhere, not only agent tabs). In other tabs Cmd+P still opens the native dialog;
  printToPDF doesn't take that path. A PDF navigation downloads the file; a PDF in an
  iframe shows the plugin placeholder. Agents can no longer read PDFs in a tab (snapshot/get-text).
- **75: WebNN and the TFLite stack** (`prune/webnn-tflite.txt`): WebNN was off by default in 159 (no origin trial,
  Shuttle has no field trials). `services/webnn`, blink `modules/ml` + `public/mojom/webnn` (bindings lists),
  content/viz/gpu wiring (binders, GPU service + `gpu_service.mojom` methods, compiler service, chrome://webnn-internals,
  about:flags, runtime feature mapping); `third_party/{tflite (stub BUILD.gn kept), litert, ml_drift, xnnpack, eigen3,
  ruy, gemmlowp, farmhash, fxdiv, neon_2_sse, pthreadpool, cpuinfo, safeint, tflite_support, mediapipe, sentencepiece,
  tensorflow-text, tensorflow_models, coremltools, libzip, fft2d, ml_dtypes}` (13 DEPS entries). TFLite users:
  language detection model is an always-unavailable stub (blink LanguageDetector already reported unavailable;
  `chrome.i18n.detectLanguage` uses CLD3); Safe Browsing CSD keeps its flatbuffer scorer, visual/embedding models
  return empty; WebRTC runs plain AEC3 (no neural residual echo estimator; `webrtc_overrides` drops the two NN
  targets; the audio service's `MlModelManagerImpl` and `VoiceIsolationHandler` are stubs that serve nothing);
  on-device decision/safety models refuse to load. The `third_party/tflite` stub has empty targets for the labels
  `third_party/webrtc` (not forked) names in BUILD files GN always loads; nothing in chrome's graph reaches them. The
  sandbox enum/profile for WebNN model compilation stays (upstream `sandbox/` untouched); the Mac GPU sandbox
  parameter `WEBNN_COMPILER_PROCESS` stays **true** (`75 fix`, SH-Review P2: false selects `gpu.sb`'s legacy branch with
  read/create/unlink on the whole user temp dir; true narrows it to `webnn_gpu_protected`); Windows-only WebNN code is
  left as is (Windows isn't built).

Removed gitlinks stay on disk after a checkout: delete the old `src`/dirs by hand (openscreen, oak, federated_compute,
pdfium, ink, liblouis, tflite/src and the ML deps above) so nothing compiles against them silently.

- Linux dev build (MAGWIN, 2026-12-04): 3 shared compile errors, fixed as `72 fix` (`chrome/utility/services.cc` got
  `SingleThreadTaskRunner` through the removed `mirroring_service.h`), `74 fix` (the generic-handler PDF native fallback
  in `plugin_response_interceptor_url_loader_throttle.cc` sat outside the `ENABLE_PDF` guards) and `75 fix` (stale
  `v8_union_bigint_unrestricteddouble` in `generated_in_core.gni`, only used by WebNN's `MLNumber`). Then green.
- SH-Review (2026-12-04, static, head 10a49a98b8): 71, 72, 73 clean. 74: P3, Settings > PDF documents still offered
  opening PDFs in the browser; the page, route and menu row are removed (`74 fix`). 75: P2, the Mac GPU sandbox
  parameter set to false widened the GPU process's temp-dir access; now true (`75 fix`, above).

- Toby (2026-12-04, after the Linux pass): `window.print()` a no-op in every tab, not only agent tabs (`74 fix`
  9ee4b16aaa; a first version in `ScriptedPrint` ran the default-settings query and leaked the printer query, SH-Review
  P2s, replaced). Re-reviews of all review fixes clean.
- Verified (Linux dev, MAGWIN, 2026-12-04, 6d0cfca595): smoke-all 13/13 headless and X11; `Page.printToPDF` returns a
  PDF (plain and agent tab); a PDF URL downloads (`%PDF-`); `window.print()` returns in a few ms with no system dialog
  in a plain and an agent tab; the browser's Print command (Ctrl+P reaching the accelerator) in a plain tab still
  opens the system dialog after a refused `window.print()` in another tab; chrome://settings/content has no PDF
  documents row, 0 console errors. Note: a CDP `Input.dispatchKeyEvent` Ctrl+P into a plain tab gets no reply while
  that modal dialog is open (a real menu print, as in Chrome).

- Mac dev build (out/Sccache, 2026-12-04, after fork 76): 2 Mac-only compile errors in 74, fixed as `74 fix`:
  `enable_print_media_l10n = false` (print preview's CUPS media names; its strings sit inside
  `<if expr="enable_print_preview">`) and `print_backend_service_impl.cc` skips the Mac custom paper sizes without
  print preview (`printer_capabilities_mac.h` #errors without it; native settings come from NSPrintInfo, CDP uses the
  supplied paper size). Both SH-Review clean; Linux rebuilt green.
- Verified (Mac dev, out/Sccache, 2026-12-04, 0c2910f67b): smoke-all 18/18 headless (earlier runs on a Mac at load ~20
  failed one different timing check each: launch deadline, home-tab, throwaway list; all passed in the clean run);
  `Page.printToPDF` returns a PDF in a plain and an agent tab; `window.print()` returns in 0 ms in both, tabs stay
  responsive; GPU compositing/WebGL/rasterization enabled, WebGL2 context in a page; no sandbox denials for the
  Shuttle helpers in the system log; no fatals. Not probed: AppleScript `print` (the maintainer's installed Shuttle
  runs with the same bundle id, so osascript could reach it instead of the test build).

Status (2026-12-04): Linux and Mac green, SH-Review clean (71-76 and every fix).

## Fork commit 76 (2026-12-04): everything no build reads (branch `sh/prune-third-party`)

Toby (2026-12-04), after the 71-75 stats: prune further. `prune/unread.txt` (remove-only, ~1,860 directories, ~41.5k
files, ~0.8 GB): test suites and data, perf suites and benchmarks, fuzz corpora, upstream docs and CI config
(`infra/config`, `.github`, `.gemini`, `.agents`), vendored Rust crates and ICU4X data no target uses, other platforms'
leftovers, and the DEPS checkouts under them (`scripts/prune-deps.py`: ~150 entries and the libaom/libvpx test-data
hooks; speedometer, jetstream, webgl, nearby, swift-toolchain, screen-ai, updater, the Android/Windows/ChromeOS deps).
No source the build compiles changed.

Method: `scripts/unread-dirs.py` lists the maximal directories with no file in the Mac used set (prune.py's: siso inputs
+ deps log + gn files + grd refs + DEPS hook scripts + the release config), then by hand minus the kept list in the
manifest header (tooling, toolchain runtimes, packaging, cross-build host tools, WebUI/grit resource dirs, Linux-only
dirs), then `unread-dirs.py --check` on Linux (64 entries Linux reads: zygote, aura, X11/Wayland, x86 asm dirs,
pipewire, openh264rs, the Linux tsc). Every platform runs `--check` before applying a manifest made on another.

Misses the used set couldn't see, found by builds and SH-MagWin, each fixed as `76 fix` plus a tooling fix so the next
run catches it: `third_party/cpython3` (`.gn` `script_executable` runs every python action; `unread-dirs.py` now counts
paths set in `.gn`/`args.gn` as read), `components/resources/default_{100,200,300}_percent` (grit's
`chrome_scaled_image` resolves files against the scale dirs; `grd_refs` now does too),
`third_party/readability/modded_src` (inlined by `web_distiller.js` through grit `<include src>`; `grd_refs` now follows
those). Also kept: `.claude` (gatekeeper scope), `.vscode`, `content/browser/attribution_reporting` (a DIR_METADATA
mixin target). SH-Review (static): no further production deletion; tooling P2s (keep rules in prune-deps, args.gn
relative paths, a shared temp out dir, listing reads from untracked paths) fixed with fixtures.

Leftover checkouts: after a pull, delete the dirs DEPS no longer lists, including gitignored ones (`git status` doesn't
show e.g. `webgl/src`, `readability/src`); keep `third_party/cpython3`. Mac 70 dirs (~6.5 GB incl. swift-toolchain),
MAGWIN 31 (3.3 GB).

- Verified: Linux dev (MAGWIN, b0999a341c): build green, smoke-all 13/13 headless + X11, printToPDF, `window.print()`
  no-op, Ctrl+P dialog in a plain tab, settings page. Mac dev: see the 71-75 Mac line above (built together).
- Stats (prune-stats.py, 159.0.8154.53 base): 82.5 % of chromium/src bytes removed (3.68 of 4.46 GB), 83.3 % of files;
  first-party 83.2 %, in-tree third_party 81.7 %. Published on /pruned 2026-12-04.

## Respin 159.0.8154.76 (2026-12-04, PR #56)

Base moves from 159.0.8154.53 to **159.0.8154.76** (newest 159 tag, ahead of the full-stable push; maintainer's call
2026-12-04) for the 159.1.1 security release. Snapshot `a62d699ad6` on `chromium`. Merge `76fe4a6ba8`: 789 upstream
files; 404 modify/delete → deletion (incl. the `third_party/pdfium` and `services/shape_detection/internal`
gitlinks), 42 upstream additions in fork-deleted dirs dropped (offline_pages URL loader throttle, remote_actor
credential saving, NTP brandmark, ios, web_tests), 11 conflict hunks in 11 files by hand: AIM/test regions kept
deleted, `IsPopupShowingSuggestions()` without `kAim`, the agent external-protocol block kept ahead of upstream's
comment, `components/strings` for the omnibox popup's new accessible strings, upstream's `contextual_cueing` dep
dropped (dir removed). V8 15.9.128.46 → 15.9.128.56 (shuttle-browser/v8 `ecc5e6f0b6`, branch `sh/respin-159-76`;
clean merge, fork patches intact). Remove-only manifests and prune-deps: nothing new. Builds: VM linux-lto 9 min
(19/19), Mac dev out/Sccache 8,820 steps 3h32m (18/18), Linux dev MAGWIN 224 min (19/19 headless + X11).
Review: `_docs/reviews/REVIEW-pr56-respin-159-76.md` (SH-Review, clean; the offline-pages throttle is Android-gated).

## Fork commits 77-81 (2026-12-09, PR #59): prune leftovers

Leftovers the earlier rounds queued, plus the standalone glic/AIM files (maintainer's call 2026-12-09). Remove-only.

- **77** print-preview policies (`prune/policies-printpreview.txt`): DefaultPrinterSelection, PrintHeaderFooter,
  PrintPdfAsImageAvailability/Default, PrinterTypeDenyList, PrintPreviewUseSystemDefaultPrinter,
  PrintingAllowedBackgroundGraphicsModes, PrintingBackgroundGraphicsDefault, PrintingPaperSizeDefault,
  PrintRasterizePdfDpi: their handlers are `ENABLE_PRINT_PREVIEW`-gated (off: `enable_pdf = false`) or nothing reads
  the pref. With them: prefs, mappings, `printing_restrictions_policy_handler.{h,cc}`, `ParsePaperSizeDefault`,
  `--use-system-default-printer`. Kept: PrintingEnabled, DisablePrintPreview, OopPrintDriversAllowed.
  `print_view_manager.cc` (print-preview-only, never compiled) still names `kPrintRasterizePdfDpi`.
- **78** Media Router residue: ShowCastIconInToolbar (`prune/policies-cast.txt`, GoogleCast group dir gone) and its
  pref, the cast pin migration + `toolbar.pinned_cast_migration_complete`, `IDC_MEDIA_ROUTER_*` /
  `kActionMediaRouter*`, `kColorMediaRouterIcon*`, six `media_router_*` vector icons. The context menu's
  `IDC_ROUTE_MEDIA` stubs stay (merge anchors).
- **79 + 79 fix** prune-strings: 769 unused messages; grdps emptied and removed with their `<part>`, gritdeps,
  `components/strings/BUILD.gn` and OWNERS lines: pdf, enterprise, history_clusters, supervised_user, tab_resume,
  contextual_cueing, contextual_tasks, password_manager_ui. Unused `drive-pdf` settings icons. Two prune-strings bugs
  surfaced (TOOLING Gotchas).
- **80** prune-deps: 17 never-fetched DEPS entries under removed paths (16 `checkout_src_internal`, glic e2e tests
  `checkout_glic_e2e_tests`).
- **81** standalone files nothing builds or includes: `glic_enums.mojom` (+ target),
  `webui_glic_actor_task_icon_control.{cc,h}`, `contextual_cueing_metadata.proto`, `aim_eligibility_*.proto`. Kept,
  still used: `glic_strings.grdp`, the glic actuation priority voter, Blink glic markers, the protos
  `model_quality_service.proto` imports, histogram metadata (kept for every removed feature).

- Verified: Linux dev (MAGWIN, 3132d5a5c2, incremental 13m48s) smoke-all 19/19 headless + X11, printToPDF; Mac dev
  (out/Sccache, incremental 30m52s, 2,116 steps, compiles on sccache-dist) smoke-all 18/18, headless print-to-PDF.
- Review: `_docs/reviews/REVIEW-prune-leftovers.md` (SH-Review, clean: 769 definitions / 725 IDs re-parsed, exactly 11
  policy ids blanked, persisted-pref readers removed with them).
- Also: MAGWIN leftover `third_party/webpagereplay/third_party/clang-format/script` deleted (maintainer OK).

## Fork commit 82 (2026-12-09, PR #60): "+" agent tab selects about:blank in the omnibox

Issue: after "+" in an agent tab the new blank tab's omnibox had focus with a stray caret in `about:blank`
(`about:bla|nk`), so a pasted URL became a search. Upstream selects the omnibox text by default only for the NTP
(`ShouldFocusLocationBarByDefault`), which is why Cmd+T (a plain NTP tab) was fine. `SessionManager::OpenTabForUser`
now gives the window's omnibox a user-initiated focus (always select-all) after showing a blank user-opened tab ("+"
on both tab strips, chrome://agents "Open tab"). MCP / session CDP allocate directly and don't take this path.
Verified: reproduced and fixed on a separate Mac dev instance (cliclick + screenshots, maintainer's OK to use the
screen), smoke-all Mac 18/18, Linux 19/19 headless + X11; SH-Review clean (`_docs/reviews/REVIEW-plus-tab-omnibox.md`).

## Fork commits 83-85 (2026-12-10, branch `sh/prune-files`): test checkouts, unread files, Safe Browsing off

Maintainer's calls 2026-12-09 (83, 84) and 2026-12-10 (85; "go as far as we can" before the next release).

- **83** test/perf-only DEPS checkouts (`prune/test-checkouts.txt`): `third_party/webgpu-cts/src` (WebGPU CTS, run by
  the web tests fork 76 removed) and `third_party/webpagereplay` (perf recording), with DEPS entries, recursedeps,
  revision var, `.gitmodules` and OWNERS lines. GN reads only the in-tree `webgpu-cts/*.txt` lists, which stay; its
  BUILD.gn still defines `compile_src` / `verify_gen_ts_dep_list` (off chrome's graph; next batch). ~1.2 GB per
  checkout; the leftover directories were deleted on MAGWIN (never present on the Mac).
- **84 + 84 fix** single code files neither build reads (`prune/unread-files.txt`, 7,901 `remove` lines): the
  intersection of `unread-dirs.py --files cc,h,mm,mojom,proto,c,cpp,cxx,hpp,hh,inc,S,asm` on Mac out/Sccache (+ the
  release config) and Linux out/Dev (`--no-official`), `third_party/rust` excluded (vendored crates stay whole). About
  6,700 test/fuzz/mock sources whose targets fork 13 removed; the rest flag-off code (Reporting API, mDNS, print
  backends, `cc/slim`, in-process GPU contexts, CDM/DRM storage, XR), other platforms (Windows, Android, tvOS, BSD,
  AIX, ChromeOS files), unbuilt third_party parts (iamf_tools cli, libpng, lzma_sdk, crashpad, abseil/protobuf
  extras), codelabs. −3.3M lines. `fix-gn-refs` removed 919 dangling GN lines; its first run also dropped 68
  directory strings (protobuf import dir, opus/puffin include_dirs, ...) that "84 fix" restores (TOOLING Gotchas).
  Kept: the 178 unread `.proto`/`.mojom` (gn gen evaluates their targets and fails on empty sources: next batch with
  their targets), the PCH headers (`build/precompile.*`, Blink `precompile_*.h`: a Mac dev build without sccache
  enables PCH). **84 fix 2** keeps 32 more files a release build reads (SH-Review F1): the release read set came from
  `gn gen` without discovered headers, so release-only includes looked unread (Skia `sk_ref_cnt_ext_release.h`,
  partition_alloc shim headers of non-component builds, files an old Mac release deps log lists). **84 fix 3**
  restores `chrome/updater/tools/tag_main.cc` (the cloud VM's Mac official build links `tag_exe` for the DMG packaging,
  `chrome/installer/mac:copies` -> `//chrome/updater/tools:tag`; no dev build reads it). 7,868 files removed.
- **85** Safe Browsing off at build level (`safe_browsing_mode = 0` in `config/args-common.gn`). It was off by default
  since fork 30 and did nothing without Google API keys; agent safety belongs in the MCP layer (a tool reply agents
  read) rather than an interstitial. Compile fixes: `IsForceSaveToCloud` moved under
  `SAFE_BROWSING_DOWNLOAD_PROTECTION`, `storage_key.h` included directly in the file system access permission
  context. `chrome://safe-browsing` is gone (smoke-cdp list updated). **85 fix** (SH-Review F2): Settings > Security
  drops the Safe Browsing section and dialog, `generated.safe_browsing` is read-only "off", the 8 Safe Browsing
  policies go (`prune/policies-safe-browsing.txt`), `SafeBrowsingPolicyHandler` keeps only its static pref helpers.
  The code mode 0 no longer reads (`chrome/browser/safe_browsing`, download protection, unrar, lzma_sdk parts) goes in
  the next unread-files pass.

- Verified: Mac dev (out/Sccache, 5c1d32791b) green, smoke-all 18/18 (after the home-tab probe fix 99f35f9d51),
  printToPDF. Linux dev (MAGWIN out/Dev, 5c1d32791b) green, smoke-all 19/19 headless + X11, printToPDF. Release builds on the cloud VM (2026-12-10): Linux
  (out/LinuxRelease, 3eb28d7faa) green, packaged, smoke-all 19/19 on the VM; Mac (out/Release) failed only on
  `tag_exe` (84 fix 3), then green at 8b3940a844, smoke-all of the VM-built app 15/18: everything except the
  agent-browser sidecar steps (not in an unsigned out/Release; `release-mac.sh` adds it at signing).
- Review: `_docs/reviews/REVIEW-prune-files.md` (SH-Review): F1-F3 resolved, no code findings left; release builds
  green on both platforms; 84 fix 3 reviewed, signed off 2026-12-10.

## Fork commit 86 (2026-12-10, branch `sh/prune-86`): second unread pass with release read sets

Maintainer's standing approval (all pruning until the next release). `prune/unread-86.txt`: `unread-dirs.py` (dirs and
`--files` over code, .proto/.mojom, .py, .json, .js/.ts, .html/.css, .grd(p), .xtb, .png/.svg, .txt) on Mac
out/Sccache plus the read sets of the cloud VM's Mac and Linux release builds (`--dump-read-set` there, deps logs
included) and Linux out/Dev. 3,803 files / 75 MB: build/android + build/fuchsia, tools/clang rewriters and plugins,
closure_compiler, upstream `docs/`, libdmg-hfsplus tests, other-arch codec configs (libvpx/libaom/dav1d), wayland
protocols nobody builds, Safe Browsing code mode 0 left unread (download protection, db, realtime, ping manager,
triggers, telemetry, phishing classifier), test and fuzzer scripts, PRESUBMITs. DEPS (`prune-deps.py`, `.gitmodules`):
`docs/website`, `third_party/cros-components/src`, `glib/src`, `libunwind/src` (+ `libunwind_revision`),
`smhasher/src`, `android_deps/cipd`. fix-gn-refs dropped the dangling GN lines (FIX lines left are in Android, Fuchsia,
iOS and test templates gn never evaluates on our platforms).

Kept on purpose: packaging (chrome/installer, mac_alias, ds_store, libdmg-hfsplus outside its tests, dpkg-shlibdeps),
build/ outside android/fuchsia, buildtools, chrome/build (PGO profiles: LTO releases), chrome/app/theme (rebrand
output), Blink PCH headers, `tools/clang/dsymutil` and `third_party/mig` (tools actions may run undeclared),
`third_party/material_web_components` (node_modules import each other), .proto/.mojom (with their targets later),
non-test .py/.txt/.json, and every .js/.ts/.html/.css a BUILD.gn lists: node/python actions (bundle_js, ts_library)
read them without declaring inputs, so the read set misses them (436 restored; chromium-bidi `index.ts`: an empty
ts_library fails gen). The removed checkouts' directories stay on disk until the maintainer says otherwise.

- Verified: Mac `gn gen` (dev and release config) green, check-ninja-inputs 0 on chrome's graph (the release graph's 4
  rustc-demangle files were already missing at 85, release builds green).
- 86 fix (`ce42284937`): the Mac dev build failed on undeclared reads (grit `flattenhtml` of .grd/.grdp structures
  and the CSS/images/sounds they pull in, rollup imports in `interstitial_large.js`). 72 files restored: a grep of
  every kept .grd/.grdp/.html/.css/.js/.ts for the basename (dir/basename when not unique) of each deleted non-code
  file, repeated until no new hits (restored CSS references more images). False hits (comments, `is_chromeos`
  blocks, gen outputs of the same name, closure externs in gni lists) stay removed.
- 86 fix 2 (`3782636478`, SH-Review): `tools/mac/icons/compile_car.py` (`rebrand.py apply` compiles `Assets.car`
  with it; no build reads it) and `docs/shuttle/{logo.png,hero.gif}` (README assets; the only fork-added files 86
  deleted). 86 fix 3 (`e4112b0537`): `content/browser/attribution_reporting/COMMON_METADATA`, mixed in by kept
  DIR_METADATA files; the gclient hook `testing/generate_location_tags.py` failed on the VM's sync (local builds
  never run hooks).
- Verified at `e4112b0537`: Mac dev green + smoke 18/18; Linux dev green (SH-MagWin), smoke headless + X11 19/19,
  printToPDF; VM gclient sync + hooks green, Mac release green (VM-app smoke 15/18: sidecar steps only, unsigned),
  Linux release green + VM headless smoke 19/19. VM cost ~$0.76 (stockout retries free).
- Review: SH-Review (`_docs/reviews/REVIEW-prune-86.md`): F1 (compile_car.py) resolved in fix 2; manifest audit clean
  at fix 2 and fix 3 (no retained path matches a rule, every deletion covered).

## Fork commit 87 + Chromium 160.0.8195.37 merge (2026-12-10/12, branch `sh/merge-160`)

- 87 (`208001becc`, `a7c2f65fe2` Linux gen fix): test and fuzzer targets in Chromium-owned in-tree dirs
  (prune-tests scope widened), 157 unread .proto/.mojom with 44 targets plus the webgpu-cts dir (`prune/unread-87.txt`;
  159 schemas deleted in all, with `base/protobuf_hardening_test_support.proto` and `mojolpm.proto` via prune-tests;
  `agentic_autofill.proto` restored in `3c5c8b2110`).
- Merge `9724f8e75f` + fixes up to `055616f8d1`. Maintainer's feature calls (2026-12-11, `keep/drop as proposed`):
  dropped Launchpad (NTP widget, WebUI, keyed service), voice settings, stream_transport, dino bookmark IPH/metrics,
  `chrome.sidebar` extension API, Settings home page placeholder, signin-internals prefs tab, Gemma 4 files, Safe
  Browsing CSD intelligent scan/host/service, GPM PIN service, flags `customize-chrome-refresh`,
  `ntp-threads-rail-brandmark-overlay`, `api-contextual-tasks-private(-aba)`, extensions menu dismissal tracker. Kept:
  WebMCP growth, WebDriver BiDi mapper (`third_party/chromium-bidi` src restored), login detection, Tab Copy Links,
  history refresh, the new security/AI flags.
- 4,769 upstream additions in dirs the fork had deleted removed; remove-only manifests rerun (56 files), prune-tests
  (55 targets, 205 files); pruned-feature leftovers stubbed (waap window creation, Private Insights, HaTS hooks,
  bookmarks menu search, enterprise proxy affiliation, legacy avatar migration).
- Verified so far: Mac + Linux gn gen green, check-ninja-inputs 0 (release: the 4 known rustc-demangle files),
  sweep-undeclared clean.
- Build fixes (2026-12-11/12, Linux dev rounds 1-4 + link; Mac WebUI build_ts/lint_ts green): `3c5c8b2110`,
  `bab49b8f86` (Linux notifications without web-app attribution), `300493ba0c`, `caac906a54`, `5e4591b965`. New
  upstream uses of pruned features dropped (glic share-image flag, enterprise CDP attribution, isolated mode and data
  protection gates, WebUI toolbar and location bar, AIM popup state, lens overlay image search, web-app navigation
  data, guest/system profiles, AccountReconcilor lock, remote NTP origins and chrome-untrusted NTP grants, side panel
  and NTP code cache maps, GPM PIN factory and account footnote, PolicyRefreshRate handler, Web History retry and
  identity watcher, screen-AI canvas annotator, translate/actor BFCache hooks); `IsRegularProfile()` → not
  off-the-record; 159 versions of `webauthn/shared_types.h` and `organizer_prefs`; restored upstream
  `agentic_autofill.proto`, `xr_session_feature_set.h`, `chrome_request_presentation_time.d.ts`. Link fix
  `5e4591b965` (ChromeRenderFrameObserver back to its 159 shape). Startup fix `de47e93960` + the SH-Review P3 follow-up:
  160 dropped the legacy desktop avatars 0-25 from `LogProfileAvatar()` (NOTREACHED), so every avatar read and write
  uses the placeholder `kShuttleAvatarIconIndex` = 26 (was 0; no avatar UI, no visible change). Linux dev green,
  smoke-all 19/19 headless + X11. SH-Review `_docs/reviews/REVIEW-merge-160.md` (2026-12-12): pass, 2 P3 (avatar
  writes, this count), both fixed. **87 fix 2** `25a1c3c233`: restored `//testing:run_isolated_script_test` (official
  Linux gn gen needs it for `chrome_private_code_test`). Generation only: the two generated runners
  (`chrome_private_code_test`, `private_code_failure_test`) can't run, because 86 removed 4 of the target's 8 pydeps
  (`testing/scripts/common.py`, `testing/scripts/run_isolated_script_test.py`, `testing/test_env.py`, `testing/xvfb.py`);
  the fork runs no Chromium test targets, so they stay removed (SH-Review 2026-12-14, P2 noted). **87 fix 3-5**
  `24b02f5595`, `bb297ebe60`, `afeb7a11f4`: the session CDP filter checks Chromium 160's `Target.loadTarget` (loads an
  unloaded tab by id, browser-wide) for tab ownership, also inside `Target.sendMessageToTarget` envelopes (recursive;
  other Target/Browser commands, `Page.bringToFront` and `Target.activateTarget` refused there); smoke-isolation probes
  it flat and wrapped (failed before each fix). SH-Review: pass. **Respin onto 160.0.8195.39** (merge `69b8a7b2d6`, V8
  16.0.141.21; SH-Review: 0 findings). Linux release at `25a1c3c233`: green, smoke-all 24/24 headless + X11 + Wayland.
  Mac dev build and Linux dev at the respin pending.

## Fork commit 88 (2026-12-13/14, branch `sh/agent-cache-purge`): deleted agents purge their cache tree

- Found on the lead's Mac: `~/Library/Caches/Shuttle/Default/Storage/ext` held 22 GB, 15 GB of it from 98 deleted
  agents. `Profile::AsyncObliterateStoragePartition` only removes `<profile>/Storage/ext/shuttle-<id>`; the HTTP and
  code caches live in the parallel cache tree (`chrome::GetUserCacheDirectory`: `~/Library/Caches`, `~/.cache`), which
  nothing removed. The 98 leftovers were deleted by hand (maintainer's go, 2026-12-13).
- **88** `ProfileRegistry` (`profile_registry.cc`): after obliterating, the agent's cache dir is renamed to
  `<ext>/.shuttle-trash-<16 hex>` on the file sequence and deleted on a `BEST_EFFORT` / `CONTINUE_ON_SHUTDOWN` sequence
  (the next start finishes it); the startup cleanup moves every `shuttle-<id>` cache dir without a registered agent
  (deleted while loaded, crashes, older versions). The id stays reserved (`IsDeleting`) until Chromium's obliteration
  and the rename finish; `create-agent` answers "still being deleted: retry in a second", and "still starting up"
  until the startup cleanup is done (`ThrowawayCleanupDone` renamed `StartupCleanupDone`).
- Fails closed: no link followed below the platform cache base; the tree must not be the profile's own `Storage/ext`
  and must carry a `.shuttle-profile` owner marker naming this profile (claimed, dirs created, at the first start); a
  marker naming another profile (Linux profiles sharing `XDG_CACHE_HOME`) or a lost simultaneous claim sets
  `.shuttle-shared` and neither profile cleans the tree; only canonical ids; only dirs holding `def/` with cache entries
  (`Cache`, `Code Cache`, GPU caches) are moved; any read error keeps the dir; only verified links are unlinked; the
  marker is read as a regular file `O_NONBLOCK`. Not covered: a `--disk-cache-dir` override; POSIX only.
- Commits `d92c8f7f26` (88), `113c6aafbf`, `b619a1198e`, `be2e49b5e2`, `c5da2d5723` (fix 1-4), rebased onto `main`
  after PR #64. SH-Review `_docs/reviews/REVIEW-88-agent-cache-purge.md`: four rounds (same-id races, linked or
  shared cache roots, shutdown backlog, unrelated trash, fail-open inspection, FIFO marker, unmarked fresh trees),
  then pass. MacDev (cross-built on MAGWIN) green, smoke-all 23/23; a scripted check of 23 cases on a profile under
  `Application Support` (TOOLING "Agent cache purge check").

## Fork commits 89-90 (2026-12-22, branch `sh/webmcp`): WebMCP on, page tools over MCP

- **89** `runtime_enabled_features.json5`: `WebMCP` `experimental` -> `stable`: pages can register tools through
  `document.modelContext` without a flag. In 160.0.0 the API is off although the base feature is enabled
  (`copied_from_base_feature_if: "overridden"`). `DeclarativeWebMCP` stays off. Only `runtime_enabled_features.cc` changes.
- **90** `webmcp_tools.{h,cc}`: MCP tools `webmcp-tools` and `webmcp-call` over an internal DevTools session (domain
  `WebMCP`); MCP.md "Page-provided tools". Probe `smoke-webmcp.mjs`, in `smoke-all.sh`.
- **91** MCP client sessions (`Mcp-Session-Id`, event stream, DELETE) in `devtools_http_handler` and the new
  `mcp_clients.{h,cc}`; `webmcp-enable` / `webmcp-disable` replace `webmcp-tools`; page tools as native MCP tools per
  client and tab (`WebMcpWatcher` in `webmcp_tools`, `webmcp_schema.{h,cc}`). Also the SH-Review fixes for 90: capped URL,
  no parsing of oversized messages, bounded early results, "cancellation was requested".
- **91 fix 1** (SH-Review): page tool names belong to one document (no timed refusal), replies of `webmcp-enable` bound to
  that enable, stream sockets reserved on the server thread, streams closed on handler teardown, digests instead of
  definitions as history, stricter schemas, size limit on the serialized JSON. **Fix 2**: names count up over all clients from
  a random start, held replies wait for the current read, bounded enum work, no repeated work per registration.
- **91 fix 4**: `webmcp-enable` before the tab committed its first page is an error (it used to succeed with no tools and
  lapse).
- **State:** Mac (cross-built on MAGWIN) and Linux dev builds of 37dc708c12 green, incremental (at most 185 steps, about
  3 min). smoke-all with network: Mac 22/22; Linux 23/23 headless and 21/21 x11 before fix 4, `smoke-webmcp` 117/117 with
  it. Claude Code 2.1.354 calls page tools by their native names, with and without tool search. Design: `plans/WEBMCP-TOOLS.md`.

## Fork commit 92 (2026-12-22, branch `sh/launch-window`): window at launch on macOS

- Toby: Shuttle should open a window with `chrome://agents` when it is launched. Linux already did (38-39); macOS stayed
  windowless until a second Dock click. `ChromeBrowserMainParts::PreEarlyInitialization` now adds `--shuttle-open-agents`
  on macOS for a terminal on stdin or an app launch: parent is launchd **and** `XPC_SERVICE_NAME` starts with
  `application.<our bundle id>.`. Probed: `open`, `open -g` match; a spawned binary, an orphan, a child of an app and a launchd job don't.
- Unchanged: `--headless`, `--remote-debugging-pipe`, `--no-startup-window`, `--restore-last-session`, hidden login items.
- **Restart** (settings page, `--restart`): 160.0.0 came back without a window and the open tabs were gone, with or without
  agents, because the new process counted as a start by a program. A restart now restores the session, without the agents
  page taking the focus. `--restart` (added by the browser itself) turns off the automatic windowless start, so with
  `--headless` or a pipe too; a background restart stays silent through its explicit `--no-startup-window`. Nothing to
  restore = a New Tab window.
- Side effect: with "Continue where you left off" an app launch now restores the session. With an agent tab in it 160.0.0
  crashes there; PR #71 and #72 fix that and landed first.
- **State:** macOS dev build (cross-built on MAGWIN) of 92 + fix 1 merged with PR #71 and #72: `test-launch-window.mjs` 9/9, restore
  with an agent tab without a crash on every start route, smoke-all 20/20 headless. Same merge on Linux: smoke-all headless and
  X11 pass; it showed the bug of fix 2. SH-Review: `REVIEW-92-launch-window`, no open P1 / P2 (without fix 2).
- **Fix 2, Linux: Exit and Restart after a windowless start.** Started by a program, `ChromeDevToolsManagerDelegate` keeps the
  process alive for DevTools clients, and only `Browser.close` released that: Exit and Restart closed the windows, the
  process stayed and nothing came back (also in 0.1.3). The delegate now releases it on the app-terminating notification,
  sent when the last window is gone, so a cancelled exit keeps it. The menu's Exit (`AttemptUserExit`) never set
  `IsTryingToQuit()`, so neither this nor 42's `QuitWatcher` ran for it; on Linux it does now. `test-launch-window.mjs`
  runs on Linux too (chrome://quit and Restart; the menu's Exit needs input). Dev builds merged with #70-#72:
  Mac `test-launch-window.mjs` 9/9, smoke-all 20/20; Linux 10/10, smoke-all headless and X11 pass, the menu's Exit ends the
  process (desktop start, start by a program, open agent session). Open: a windowless start with an agent session but no window survives
  `Browser.close` (42's session keep-alive).

## Fork commit 93 (2026-12-25, branch `sh/tab-group-owner`): whose tab a new tab is

- Bug (found through PR #73, 1Password): with an agent's tab active, a tab opened by an extension popup (`window.open`, a
  link), by `tabs.create` with an `index` inside the group, or by a page in one of the user's background tabs inherited the
  agent's group. `AdoptTab` then reopened it in the agent's storage before it had committed a page: `about:blank`, mostly
  after a first request with the user's cookies.
- `TabStripModel::AddTab` inherits an agent's group (active tab or position) only for contents in that agent's storage
  (`ShuttleService::CanInheritGroup`); another tab goes right after the group. An explicit group is respected.
  `Navigate` applies the same check to a focused group (`tab-groups-focusing`, off by default; not covered by the test).
- `AdoptTab` takes the pending URL of a tab that hasn't committed yet (a link dropped into the group), so it no longer
  ends as `about:blank`. The first request can still go out with the user's cookies. A pending POST or `view-source:`
  page still becomes `about:blank`.
- Decision (Toby): extensions are global and act for the user; `openerTabId` doesn't make a tab the agent's. PR #73
  closed. `EXTENSIONS.md`.
- **State:** SH-Review: no open findings. Mac dev build of 93-95 (2026-12-28): `test-tab-owner.mjs` 24/24 (9 fail on 160.1.0), after three
  first runs in which the extension popup didn't open (cause unknown; the 3 popup checks failed), `test-agent-restore.mjs` and smoke-all pass.
  Linux dev build of 93-96 (2026-12-28): 24/24, `test-agent-restore.mjs` and smoke-all (headless, X11) pass.

## Fork commit 94 (2026-12-25, branch `sh/tab-group-owner`): agent pins aren't startup pins

- Bug (SH-Review of PR #72, also in 160.0.0): pinning an agent's tab hands it to the user and closes the agent's tab. If the
  page asks "Leave page?" and the user cancels, the agent's tab stays open and pinned. On exit `PinnedTabCodec` saved its
  URL without an owner, and the next start opened it with the user's cookies.
- `EncodePinnedTabs` skips tabs in agent storage (`IsAgentWebContents`). The user's pins are saved as before.
- Older saved pins have no owner. They can reopen with the user's cookies on every startup that loads pins, until the user
  closes or unpins them and the list is saved again.
- **State:** SH-Review: no open findings. Mac dev build: `test-agent-pin.mjs` (also covers 95) 19/19; on 160.1.0 7 of 19 fail.
  Linux dev build: 19/19.

## Fork commit 95 (2026-12-25, branch `sh/tab-group-owner`): a discarded agent tab stays the agent's

- Bug (SH-Review of 94, reproduced on 160.1.0): discarding a tab (memory pressure, an extension's `tabs.discard`) replaces
  its contents with empty ones in the user's storage. Reactivated, the tab still loaded with the agent's cookies, but if
  the browser exited first, session restore opened the page with the user's cookies. A discarded agent pin also passed
  the check of 94.
- `TabLifecycleUnit::FinishDiscard` creates the empty contents in the agent's storage.
- Open: a discarded tab still loses its session (`list-sessions` no longer shows it), so the agent can't use it anymore.
- **State:** as 94.

## Fork commit 96 (2026-12-28, branch `sh/remote-setup`): a clear message without a display

- Issue #78: started on a server over SSH, Shuttle ended with Chromium's "Missing X server or $DISPLAY". The X11 platform's
  message now says that a desktop session is needed and names `--headless` and the docs for agents on another machine
  (https://www.shuttlebrowser.com/docs#remote). Text only, the exit is unchanged.
- **State:** Linux dev build of 93-96, before the text was shortened: the message appears and the exit code is 1, `--headless` still starts without a display;
  smoke-all headless and X11 21/21, `test-launch-window.mjs` 10/10. Wayland not run. SH-Review: no finding in the code (`REVIEW-96-remote-setup`).

## Fork commit 97 (2026-12-29, branch `sh/agent-tab-fixes`): agent tabs are never unloaded

- Bug (open since 95, reproduced on 160.1.0): when the browser unloads (discards) a background tab, the page gets new, empty contents.
  For an agent's tab the lease, the target id and the page's state were gone, so the agent's session lost the tab in the middle of its work.
- `TabLifecycleUnit::Discard` refuses tabs in an agent's storage. That covers memory pressure, Memory Saver and an extension's
  `tabs.discard` (which gets an error). Under memory pressure Chromium goes on with the next tab. An agent's page that Chromium itself
  ends to avoid running out of memory shows the crash page and keeps its target id.
- The pinned home tab (`chrome://agents`) is never unloaded either: with new contents it lost its marker and became an ordinary tab
  (found by SH-Review; older than this commit).
- Replaces 95: a tab that isn't discarded needs no empty contents in the agent's storage.
- Cost: agent tabs keep their memory until their session closes (idle sessions of MCP clients: after 30 min).
- **State:** SH-Review: no blocker, two low findings fixed (`REVIEW-97-98-agent-tabs`). Dev builds of 93-98 (2026-12-29): `test-agent-pin.mjs`
  (rewritten; its new cases fail on 160.1.0 as expected) and `test-tab-owner.mjs` 24/24 pass on Linux and Mac. Linux: `test-launch-window.mjs`,
  `test-agent-restore.mjs`, smoke-all headless, X11 and Wayland 21/21. Mac: smoke-all headless 20/20 on a quiet machine; earlier runs failed in changing
  places (load, a fresh copy, leftover code-sign clones: TOOLING.md; a fixed wait in `smoke-mcp.mjs`, fixed).

## Fork commit 98 (2026-12-29, branch `sh/agent-tab-fixes`): "Use current pages" saves the user's pages only

- Bug (reproduced on 160.1.0): the button in Settings, On startup, also saved the agents' open pages and `chrome://agents`. The list holds
  URLs only, so an agent's page would open at the next start as an ordinary tab, with the user's cookies.
- `CustomHomePagesTableModel::SetToCurrentlyOpenPages` skips agent tabs and the home tab, like 94 does for pins.
- Lists saved earlier keep such pages until the user removes them.
- **State:** as 97.

## Fork commit 99 (2026-12-29, branch `sh/delete-agent-hang`): deleting an agent doesn't wait for the startup

- Bug (older than 97, found through a cleanup timeout in `smoke-home-tab.mjs`): after a start `delete-agent` could take up to 3 minutes. Its reply
  waits for `BlockingObliteratePath`, a best-effort task, and those are held back until the startup counts as complete. Fork 37's 5 s limit applies
  only while no tab is visible; with a visible page that doesn't finish loading only the 3 min failsafe is left.
- Measured on dev builds: 168 s on a freshly copied Mac app (its pages didn't count as loaded, cause unknown), no answer in 40 s with a start page that
  never finishes loading, 2 ms after a start without a page. Released builds not tested.
- `StoragePartitionImplMap::AsyncObliterate` runs that task as `USER_VISIBLE`. The other caller, the data deletion of uninstalled extensions, gets the
  same priority.
- **State:** Linux and Mac dev builds green (2 steps each). `test-delete-agent.mjs` (new): without the fix no answer in 10 s for both deletes; with it
  2 and 43 ms on Linux, 5 to 326 ms on the Mac. Linux: smoke-all headless, X11 and Wayland, `test-agent-pin`, `test-tab-owner` pass. Mac:
  `test-delete-agent` and `test-agent-pin` pass, smoke-all headless passes twice (it failed while macOS Game Mode was on, also without the fix; TOOLING).
- SH-Review of a8f47aca01: no P1 or P2; two P3 in the test, both fixed (it reads back the agent's data before deleting, and ends with a control:
  the startup completes once the held page has loaded).

## Fork commit 100 (2026-12-29, branch `sh/home-tab-double-load`): the home tab isn't loaded twice

- Bug (dev builds, older than 99): attaching over CDP to `chrome://agents` right after a start crashed its page in some launches:
  `DCHECK(!associated_receiver_.is_bound())` in `DevToolsAgent::BindReceiver`; `Runtime.enable` got no answer.
- Cause (startup traces of 5 crashed launches): a request for `chrome://agents` switches to the home tab and loaded the page again unless it was
  already *committed*, so a start had two navigations at once. The DevTools host of the tab is created after the second one started and doesn't track
  it (`GetOrCreateFor`), so it switched to the second page's frame, back to the first one's when that committed, and to the second again: two
  binds of the same frame within milliseconds. The weak spot in the DevTools host is upstream's; the double navigation was ours.
- `NavigateImpl` compares with the URL of the navigation that is still running, if there is one, and doesn't load again. A cancelled first load doesn't
  count: it leaves its pending entry on the blank tab (SH-Review P2, `REVIEW-100-home-tab-double-load`).
- Release builds (no DCHECKs): 160.1.0 answered in 36 of 36 launches with the same script.
- `smoke-all.sh` runs `agents-page` first again, on the fresh browser.
- **State (2026-12-29):** Linux and Mac dev builds green (2 steps each). Mac: 0 of 28 fresh launches crashed with the fix, 2 of 10 without it (side by side); smoke-all headless
  passes. Its first two runs on the fresh copy failed: two browsers started from leftover code-sign clones (TOOLING), and screenshots got no answer (`capture-tab` also failed once
  on the build without the fix). Linux: smoke-all headless, X11 and Wayland pass. SH-Review: one P2, fixed, nothing open.

## Fork commit 101 (2026-12-29, branch `sh/front-tab-screenshot`): screenshots in front have the agent's viewport

- **Bug (also in 160.1.0):** page 800x600, `screenshot` and `capture-tab` 756x469 (the window's area) once the agent's tab is in front. The next layout of the window resets the view that
  `SetDeviceEmulationSize` had sized, and captures copy the view. Also: a `selector` or `fullPage` screenshot (own DevTools session, with a clip) ended the page's emulation in the renderer,
  so the page itself fell to the window's size.
- **Fix:** `SessionManager::PrepareCapture` applies the viewport again to a tab in front whose view has another size and captures after the reply (2 s limit: a busy page or a dialog).
  `EmulationHandler::SetDeviceEmulationParams` (used by DevTools screenshots only) puts back the emulation another
  session holds when it ends its own (only with one such session: with several it isn't known whose was in effect).
- **Test:** the screenshot check of `smoke-agents.mjs` takes them in the background and in front, and looks at the page after a `selector` screenshot.
- **State (2026-12-29):** Linux and Mac dev builds green (14 steps each). smoke-all passes headless, on X11 and on Wayland on Linux and headless on the Mac; the check fails on the 93-100 build. By hand on the
  Mac, tab in front: `selector` and `fullPage` screenshots, four captures at once, a click after them. SH-Review: 3 P2 and 2 P3, fixed but for one rare case: a `capture-tab` still copying
  when a `selector` or `fullPage` screenshot of the same tab starts can have the wrong size.

## Fork commit 102 (2026-12-29, branch `sh/navigate-tab-answer`): navigate-tab answers for its own navigation

- **Bug (also in 160.1.0):** right after `allocate-tab` without a URL, `navigate-tab` could answer `{"url":"about:blank","committed":true}`: it took the first navigation that finished, and the
  new tab's own `about:blank` was still committing. The requested page loaded all the same.
- **Fix:** `NavigationWaiter` (mcp_tools.cc) starts the navigation itself and waits for that navigation's ID. A same-document navigation (`#fragment`) has one too, so it answers at once
  instead of after the 30 s limit. One that is dropped before it starts (a page's "Leave site?" prompt, replaced by another navigation) answers `committed: false`, `ERR_ABORTED`; a URL the
  browser refuses is an error. After a `javascript:` URL the next new document is the answer, as before.
- **Test:** the `navigate-tab` check of `smoke-agents.mjs` compares the URL in the answer, navigates before anything else touches the new tab, and adds a `#fragment`.
- **Measured on 160.1.1 (Linux):** 20 of 20 fresh tabs answered `about:blank`; a second `navigate-tab` during the first got the first one's answer; "Leave site?" with Stay and a `#fragment` answered
  only after 30 s with `loading: true`.
- **State (2026-12-30):** SH-Review: 3 P2 and 1 P3, fixed. Linux and Mac dev builds green on Chromium .89. On Linux all of the cases above answer right and within 0.2 s, smoke-all passes headless, on X11 and
  on Wayland, and so do agent-pin, agent-restore, tab-owner and launch-window. On the Mac the same cases, smoke-all, agent-pin, agent-restore and tab-owner pass. Released in 160.1.2.
