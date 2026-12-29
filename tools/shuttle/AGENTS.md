# Shuttle tooling (instructions for coding agents)

**Shuttle** (Shuttle Browser, by Silkweave) is a deep fork of Chromium specialized for AI agents, for macOS and
Linux: everything agents don't need is physically removed, an MCP server is built in, and tabs show which agent
controls them. Website: https://www.shuttlebrowser.com. The browser source is the fork
(`github.com/shuttle-browser/shuttle`); **this directory (`src/tools/shuttle/`) holds the tooling around it**: GN args,
build/prune/rebrand/smoke scripts, prune manifests, branding assets, docs. Scripts operate on the fork they live in
(`scripts/lib/paths.sh`, `scripts/shuttle_paths.py`: `SHUTTLE_SRC` = `src/`, `SHUTTLE_ROOT` = the gclient checkout).
Nothing here is part of the GN build; tree-wide scripts skip `tools/shuttle/`.

The fork is **public**: no machine names, IPs, user names, absolute home paths or credentials in tracked files.
Machine-local settings go in `~/.shuttle/env`; team notes, handoffs and briefs in the git-ignored `_docs/` (if it
exists, read `_docs/AGENTS-TEAM.md` and your handoff there first).

## Layout

| Path | Contents |
| --- | --- |
| `config/` | GN args (`args-common.gn`, `args-{dev,release,linux,linux-release}.gn`, opt-in `args-lto.gn` = ThinLTO + PGO), `agent-browser-tools.json` (curated page tools), `mojom-salt.txt`, `nfpm-shuttle.yaml` |
| `scripts/` | Build, prune, fix, rebrand, release and smoke-test scripts (see below and `docs/TOOLING.md`) |
| `prune/` | Manifests for `scripts/prune.py` (one per removal batch) |
| `fixtures/` | Small plain-bash tests for the safety gates in `scripts/`, run by `scripts/check-scripts.sh` |
| `assets/` | Logo and icon sources, icon generation, Linux desktop entry |
| `docs/` | `TOOLING.md` (workflow + all gotchas), `REMOVAL-LOG.md` (fork commits and what each removed), `FEATURES.md` (feature ledger: what the fork adds, its upstream touch and probe), `MCP.md`, `LINUX.md`, `BRANDING.md`, `BENCHMARK.md` |

Docs index: `docs/TOOLING.md` (read first: fork strategy, GN args rationale, build, merges, releases, gotchas),
`docs/MCP.md` (in-browser MCP server, agent model, session CDP, page tools), `docs/SERVER.md` (user guide: Shuttle on a server without a screen, as a service), `docs/EXTENSIONS.md` (extensions are global, whose tab a new tab is), `docs/REMOVAL-LOG.md` (what each fork
commit removed, what is kept on purpose), `docs/LINUX.md`, `docs/BRANDING.md` (incl. rebrand mechanics),
`docs/BENCHMARK.md` (RAM benchmark behind the website's numbers, ThinLTO + PGO speed).

## Fork basics

- Fork checkout (`src/` of a gclient checkout): base branch `chromium` = stable Chromium **159.0.8154.53** snapshot (`main` respun onto it 2026-11-28, PR #46; older snapshots kept as `chromium-<major>-<patch>` branches); fork work
  lives on `main`, work in progress on topic branches. Upstream releases are *merged* in, not rebased; afterwards
  rerun the prune and rebrand scripts (see "After an upstream merge").
- Mac and Linux must both build before a removal batch is committed. Windows is removed (WSL2 runs the Linux build).
- Internal code ids, prefs, storage and the Linux binary are named `shuttle`; the MCP server is `shuttle`
  (`.mcp.json` points an MCP client at `http://127.0.0.1:9222/mcp`).
- DevTools is always on (9222 or a free port, see `DevToolsActivePort`), with no approval dialog, no automation
  infobar and `navigator.webdriver` false. `scripts/check-automation.mjs` verifies it (`smoke-all.sh --with automation`).
- `depot_tools` is expected at `~/depot_tools` but not necessarily on `PATH`:
  `export PATH="$PATH:$HOME/depot_tools"`.

## Build

- **Release and other full or near-full builds go to the cloud build VM**, not the Mac or the Linux host:
  `cloud-build/scripts/xbuild-run.sh <mac|mac-lto|linux|linux-lto> [--committed]` (gclient root, private; starts the
  stopped GCP Spot VM, syncs the checkout, builds, fetches the result, stops the VM; `docs/MAC-CROSS-GCP.md` there).
  A clean Mac official build takes ~15 min on c4d-highcpu-192 (~$0.75), against hours on the Mac + sccache-dist or the
  Linux host. Local builds (`build-sccache.sh`, `build-linux.sh`) are for incremental dev builds and smoke tests.
  Ask the maintainer first, as for every build.
- `config/args-common.gn` + `config/args-{dev,release}.gn` are **the** GN args (Linux adds `args-linux.gn`).
- `scripts/build.sh [dev|release] [autoninja args]`: writes the args into `out/Dev` / `out/Release`, runs `gn gen` when
  they change, builds the `chrome` target, logs to `$SHUTTLE_ROOT/logs/build-<Dir>.log`, ends with `BUILD EXIT <rc>`.
  The build scripts enforce the caps themselves (`scripts/lib/build-common.sh`): nice 19, `-local_jobs` 4 on the Mac /
  10 on the Linux host unless given (`SHUTTLE_LOCAL_JOBS`), one build per out dir (lock), ≥ 20 GB free
  (`SHUTTLE_MIN_FREE_GB`); `SHUTTLE_BG=1` adds `taskpolicy -c background`.
  `-local_jobs N` is siso's real cap (`-j` above the core count is ignored); add `-k 0` to collect every error in one
  pass. `SHUTTLE_KEEP_ARGS=1` refuses to change `args.gn`; `SHUTTLE_OUT_DIR=<Dir>` overrides the out dir name;
  `SHUTTLE_GN_EXTRA=<file>` appends a GN args file (e.g. `config/args-lto.gn`, needs far more RAM than an 18 GB Mac).
  `scripts/build-linux.sh` is the Linux counterpart (`docs/LINUX.md`; honors `SHUTTLE_OUT_DIR` and `SHUTTLE_GN_EXTRA`
  too). Official releases append `config/args-lto.gn` (TOOLING "Releases").
  Fix/prune tools read the dev build in `$SHUTTLE_BUILD_DIR` (default `out/Dev`).
- Guards (`lib/build-common.sh`): `build.sh dev` / `build-linux.sh dev` without `SHUTTLE_OUT_DIR` refuse when
  `SHUTTLE_BUILD_DIR` names another dev out dir (they would build `out/Dev`; use that dir's wrapper, e.g.
  `build-sccache.sh`). Every build refuses a near-full rebuild: the out dir was last green
  (`shuttle-last-green.txt`, written with the receipt) on another Chromium version, or more than
  `SHUTTLE_STALE_FILES` (3000) files changed since. `SHUTTLE_ALLOW_FULL=1` goes ahead (ask the maintainer: hours).
  Not caught: a checkout that only touched mtimes (see "After an upstream merge", step 7).
- `scripts/prune-stats.py [--out FILE]`: the fork's tree against its upstream snapshot (`chromium`): files/bytes
  removed, added, changed; per directory (treemap data) and per kind; prune-manifest groups. JSON, about 6 s.
- `scripts/siso-report.py [--cores N] out/<Dir>/siso_metrics*.json`: build-time report (per run, module, step kind,
  toolchain) in Markdown.
- **Build dashboard for the maintainer: `buildmon`** in the private `monitor/` directory next to `src/` (gclient root,
  e.g. `~/projects/shuttle-browser/monitor`). Start it in a visible workerdeck shell (`shell_run`) whenever a build
  runs: `cd <gclient root>/monitor && ./buildmon --dir Sccache` (or `--dir Dev`, `--remote magwin --dir Dev`,
  `--remote shuttle-xbuild`; README there). Read-only TUI: progress/ETA, failures, sccache-dist, hosts, bottleneck.
  Don't use a raw `tail -F` of the log for this.
- `scripts/build-watch.py <Dir>`: quiet build monitor for the agent's own Monitor (progress, first errors, stall
  detection; the sccache-aware copy lives in cloud-build). `scripts/build-errors.sh` lists failed steps while a
  build runs.
- `SHUTTLE_VERSION=<X.Y.Z> scripts/release-mac.sh`: sign, notarize and package a DMG from `out/Release` (needs its
  clean-tree build receipt; writes `release/v<X.Y.Z>/mac/` + `MANIFEST.txt`). Identity and notary profile come from
  `SHUTTLE_SIGN_ID` and `SHUTTLE_NOTARY_PROFILE`; never commit identities or credentials. `SHUTTLE_RELEASE_PREBUILT=<dir>`
  signs an out dir built on another host from this checkout's clean HEAD instead (receipt checked, nothing built).

## Removal workflow

Scout, then confirm borderline items, then manifest, then `scripts/prune.py --apply`, then `git add -A`, then
`scripts/fix-gn-refs.py`, then manual GN/pak/grdp fixes until `gn gen` passes, then `scripts/scan-webui-imports.py`,
then surgery (parallel workers need file ownership and a shared brief), then one `-k 0` build, fix, a fresh-profile
smoke test, and one commit. Details and every gotcha: `docs/TOOLING.md`.

Prune and fix tools: `prune.py` (manifest-driven deletion; manifests in `prune/`), `unread-dirs.py` (dirs no build
reads, `--files` for single unread files, manifest check per platform, `--dump-read-set` / `--read-list` to combine
read sets of other hosts and release builds), `prune-deps.py` (DEPS entries under removed paths), `prune-tests.py` (testonly GN
targets), `prune-policies.py`, `prune-strings.py`, `prune-locales.py` (en-US-only UI), `fix-gn-refs.py`,
`gn-fix-loop.py`, `delete-classes.py`, `scan-webui-imports.py`, `syntax-check-file.sh`,
`add-include.py`, `restore-includes.py`, `restore-strings.py`, `sweep-undeclared.py` (deleted non-code files kept
files still name: undeclared readers a read set misses; run before building any read-set prune).

## After an upstream merge

Worked for 154 → 155 (first merge, 2026-10-14; log in TOOLING "Upstream merges"):

1. Conflicts: modify/delete → `git rm`; `git checkout --conflict=zdiff3 -- <UU files>`, then
   `scripts/merge-autoresolve.py stats|apply ours-deleted,ours-subset <list>` (fork-only deletions; hunks where
   upstream added lines stay conflicted: `show ours-deleted-new,ours-subset-new` and review them), the rest by
   sub-agents per area with a shared brief and `scripts/merge-hunks.py show|take` (compact hunks). Keep DEPS
   `version_file`s (gclient reads them even when unused). Respin onto the full-stable tag before building.
2. `gclient sync -j 4` from the gclient root (default -j hits googlesource HTTP 429).
3. Delete upstream additions in directories the fork deleted entirely (they merge without conflicts: diff
   `--diff-filter=A <base> chromium` against dirs absent at `github/main`, TOOLING 160 log); judge brand-new dirs; rerun `prune/m155.txt`
   and other remove-only manifests (`prune/unread.txt`, `prune/third-party-data.txt`), then `scripts/prune-deps.py
   --apply prune/*.txt` (a DEPS conflict: take upstream's DEPS, keep the V8 lines, rerun it) and, after the green
   build, `scripts/unread-dirs.py` for new unread dirs (`--check` on Mac and Linux before applying).
4. `scripts/prune-locales.py --apply`, `scripts/rebrand.py apply --apply` (keep main's rendered assets if only bytes differ).
   New major: bump `config/mojom-salt.txt` to the new `MAJOR` (release builds refuse a stale salt).
5. `scripts/gn-fix-loop.py` (dry run), then `--apply` until `gn gen` passes; then `scripts/prune-tests.py --apply`, `fix-gn-refs.py --apply`.
   Linux evaluates branches the Mac gen never sees: SH-MagWin's `gn gen` + `check-ninja-inputs.py` before building.
5b. Before step 5's loop: `gn format --dry-run` over all merge-touched .gn/.gni (orphan hunks of deleted test
   targets), live targets the clean merge dropped (main ∩ upstream target names), new upstream test targets by hand.
5c. CDP protocol additions: diff `third_party/blink/public/devtools_protocol/` old vs new snapshot; every new command
   taking a `targetId` or acting browser-wide needs a decision in `session_cdp_filter.cc` (TOOLING gotcha, 160).
6. `scripts/check-ninja-inputs.py` (missing inputs on chrome's graph; restore from `chromium` only if used), the
   undefined-IDS_ and reformat sweeps (TOOLING "Upstream merges"), then a `-k 0` build.
7. Once the merge is green and on `main`: move `main` with `git checkout -B main github/main` (checking out the old
   `main` and then fast-forwarding gives every file the merge touched a new mtime), then refresh the local dev build
   right away (`SHUTTLE_ALLOW_FULL=1`, overnight, the maintainer's go). Otherwise the next small fix pays for the whole
   rebuild (156: ~62k steps, the dev build was still on 155 a week after the merge).

## Smoke tests

`scripts/smoke-all.sh <binary|Shuttle.app> [--with network,push,automation] [--mode headless|x11|wayland]` owns the
browser: own temp profile, `--remote-debugging-port=0` (port from `DevToolsActivePort`), runs the probes, closes the
browser, checks its exit status and the log for fatals, removes the temp dir, prints PASS/FAIL/SKIP and the seconds per
probe. Groups of probes have their own browser; headless, `SHUTTLE_SMOKE_JOBS` (4) run at a time (about 85 s on the Mac). Exit 0 all
passed, 1 a FAIL, 3 something skipped (open, not green). Mac: `nice -n 19 scripts/smoke-all.sh ../../out/Release/Shuttle.app`.
Not covered yet (deferred to the respin trial, owner SH-Lead): a sidecar page-tool call (needs a signed build; the
unsigned `out/Release` sidecar is SIGKILLed), the worker-UAF repro (fork 36) and the badge/speech probe (fork 44).
Probes (`node <probe> <port>`, `scripts/lib/smoke.mjs`): exit 0/1/2 usage/3 skipped, clean up their agents and tabs,
never close the browser, local pages only (anything needing the internet skips unless `SHUTTLE_SMOKE_NET=1`).

| Probe | Checks |
| --- | --- |
| `smoke-cdp.mjs` | WebUI pages load, no JS exceptions/errors outside its `EXPECTED` list, browser context, credentials stub |
| `smoke-mcp.mjs --phase1\|--phase2` | MCP server: agents/identity, isolation, popups, viewport; phase 2 after a restart: persistence |
| `smoke-webmcp.mjs` | WebMCP: `document.modelContext` on by default, `webmcp-tools` / `webmcp-call` (results, errors, timeout, outdated ids, navigation, iframes) |
| `smoke-session-cdp.mjs` | per-session CDP endpoint (optional Playwright / agent-browser via `PLAYWRIGHT_CORE`, `AGENT_BROWSER`) |
| `smoke-tab-guards.mjs` | session lifetime: createTarget tabs close with their connection, idle timeout, `update-session`, `open-session` warning (own launch in smoke-all, `--shuttle-session-idle-timeout=8s`) |
| `smoke-throwaway.mjs <udd>` | throwaway agents: generated id, refusals, in-memory storage (GPU caches only on disk), save-text files and partition dir deleted with the agent, expiry, the cap (own launch in smoke-all, `--shuttle-throwaway-idle-timeout=6s --shuttle-max-throwaway-agents=4`) |
| `smoke-agents-page.mjs [shotDir]` | `chrome://agents` UI |
| `smoke-home-tab.mjs [--after-restart]` | fork 53: one pinned `chrome://agents` home tab per window, CDP can't close it, agent windows close with their last tab; runs first in `smoke-all` |
| `smoke-focus.mjs [windowed]` | fork 45: bringToFront/activateTarget work; `windowed` (manual run, macOS `lsappinfo`): Shuttle not frontmost |
| `smoke-sandbox.mjs` | `chrome://sandbox/` adequately sandboxed (Linux; not built on macOS) |
| `smoke-network.mjs <udd> [lanIp]` | opt-in `network`: network mode (`--shuttle-listen`, access token) |
| `smoke-push.mjs` | opt-in `push`: Web Push subscribe (needs `SHUTTLE_SMOKE_NET=1`, 30-90 s) |
| `check-automation.mjs [udd]` | opt-in `automation` (own launch, `--enable-automation`): no prompt, no infobar, `navigator.webdriver` false |

`scripts/linux-nsw-check.sh` stays a manual Linux helper (`docs/LINUX.md`); `scripts/check-cache-purge.sh <binary>` is
the manual check for fork 88's cache purge (needs a profile in the real app-data dir; TOOLING).
`scripts/test-tab-owner.mjs <binary>` checks fork 93 (own launch, headless, about 40 s): whose tab a new tab is.
`scripts/test-agent-pin.mjs <binary>` checks forks 94, 97 and 98 (own launches, headless, about 15 s): an agent's pinned or
open page isn't saved as the user's, and its tab isn't unloaded.
`scripts/test-delete-agent.mjs <binary>` checks fork 99 (own launch, headless, up to 30 s): `delete-agent` answers while the startup isn't complete.

Helpers: `scripts/test-browser.sh [close]` (manual test browser on 9333 with two agents, mktemp profile), `scripts/mcp-call.mjs <port> <tool> '<json>'`,
`scripts/launch-shuttle.sh` (interactive run on 9222),
`scripts/fetch-agent-browser.sh <Helpers-dir>` + `scripts/gen-page-tools.mjs` (page-tool sidecar and generated tool list),
`scripts/linux-install-desktop.sh` (per-user desktop entry), `scripts/package-linux.sh` (Linux tarball), `scripts/package-deb.sh` (.deb + .rpm from the tarball),
`scripts/bench-ram.mjs` (RAM benchmark), `scripts/bench-speed.mjs` (Speedometer 3.1 + cold start A/B of builds; both `docs/BENCHMARK.md`).

## Rules and top gotchas (full list in `docs/TOOLING.md`)

- Smoke-test with `scripts/smoke-all.sh` (it owns the temp profile, the launch and `Browser.close`; probes never
  close the browser). Run smokes **`--headless`**: agent tabs create windows that pop in front of whatever the user is doing. Windowed runs only for
  window behavior.
- Never send keystrokes or AppleScript to the desktop GUI; drive the browser over CDP
  (`--remote-debugging-port`, Node's global `WebSocket`) and ask a human for keyboard tests.
- Never commit `build/util/MINIBRANCH` in the fork.
- Don't run full-tree `git grep` in parallel; scope searches to directories.
- Dev builds crash on WebUI JS errors and `DUMP_WILL_BE_NOTREACHED`; a WebUI page whose Mojo handler was removed
  fails at startup.
- Official (release) builds link with export lists and can break where dev builds don't: check
  `chrome/app/app.exports` and `framework.exports` after removals.
- Keep the Mac on power with the lid open during long builds (lid closed on battery stops them).
- Never load the Mac to full CPU: it is the maintainer's workstation and a full-load build cuts them off (no input,
  no messages). The scripts set nice 19 + `-local_jobs` (4 on the Mac); don't add `taskpolicy -c background` (E-cores
  only, ~14× slower) unless asked. Run builds in a shell the maintainer can watch; stop if the load climbs. Don't kill a
  build early
  to read its step count: killed runs leave regenerated outputs (protoc, mojom) that cascade.
- Run `scripts/check-scripts.sh` before every tooling commit (syntax per interpreter, shellcheck, `fixtures/`). A
  changed safety gate gets one fixture that fails on the old bug and passes after the fix; no test framework.
- Keep branded surfaces consistent with `docs/BRANDING.md`.
- No secrets in tracked files: API keys go in the environment or `_docs/.env`, signing material stays in the keychain.
- Before pushing the fork (it is public): secret scan of `tools/shuttle/` and the new commits (gitleaks, low priority:
  `nice -n 19`, `GOMAXPROCS=2`, scoped to `tools/shuttle/` + `github/main..HEAD`, never the full Chromium history;
  on a merge branch add `^chromium` so the upstream snapshot commit is skipped).
