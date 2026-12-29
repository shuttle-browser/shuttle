# Tooling and gotchas

The tooling lives in the fork at `src/tools/shuttle/` (scripts, GN args, prune manifests, docs, branding). The scripts are
repo-relative: `scripts/lib/paths.sh` (shell) and `scripts/shuttle_paths.py` (Python) resolve `SHUTTLE_SRC` = the fork
(`src/`) and `SHUTTLE_ROOT` = its parent (the gclient checkout: `logs/`, `release/`); both can be overridden by env.
Machine-local settings live in `~/.shuttle/`: `env` (sourced by both resolvers, e.g. `SHUTTLE_BUILD_HOST` = ssh alias
of the Linux build host for `publish-packages.sh`) and the default profile. Tree-wide scripts (`prune*.py`,
`fix-gn-refs.py`) skip `tools/shuttle/`; `rebrand.py` only touches its explicit file list.
Team-only notes go in the git-ignored `_docs/`.

**Build dirs:** `out/Dev` (dev args) and `out/Release` (official), on the Mac and on the Linux host. Scripts that read
a dev build (`prune.py`, `prune-tests.py`, `gn-fix-*.py`, `build-errors.sh`, `syntax-check-file.sh`,
`check-ninja-inputs.py`, `launch-shuttle.sh`) default to `out/Dev` (`SHUTTLE_BUILD_DIR` overrides).

## Fork strategy

- **V8 comes from `github.com/shuttle-browser/v8`** (fork 47): `upstream` = V8 snapshots, `main` = + the fork's V8 patches (v8.h; since 156 `:v8_snapshot` as a public dep of `//v8`, see the 156 gotcha).
  When a merge moves upstream's `v8_revision` (the merge conflicts on that DEPS line: keep ours, note theirs), in
  `v8/`: `git fetch --depth=1 https://chromium.googlesource.com/v8/v8.git <theirs>`, `git commit-tree
  FETCH_HEAD^{tree} -p origin/upstream -m "V8 <version> (snapshot)" -m "Tree of upstream V8 <version> (commit
  <theirs>) ..."` → push as `upstream`; `git merge` it into `main` (3-way, only changed files touched), push; then DEPS
  `v8_revision` + `git update-index --cacheinfo 160000,<new main>,v8`. Existing checkouts whose `v8` remote is still
  googlesource: `git -C v8 remote set-url origin https://github.com/shuttle-browser/v8.git && git -C v8 fetch origin`
  before `gclient sync`, else gclient moves `v8/` aside and reclones (new mtimes on every V8 file).
- **Merge upstream, never rebase.** Branch `chromium` = one snapshot commit per stable tag (no upstream history; the
  full history is ~50 GB): `git fetch --depth=1 origin refs/tags/<new>:refs/tags/<new>`, then on `chromium`
  `git commit-tree <new>^{tree} -p chromium -m "Chromium <new> (snapshot)" -m "Tree of upstream tag <new> (commit
  <full upstream SHA>), imported without history. ..."` (the body records tag + upstream SHA: keep that format, it is
  the traceability link), move `chromium` to it. Diff of two
  snapshots = the upstream change. `main` merges `chromium`; modify/delete conflicts resolve to the deletion.
  `build/util/lastchange.py` falls back to the newest commit (snapshots have no `Change-Id`): keep that edit.
- **Keep the engine close to upstream.** V8, Blink, `content/`, `net/`, `third_party/` stay as unmodified as possible
  (security fixes must merge cheaply; agents browse arbitrary sites). Deep cuts go into the shell (`chrome/`,
  `components/`); new fork code goes into its own dirs (`chrome/browser/shuttle/`) so merges rarely touch it.
- **Two mechanisms:** prune manifests (`prune/*.txt` + `scripts/prune.py`) delete whole areas; code edits are normal
  fork commits. **Remove everything first, then build once** (`-k 0`), with seconds-cheap checks in between
  (`git grep` for dangling symbols, `gn gen`, `gn check`): building per step recompiles the dependents of edited
  shared headers again and again. Commits stay per area (merge conflicts stay per area), not each guaranteed to build.
- **Tests:** tests of removed code are deleted. Only the `chrome` target is guaranteed to build; Chromium's own test
  suites aren't run. Resources (grit, rollup, TS read undeclared inputs) are deleted only with their feature and
  `.grd` entries, never by the "unused" analysis.
- After big prunes do a clean Release build: an incremental build doesn't re-run actions, so a deleted but undeclared
  action input only shows on a clean build.

## GN args rationale

- **Trim the shell, not the engine; prefer runtime defaults over build-time removal.** Every non-default GN arg is an
  untested config: keep one only if it helps measurably, and drop an arg that breaks the build rather than patching
  around it. Args blocked by upstream asserts on Mac are commented in `config/args-common.gn`.
- **Never turn off:** printing (CDP `Page.printToPDF`), extensions (DevTools and extension users), `enable_swiftshader`
  (software GPU for headless/VMs), supervised users (asserted on). `enable_pdf` and print preview are off since fork
  74 (Toby, 2026-12-04: agents don't view PDFs; a PDF link downloads).
- **Rejected:** x86 SIMD flags (arm64), `-O3` for third-party / `-ffp-contract=fast` (no gain on Apple silicon;
  fp-contract changes float results vs Chrome), Widevine (needs Google's signing).
- **Privacy Sandbox fully off** (feature defaults, sandbox reported restricted so no consent UI, Topics / Protected
  Audience / Attribution Reporting / Shared Storage / Private Aggregation off). Kept: CHIPS, storage partitioning, the
  default third-party-cookie policy (web compat; agents need working SSO).
- **Release:** official, arm64, open codecs only. ThinLTO + PGO is opt-in: `config/args-lto.gn` (`use_thin_lto = true`,
  `chrome_pgo_phase = 2`) appended to the release args. 155.1.1: Speedometer 3.1 +36.8 %, +9 % build time
  (`docs/BENCHMARK.md`). Its final link peaks at ~156 GB RAM, far more than an 18 GB Mac has, so it needs a big build
  host. PGO also needs `checkout_pgo_profiles = True` in `.gclient` `custom_vars` + `gclient runhooks` (Chrome's
  profile and V8's builtins profiles) and the pins `chrome/build/{mac-arm,linux}.pgo.txt` (fork commit 48).

## Build

- `config/args-common.gn` + `config/args-{dev,release}.gn` are **the** GN args.
  `scripts/build.sh` writes them into `out/<Dir>/args.gn` and re-runs `gn gen` when they
  change. Six args are commented as "blocked": upstream asserts or unconditional deps on Mac,
  so they need source surgery instead.
- `scripts/build.sh [dev|release] [autoninja args]` (`out/Dev` / `out/Release`) runs under `caffeinate`, logs to
  `$SHUTTLE_ROOT/logs/build-<Dir>.log`, ends with `BUILD EXIT <rc>`. Run it in a visible workerdeck
  shell (`shell_run`). Caps in code (`scripts/lib/build-common.sh`, shared with `build-linux.sh`): nice 19,
  `-local_jobs` 4 on the Mac / 10 on the Linux host unless given (`SHUTTLE_LOCAL_JOBS`), one build per out dir (lock),
  ≥ 20 GB free (`SHUTTLE_MIN_FREE_GB`); `SHUTTLE_BG=1` adds `taskpolicy -c background`.
  Add `-k 0` to collect all errors in one pass.
- Hooks: `SHUTTLE_OUT_DIR=<Dir>` builds into `out/<Dir>` instead (`build-linux.sh` too); `SHUTTLE_GN_EXTRA=<file>`
  appends a GN args file to `args.gn` (e.g. `config/args-lto.gn`); `SHUTTLE_KEEP_ARGS=1` refuses to change `args.gn`.
- `scripts/build-watch.py <Dir> [--step 10] [--stall 10]`: **the** build Monitor (macOS + Linux).
  Every stdout line is a notification, so it stays quiet: progress every `--step` % with rate/ETA
  (skips Siso's inflated first total), the first error of each FAILED step deduped by message,
  "STALLED" after `--stall` min without a finished step, and one summary line at
  `BUILD EXIT` (failure counts by message). `--health-cmd <cmd>` (optional, no default) reports a health check's
  output when it changes. Reads only new output unless `--from-start`.
  Arm: Monitor `scripts/build-watch.py Dev` (timeout 30 min; re-arm on expiry).
  Expires after 30 min; re-arm. siso's step total shifts while it schedules, so early ETAs
  are low. Error details: `out/Dev/siso_output`.
- **Run long builds where a workerdeck reload can't kill them.** A workerdeck hot reload/restart
  ends every `shell_run` shell ("server_stopped"); it killed two B2d builds. The maintainer avoids reloads
  during builds; Siso resumes where it stopped, so just restart.
- `scripts/siso-report.py [--cores N] out/<Dir>/siso_metrics*.json`: build-time report (per run, module, step kind,
  toolchain) in Markdown.
- `scripts/bench-speed.mjs [--rounds N] [--starts N] <label>=<binary|App.app> ...`: Speedometer 3.1 + cold start A/B
  of builds, interleaved, fresh temp profile per launch (`docs/BENCHMARK.md`).

## Removal workflow (worked for A, B1, sweep 1, B2a, B2c)

1. Scout (one Sonnet agent, scoped dirs, read-only) → confirm borderline items with the user.
2. Manifest `prune/<name>.txt` with `remove` rules → `scripts/prune.py [--apply]`.
3. `git add -A` (not `build/util/MINIBRANCH`) → `scripts/fix-gn-refs.py --apply`.
4. Manual GN fixes, then `gn gen out/Dev` until clean: generated inputs (`$root_gen_dir/...pak`
   in `chrome/chrome_paks.gni`, `.grdp` lists in `ui/webui/resources/BUILD.gn` and
   `chrome/test/data/webui/BUILD.gn`, `mojo_files` lists, json_to_struct/mojom targets left
   with empty sources).
5. `scripts/scan-webui-imports.py` (3s) for TS imports of deleted files.
6. C++/TS surgery (parallel agents need explicit file ownership + a shared brief; template:
   `_docs/agent-briefs/b1-surgery-brief.md`), verify each file with `scripts/syntax-check-file.sh`.
7. One `-k 0` build, fix FAILED steps, smoke test with `scripts/smoke-all.sh` (own temp profile), commit.

## Prune and fix scripts

- `scripts/unread-dirs.py [--check prune/<m>.txt]`: directories no tracked file of which the build reads (prune.py's
  used set + `.gn`/`args.gn` path values), largest first; `--check` lists manifest `remove` entries this machine's
  build reads (exit 1). Linux: `--no-official` on its own `out/Dev`. `scripts/prune-deps.py [--apply] prune/<m>.txt`:
  drops DEPS entries, hooks and recursedeps under `remove` paths (honors `keep`). Rerun both after every merge.
- `scripts/prune.py [--apply] prune/<manifest>.txt`: rule types `remove`, `dir`, `segment`,
  `suffix`, `ext`, `deadtree`, `deadfiles`, `keep`. `remove <path>` deletes unconditionally; a
  manifest with only `remove`/`keep` runs in seconds. Other rules delete only files no build
  config reads ("used" = siso inputs ∪ deps log filtered to live outputs ∪ gn files ∪ files
  referenced by `.grd` ∪ DEPS hooks ∪ a temporary official config). Resource files (images,
  TS/JS/CSS/HTML, JSON, `.xtb`, `.grd`) are only pruned by `dir`/`remove` rules. Run after a
  successful Dev build so the deps log is current.
  **"Used" is the Mac build only:** since Linux is back, a full `--apply` of `platforms.txt`/`deadcode.txt` would
  delete ~3k files Linux builds (ozone, dbus, `*_linux`). Dry-run, intersect with the files you mean to touch (after a
  merge: `git diff --name-only --diff-filter=A main <branch>`), and turn the safe ones into `remove` rules (155: 59 → 11).
- `scripts/fix-gn-refs.py [--apply] [scope ...]`: strips dangling references to paths deleted by
  the *staged* change; reports the rest as `FIX`. 4s for the whole tree.
- `gn check out/Dev --fix` adds direct deps lost with removed `public_deps`. ~1,000 "Source file
  not found" errors and a few ChromeOS include errors predate batch A; ignore.
- `scripts/build-errors.sh <output-substring>`: errors of matching FAILED steps.
- `scripts/syntax-check-file.sh [--flags-from <failed-step-substring>] <src.cc>...`: `-fsyntax-only` with each
  file's own flags from a cached compile DB of `$SHUTTLE_BUILD_DIR` (default `out/Dev`; `/tmp/sh-compdb<dir>.tsv`,
  rebuilt from `ninja -t compdb` when `build.ninja` changes; ~2.5s/file), or with a failed step's flags from
  `siso_output` (`--flags-from`, for files not in the graph). Exit 1 on compiler errors or a file without a command,
  2 on setup errors. It drops a `cc_wrapper` (`sccache`/`ccache`) from the command: with `out/Sccache`, calling
  sccache started an idle server without the dist config, and `build-sccache.sh` then refused ("no build servers
  reachable") until that server was stopped (2026-10-30). Load-limited since B2d (4 parallel agents pegged the build Mac): at most
  `SHUTTLE_SYNCHECK_SLOTS` (default 2) checks machine-wide, under `nice`. Read-only, safe without a
  build running, but generated headers are from the last build (edited `.mojom` = stale).
  To check against edited mojoms, regenerate bindings into a temp dir and add `-I` (B1 agent 2
  did this in `/tmp/mj`).
- `scripts/add-include.py <file> <header>` (cwd `$SHUTTLE_ROOT/src`): sorted include insert.

## Linux packages (.deb/.rpm)

`scripts/package-deb.sh <shuttle-linux-x64.tar.xz> <version> [dest]` builds `shuttle_<v>_amd64.deb` and
`shuttle-<v>-1.x86_64.rpm` (each with a `.sha256`) from the released tarball. The packages are therefore built from the exact
bytes users download, and the script checks the tarball's `.sha256` first. It uses nfpm with `config/nfpm-shuttle.yaml`,
rendered by envsubst; the maintainer scripts are in `assets/linux/deb/{postinst,postrm}` and are shared by deb and rpm.
A lintian pass at the end is advisory. Each run takes about 2 min (xz). `dest` defaults to the tarball's directory.

- **Needs:** nfpm, installed as the release binary into `~/.local/bin` after checking it against `checksums.txt`
  (2.48.0). Also dpkg-dev, for the dpkg-shlibdeps cross-check. lintian is optional.
  Env: `SHUTTLE_NO_RPM=1` (deb only), `SHUTTLE_NO_LINTIAN=1` (skips the advisory lintian pass, ~4 min), `NFPM=<path>`.
- **Version:** use the Shuttle version (`155.1.0`, see "Releases" for the scheme), not the full Chromium version, which
  goes into the description. Test builds use `155.1.0~test1`, because "~" sorts before the release. The deb Version gets
  nfpm's release suffix (`155.1.0-1`), but the file name doesn't. 155.x sorts above 0.1.x, so upgrades from 0.1.4 work.
- **Layout:**
  - `/opt/shuttle/` holds the tarball tree, minus `README-LINUX.txt`. Shared libraries are 0644.
  - `chrome-sandbox` is 4755 root:root inside the archive, and postinst re-asserts it.
  - `/usr/bin/shuttle` is a symlink.
  - `/usr/share/applications/shuttle.desktop` (Exec=/usr/bin/shuttle) and hicolor icons 24/48/64/128/256 named `shuttle.png`.
  - `/usr/share/doc/shuttle/copyright` (DEP-5).
  - `/usr/share` files are listed one per entry, so the rpm doesn't claim system directories like
    `/usr/share/icons/hicolor`.
  - postrm never touches `~/.config/shuttle`.
- **Gotcha: Depends/Requires are curated, and only the package *names* are checked automatically.**
  - dpkg-shlibdeps on a new build host overstates minimum versions:
    - libc6 >= 2.34 comes from the libdl/libpthread stubs, but the real maximum is GLIBC_2.28 (the agent-browser
      sidecar; shuttle itself needs 2.25).
    - libgbm1 >= 21.1 comes from *weak* symbols, but Debian 11 only has 20.3.5.
    - libxcomposite1 >= 0.4.6 comes from the host's shlibs file.
  - It also only knows the host's t64 names.
  - So minimums follow upstream Chrome's expected deps (same sources, same bullseye sysroot), with libc6 >= 2.28, and every
    renamed package gets a t64 alternative (`libasound2t64 | libasound2`).
  - The rpm Requires are sonames (`libX.so.N()(64bit)`, `libc.so.6(GLIBC_2.28)(64bit)`, `libnss3.so(NSS_3.39)(64bit)`).
  - Not listed: the libraries we ship (libEGL, libGLESv2, libvulkan, swiftshader) and the Qt shims' deps. Chrome loads
    `libqt5/6_shim` only when Qt is installed, so they stay optional.
  - **Every build cross-checks the lists:**
    - every package from dpkg-shlibdeps must be in the deb list;
    - every ELF NEEDED soname not shipped by us must be in the rpm list;
    - the maximum `GLIBC_` symbol must be <= 2.28.
  - On a mismatch the build fails with `DEPS: … missing`. After a Chromium merge, add the package (deb, plus a t64
    alternative if its name ends in t64) and the soname (rpm). Raise libc6/GLIBC only when the maximum `GLIBC_` goes
    past 2.28.
- **Recommends:** `libgtk-3-0t64 | libgtk-3-0 | libgtk-4-1`, ca-certificates, fonts-liberation; the rpm gets
  the same as weak deps, plus xdg-utils. The deb only *suggests* xdg-utils (after 160.1.0, issue #78): on a server its own
  recommends brought in `cpp`, `zutty` and 41 Perl packages (minimal Ubuntu 24.04: 251 new packages, now 168). Without it,
  mailto links and "show in folder" only log an error (without a D-Bus file manager). GTK is dlopened. Headless and agent use runs without it: Debian 12 with `--no-install-recommends`
  installs 60 packages instead of 233, and smoke-mcp is clean.
- **Repo source** (build switch, off by default):
  - Enable with `SHUTTLE_PKG_REPO_SOURCE=1 [SHUTTLE_PKG_REPO_URL=…]` (default `https://pkg.shuttlebrowser.com`). The key
    comes from `assets/linux/repo/shuttle.asc` (gpg on the build host dearmors it for the deb).
  - The deb ships it as `/usr/share/keyrings/shuttle-archive-keyring.gpg`, the rpm as `/etc/pki/rpm-gpg/RPM-GPG-KEY-shuttle`.
  - deb, on `configure`: postinst writes `/etc/apt/sources.list.d/shuttle.list` (marker comment,
    `deb [arch=amd64 signed-by=…] <url>/apt stable main`). rpm, on install/upgrade: `/etc/yum.repos.d/shuttle.repo`
    (`<url>/rpm/stable`, `gpgkey=file:///etc/pki/rpm-gpg/…`). Skipped if any source already mentions the URL.
  - apt purge / rpm erase removes the file, but only if it still carries the marker.
  - Enable it only once the repo is live; a source pointing at a dead repo breaks `apt update` / `dnf`.
  - Once it has shipped, **every later package must ship the key too**. Otherwise an upgrade deletes the keyring the list
    points at, and `apt update` fails on the signature.
- **Test, with no Docker:**
  - Use throwaway WSL distros from minimal Docker Hub images, fetched through the registry API; `wsl --import` each one.
  - Install as root, then run Shuttle as a normal user.
  - Run headless smokes (smoke-mcp, smoke-session-cdp) from the build distro on a non-9222 port. WSL distros share one
    network.
  - Exercise the setuid path with `--disable-namespace-sandbox`. Negative control: with mode 0755 Shuttle aborts with the
    FATAL "SUID sandbox helper … not configured correctly".
  - Then upgrade, remove and purge, and check the profile is kept.
  - Unregister each distro afterwards.

## Package repo (pkg.shuttlebrowser.com)

- **Layout** (R2 bucket `shuttle-packages`, Silkweave account, custom domain `pkg.shuttlebrowser.com`):
  - apt at `/apt` (suites `stable` + `testing`, component `main`, amd64; one shared `pool/`), dnf at `/rpm/<suite>`
    (`/rpm/shuttle.repo`, `/rpm/shuttle-testing.repo`).
  - Key at `/shuttle.asc` (armored, for dnf) and `/shuttle.gpg` (binary, for apt `signed-by`); `/index.html` has the
    setup lines.
- **Signing key:** "Shuttle Browser packages <packages@shuttlebrowser.com>", RSA 4096, expires 2031-10-12, fingerprint
  `81D0827DDC5004E5CCCD674943FDBF62DB5D8304`. The public key is `assets/linux/repo/shuttle.asc`. The private key and its
  passphrase live only in the maintainer's Mac keyring (backup: Bitwarden). Before expiry, extend it (`gpg --quick-set-expire`),
  re-export `shuttle.asc` and re-run the publish script with no files, so the metadata and key are re-uploaded.
- **Publish:** `scripts/publish-packages.sh [--suite stable|testing] [--dry-run] <deb> <rpm>` on the Mac (each file needs its
  `.sha256` and an entry in the `MANIFEST.txt` next to it; wrangler pinned to an exact version).
  - It signs the rpm with `rpmsign` (brew `rpm`; v4 RSA/SHA256 header signature) and builds the metadata on
    `$SHUTTLE_BUILD_HOST` (`apt-ftparchive`, `createrepo_c --general-compress-type=gz`; needs `apt-utils createrepo-c`).
    Then it signs `InRelease`/`Release.gpg`/`repomd.xml.asc` on the Mac and uploads the changed files with wrangler.
  - Upload order: packages and hashed metadata, then signatures, then `InRelease`/`repomd.xml` last.
  - Packages and `repodata/<hash>-*` are cached as immutable; everything else is `no-cache`, so apt never sees a stale
    `Packages` next to a new `InRelease`.
  - The master copy is `$SHUTTLE_RELEASE/pkg-repo` (`.state/`: suite lists, rpm input hashes, upload manifest). R2 is
    the published copy; nothing lists the bucket. Versions are immutable: a file name already published with other bytes
    is refused.
  - Release flow: publish to `testing`, install-test, then publish the same files with `--suite stable`.
  - dnf (`repo_gpgcheck=1`) asks once to import the key. Without `-y` and with no tty it waits forever, e.g. an
    unattended `dnf makecache` after installing a package with the repo switch on. The installer pre-imports the key
    (`rpm --import`). The package can't do that itself: a scriptlet can't run `rpm` (the rpm database is locked).
  - Needs `SHUTTLE_CF_ACCOUNT` in `~/.shuttle/env`, wrangler logged in (run from `$SHUTTLE_ROOT/shuttle-website`), and
    `pinentry-mac` as the gpg-agent pinentry (no tty in agent shells). pinentry-mac reads the saved passphrase from the
    macOS Keychain, so signing shows no dialog; without brew `gnupg` + `pinentry-mac` it fails with "No pinentry".
- **ssh joins arguments:** `ssh host bash -s -- "$a" "$b c"` sends one command line, so `"$b c"` arrives as two words.
  Pass lists as separate words and rebuild them on the remote side (`shift; LIST="$*"`).
- **Installer** (`curl -fsSL https://get.shuttlebrowser.com | bash`): source `assets/install.sh`, copied to the website's
  `public/install.sh`; the website Worker serves it for the host `get.shuttlebrowser.com`. Copy and deploy the website
  after every change.
  - Counting (2026-10-14): the Worker logs installer fetches, `/dl/<file>` release downloads (302 to the GitHub
    release asset; the installer passes `?via=installer`, the site's buttons `?via=site`) and `/INSTALL.md` /
    `/llms.txt` reads into D1 `shuttle-stats` (no IPs, coarse client class). Checksums still come straight from GitHub.
    Read with the website's `scripts/stats.sh [days]`. New release file names must match `RELEASE_FILE` in
    `worker/index.js`, and `SITE.dmg/deb/rpm` in `src/data/site.ts` carry the version.
  - macOS: the DMG named in the latest release's `SHA256SUMS`, checksum-checked, `ditto` into `/Applications` (or
    `~/Applications`).
  - Linux: the apt/dnf repo with sudo; otherwise the tarball into `~/.local`.
  - At the end: "Start Shuttle now? [Y/n]", read from `/dev/tty` (with `curl | bash` stdin is the script). No terminal
    (CI, agents) → no prompt, no launch. `SHUTTLE_LAUNCH=ask|yes|no` overrides it. The launch passes
    `--shuttle-open-agents` (macOS `open -a … --args`, Linux `setsid -f`, stdin `/dev/null`), so it opens chrome://agents;
    Linux only with `DISPLAY`/`WAYLAND_DISPLAY` and not as root. Test the prompt with `expect`; `script(1)` with piped
    input sends EOF before the answer arrives.
  - Linux without `DISPLAY`/`WAYLAND_DISPLAY`: the closing hint suggests `shuttle --headless` (fixture `install-display.sh`). No
    warning about a possibly wrong machine (Toby, 2026-12-29: not ours to solve).
  - Test without touching the real install: `SHUTTLE_APPS_DIR=/tmp/x bash assets/install.sh` (Mac),
    `HOME=/tmp/x SHUTTLE_METHOD=tarball bash install.sh` (Linux); the repo path needs a throwaway distro or VM.
    `curl -fsSL https://get.shuttlebrowser.com | SHUTTLE_CHANNEL=testing bash` installs from `testing`. The variables
    go on the `bash` side: `SHUTTLE_CHANNEL=testing curl … | bash` only sets it for curl and installs `stable`.

## Releases

**Versioning** (from the release after 0.1.4; Toby, 2026-10-16): `<Chromium major>.<minor>.<patch>`, e.g. `155.1.0`.
The major is the Chromium stable major the release is based on; the minor counts Shuttle feature releases on that
base and resets to 0 at each upstream merge (the first release on Chromium 156 is `156.0.0`); the patch is for fixes
and Chromium security patch pickups. 0.1.4 (Chromium 155) counts as 155.0, so the next release is `155.1.0`. The full
Chromium version (`155.0.8059.80`) goes into the release notes and package descriptions; the Mac app's
`CFBundleShortVersionString` stays the Chromium version (`chrome/VERSION`). Breaking changes to the MCP/CDP surface
aren't signaled by the major: call them out in `NOTES.md`. Tags: `v155.1.0`.

Official releases are ThinLTO + PGO builds (Toby, 2026-10-20; `docs/BENCHMARK.md` "ThinLTO + PGO"): every build
step below runs with `SHUTTLE_GN_EXTRA=config/args-lto.gn`, packaging included (the receipt pins `args.gn`). It needs
`checkout_pgo_profiles = True` in `.gclient` (then `gclient runhooks`) and a host with far more RAM than an 18 GB Mac
(the final link peaked at 156 GB). Plain `release` builds without it stay fine for testing.

1. `scripts/build.sh release -k 0`: official `out/Release`; `gn gen out/Release` +
   `scripts/check-ninja-inputs.py out/Release` first. After a Chromium bump it is a full rebuild. Build from a clean, committed tree: a successful `chrome` build writes
   `out/Release/shuttle-build-receipt.txt` (source SHA, clean flag, `chromium` base, args.gn/DEPS/gitlink hashes,
   clang + depot_tools revisions; `scripts/lib/receipt.sh`) and packaging refuses without a matching one. Smoke it: `scripts/smoke-all.sh out/Release/Shuttle.app`.
2. `SHUTTLE_VERSION=<X.Y.Z> SHUTTLE_SIGN_ID=<Developer ID SHA-1> SHUTTLE_NOTARY_PROFILE=<notarytool profile>
   scripts/release-mac.sh`: checks the receipt, builds the packaging tools through `build.sh` (`SHUTTLE_KEEP_ARGS=1`,
   refuses if that rebuilt chrome), adds the pinned agent-browser sidecar, signs, notarizes + staples app and DMG,
   verifies with spctl/stapler. Output `$SHUTTLE_ROOT/release/v<X.Y.Z>/mac/` (refused if it exists) with
   `MANIFEST.txt` (receipt, sidecar + DMG sha256); rename the DMG to `Shuttle-<X.Y.Z>-arm64.dmg` for the release.
   Identity and notary credentials stay in the keychain. `--no-notarize` signs only (skips Gatekeeper/stapler checks).
   `SHUTTLE_RELEASE_PREBUILT=<dir>` signs an out dir built on another host instead (`Shuttle.app`, `Shuttle Packaging/`,
   `args.gn`, receipt; nothing is built): its receipt must match this checkout's clean HEAD except `depot_tools`, and
   the caller verifies its `args.gn`.
   It also writes `<X.Y.Z>` to `shuttle-version` in the framework's `Resources` before signing: the update check
   (fork 70) reads it, and builds without it never check.
3. Linux: `scripts/build-linux.sh release` (same `SHUTTLE_GN_EXTRA`), `SHUTTLE_VERSION=<X.Y.Z> package-linux.sh` (tarball + receipt +
   `release/v<X.Y.Z>/linux/MANIFEST.txt`; writes `shuttle-version` next to the binary for the update check), `SHUTTLE_PKG_REPO_SOURCE=1 package-deb.sh` (.deb + .rpm, hashes appended
   to the manifest), Linux
   smokes and an upgrade test from the previous version (`docs/LINUX.md`).
4. `release/v<X.Y.Z>/`: `NOTES.md` (Chromium base, changes, downloads table, known limits), `SHA256SUMS`, then
   `gh release create v<X.Y.Z> -R shuttle-browser/shuttle --target <full SHA> --title "Shuttle <X.Y.Z>" --notes-file
   NOTES.md --latest <files>` (a short SHA fails with HTTP 422), `scripts/publish-packages.sh` for the apt/dnf repo,
   then the website's version and download links. Pass `publish-packages.sh` the packages in `release/v<X.Y.Z>/linux/`
   (it wants each file's `.sha256` next to it; the hard links in `release/v<X.Y.Z>/` have none and fail with "no
   <file>.sha256" before anything is signed). Order: `--suite testing`, upgrade test from the previous version on
   SH-MagWin (apt + dnf, fresh WSL distros), then `--suite stable` (each run re-signs both suites' metadata; with the
   key cached in gpg-agent there is no passphrase dialog, as for 159.1.0). The repo's `.rpm` gets an OpenPGP header
   signature, so its sha256 differs from the GitHub asset (+608 bytes; payload and header digest identical): compare
   upgrade-test downloads with `rpm2cpio`/`SHA256HEADER`, not the file hash.
   Fast path (159.1.0, 2026-12-02, no Chromium change): VM mac-lto 6 min + linux-lto 13 min, signing parallel to Linux
   packaging, upgrade test ~1 h; go to stable + website in ~2 h. Before publishing, run the signed app against a local
   `latest.json` with a newer version (`--shuttle-update-check-url`): the banner proves the shipped `shuttle-version`.
5. After a Chromium bump or a tool change, update the root `README.md`: the Chromium badge, the "Status and limits"
   version line and the tool counts (17 native in `kTools`, 25 page tools in `config/agent-browser-tools.json`;
   `docs/MCP.md` lists both). A third-party review on 2026-10-16 quoted the stale numbers back at us.

## Upstream merges

First merge 154.0.8037.129 → 155.0.8059.80 (2026-10-14): 26,748 upstream files changed; 12,877 modify/delete +
453 content conflicts (1,110 hunks); conflicts resolved in ~20 min (script + 4 Sonnet + 1 Opus), `gn gen` green
~65 min after the merge. Steps: AGENTS.md "After an upstream merge". Gotchas:
- **Rename detection carries upstream edits onto fork files.** A fork file copied from an upstream file the fork
  deleted counts as a rename: `resources/agents/BUILD.gn` received upstream's `assert(is_android)`. After the merge,
  diff every fork-added file (`git diff --no-renames --diff-filter=A <old snapshot> main`) against main.
- **Clean merge hunks land in the wrong place** when the fork deleted their context: a misplaced `} else {` in a
  BUILD.gn, a lost `</message>` in generated_resources.grd (grit fails and blocks most of chrome). Parse every
  changed .grd/.grdp with an XML parser before building.
- **Auto-resolved "ours-deleted" hunks drop upstream's new lines** (≤5 by default): a few were real deps on targets
  upstream moved code into (`views:idle_bubble`, `views/extensions:*_impl`). gn's "Label not in deps" and the link
  show them.
- **Hunk-level "ours" in test BUILD files splices upstream additions** into nonsense: take main's whole file instead.
- **gclient reads DEPS `version_file`s even when the dep's condition is false**: pruning them breaks `gclient sync`
  (prune.py now keeps them). The location-tags hook fails on DIR_METADATA mixins into pruned dirs and `tast_control`
  reads pruned chromeos/ files: both fixed in the fork (they had failed silently since the ChromeOS prune).
- **New prunes leave DIR_METADATA mixins dangling** (155: `metadata/browser_actuator/DIR_METADATA` →
  `components/browser_actuator/COMMON_METADATA`): the location-tags hook fails and gclient skips every later hook.
  After a prune, grep all DIR_METADATA `mixins:` for paths that no longer exist.
- **Removed gitlinks stay on disk** (155: upstream `agents/`): gclient says "no longer part of this client" but
  keeps the dir without `-D`; delete it by hand on each checkout (MAGWIN too).
- **Don't push to MAGWIN's checked-out branch** (`receive.denyCurrentBranch=ignore`): the ref moves under the
  worktree and `git status` shows the whole diff as staged. Push to `incoming/<branch>` and let SH-MagWin fast-forward.
- **Upstream reformats can silently undo fork edits** (155: Lit `.html.ts` re-wrapped by clang-format): the merge
  took upstream's template and the fork's removals came back (history embeddings, synced tabs). After the merge, list
  files where upstream's change is whitespace/quote-only (token-equal) but the result differs from main by tokens;
  restore main's version.
- **Mojo message-ID salt is per major, not per release** (respin trial 155.0.8059.85, 2026-10-17): official builds
  scramble Mojo message IDs with a salt that upstream takes from `chrome/VERSION`, so every respin regenerated all
  mojom bindings and recompiled their includers (~10k of ~19k steps; a siso dry run showed only 8.9k because it
  doesn't follow regenerated outputs). `args-release.gn` sets `mojom_message_id_salt_path` to
  `config/mojom-salt.txt` (`shuttle MAJOR=<n>`): scrambling stays on and differs from Chrome's IDs, and IDs change
  per major. Bump it with each major merge; `build.sh`/`build-linux.sh` refuse release builds when it doesn't
  match `chrome/VERSION` (fixture `mojom-salt`).
- **Upstream starts using files the fork pruned as unused**: siso aborts before building ("missing and no known rule").
  `scripts/check-ninja-inputs.py` lists them; restore with `git checkout chromium -- <path>`.
- **Restore a "missing input" only if the fork uses it.** check-ninja-inputs lists upstream files a BUILD.gn still
  references; 155's `shadow_overlay_view` and `intent_picker_bubble_view` were never instantiated by the fork and
  pulled in pruned side-panel / link-capturing code. Grep for users first; if none, drop the BUILD.gn entry instead.
- **Agents' BUILD.gn/file edits: run check-ninja-inputs on a scratch out dir**, not just `gn gen` (gn doesn't check
  that sources exist; a deleted file still listed in BUILD.gn blocked a whole Linux round at schedule time).
- **Renamed upstream files re-add pruned features**: 155 renamed `file_system.idl` → `.webidl`, so schema.gni got
  the pruned chrome.fileSystem API back (link error: generated registration without implementation). Compare
  pruned basenames (fork-old vs now) in list files like `api/schema.gni` after a merge.
- **Sweeps that paid off in 155** (each replaced several build rounds): includes new in upstream (absent in the old
  upstream) that the merge dropped and whose header exists (33 restored); `Register*Prefs` calls in browser_prefs.cc
  vs the old fork (a lost one = startup crash "unregistered pref", invisible to compile and link); token-level
  check for upstream reformat-only files that undid fork edits; JSON/XML parse of all merge-touched files.
- **Mac-only code compiles last and only on the Mac**: after Linux was green, the Mac still had 2 errors, an include
  the merge left only inside `#if BUILDFLAG(IS_CHROMEOS)` while 155 uses it under `IS_MAC`, and a new Mac-only
  Keystone promotion infobar (fork: `enable_updater=false`). Sweep: includes top-level in upstream but only inside an
  `#if` block in the merged file.
- **New upstream WebUIs need path mappings and Lit visibility** (`tools/typescript/path_mappings.py`,
  `third_party/lit/v3_0/BUILD.gn`), e.g. `cr_components/cr_lottie`.
- **Gatekeeper flags upstream data** (public CT log keys in `log_list.json`): allow-list with a `rule`, a `pack`
  entry doesn't cover secret findings.
- **156 merge (155.0.8059.87 → 156.0.8078.36/.48, 2026-10-20/21)**: 29,481 upstream files; 14,050 modify/delete +
  600 content conflicts. `merge-autoresolve.py` no longer drops new upstream lines, so only 28 files resolved by
  script; 557 files / 1,324 hunks went to 6 agents (4 Sonnet + 2 Opus, ~38 min, ~1.5M tokens) with
  `scripts/merge-hunks.py` (compact hunk view: ours/theirs as diffs vs base, per-hunk take; ~3.5x fewer tokens than
  the raw markers). `gn gen` green ~12 min after the hooks. Log: `_docs/upstream/MERGE-156.md` (private).
- **Agents must check string users in the work tree, not in HEAD**: new upstream code only exists in the work tree.
  156 group A took the fork's string regions and dropped 16 IDS_ that compiled code uses. Sweep before building:
  IDS_ names used in built C++ but defined in no .grd/.grdp (match `name\s*=\s*"`: upstream also writes `name =`).
- **Clean merge hunks of fork-deleted test targets land outside any target**: bare dep strings or `deps = [...]`
  inside a top-level `if (!is_android) {}` (11 BUILD files in 156). `gn format --dry-run` over every merge-touched
  .gn/.gni finds all parse errors in one pass (exit 1 = parse error; 2 = only formatting).
- **The clean merge can drop a live target** that sits next to a fork-deleted `unit_tests` (156:
  `components/cbor:cbor`, `components/web_package:mojom_mapped_types`). Compare target names in main ∩ upstream
  with the merged file for every merge-touched BUILD.gn.
- **Builds without the V8 context snapshot list `snapshot_blob.bin`** (`use_v8_context_snapshot = false`) and gn's
  input check needs a *public* dependency path to `//v8:run_mksnapshot_default`. V8 15.6 made `:v8_snapshot` a
  private dep of `//v8` → `gn gen` fails for such configs ("Input to targets not generated by a dependency"). Fixed in
  the V8 fork (`:v8_snapshot` public again). On every V8 snapshot merge keep both patches; a V8 pin bump = DEPS
  `v8_revision` + `git update-index --cacheinfo 160000,<sha>,v8`, V8 branch pushed before any build that syncs it.
- **156 loads WebUI resources in the renderer and CHECKs every `$i18n{key}`** (`ui::ReplaceTemplateExpressionsInJS`
  from `content::LocalResourceURLLoaderFactory`): a string the merge dropped from a localized-strings list no longer
  leaves a visible placeholder, it crashes the page's renderer (156: chrome://settings, `saveGuestChoiceText`). Sweep
  after a merge: every `$i18n{...}` key in `chrome/browser/resources/*` + `cr_components`/`cr_elements` must appear
  as a quoted name in the fork's C++. smoke-cdp stops at the first crashing page, so the sweep also covers the rest.
- **Symbolizing a release renderer crash**: start with `--renderer-startup-dialog`, attach `lldb -p <pid> -b -o
  continue -k "bt 40" -k "image list -o -f"` to every new renderer (then `kill -USR1`), subtract the framework slide
  from each pc and run `llvm-symbolizer --obj="out/<dir>/<Name> Framework.unstripped"` on the build machine.
- **prune-tests.py needs `gn gen` green**: new upstream test targets that depend on pruned test support
  (`//chrome/test:test_support`) stop gn first; remove those blocks by hand, then run prune-tests.
- **prune.py's used set is the last build's**: right after a merge it is the *previous* major's build, so files the
  new code starts using look dead (156: b2c's `passkey_detail_view` rule hit a file the fork uses). Run
  check-ninja-inputs after every prune and restore what it lists.
- **Respin onto full stable before building**: 156 went stable at .48 while the merge was on .36; the respin merge
  (snapshot on top, ~15 min incl. V8) had 211 modify/delete + 4 content conflicts. V8 moves with it (new V8
  snapshot + merge in `v8/`, push `upstream` + a branch to shuttle-browser/v8 before building on another
  machine: its `gclient sync` fetches V8 from GitHub).
- **157 merge (156.0.8078.48 → 157.0.8103.39, 2026-11-04, in progress; Mac dev build green + smoke-all 14/14 on 11-05 after 6 rounds)**: 34,982 upstream files; 15,502
  modify/delete + 621 content conflicts; 115 files by script, 506 files / ~1,355 hunks by 6 agents (4 Sonnet + 2
  Opus, ~20 min, ~1.66M tokens). `gn gen` green ~1 h after the merge commit. Gotchas new with 157:
  - **Upstream deleted `//chrome/browser/ui:ui`** and moved its deps onto consumers ("leaf targets"): fork targets
    that depended on it (`//chrome/browser/shuttle:impl`) list the leaf targets they include; upstream's moved deps
    point at targets the fork removed inside live dirs (incognito dialogs, tab search, intent picker), which
    gn-fix-loop refuses ("the fork didn't remove" the dir) → drop them by hand.
  - **prune-tests deleted live typemap headers**: viz `*_test_region_*_mojom_traits.h` and
    `fake_bluetooth_mojom_traits.h` match the test-name pattern, and typemaps list traits headers as `"//path"`, which
    the referenced-check didn't see. Fixed: any absolute `"//path"` in a .gn/.gni counts as a reference.
  - **New upstream registries can bring back removed UI**: 157's infobar registry (`browser_infobar_registry.cc`)
    and chrome://infobar-internals carried the remote-debugging "controlled by automation" infobar (fork 16). Sweep
    for undefined IDS_ new vs main finds them (12 in 157).
  - **Directory listings via gitiles hit HTTP 429** after a few hundred requests; for "what's new" use the commit
    log between the two tags (`+log/<old>..<new>?format=JSON&n=1000`, ~12 requests) instead of crawling trees.
  - **Every remote compile fails with `Unknown clang plugin argument: check-raw-ptr-in-blink`** (or another new
    plugin arg): the sccache-dist toolchain archive still has the old clang. Clang changed with every merge so far
    (154 → 157: `init-3796-27`, `init-7747-27`, `-53`, `-67`). Rebuild the archive on the build host after its
    `gclient sync` and install it on the Mac before the first build.
  - **Mechanical prunes come back to bite:** "files the macOS build never reads" (e.g. the WebNN compiler service,
    Windows-only in 156) are needed once upstream enables them on Apple. Restore from `chromium` when only the
    platform condition changed; it is not a feature decision.
  - **`enable_webui_ntp` is still true** although the WebUI NTP is gone, so merged code keeps
    `#if BUILDFLAG(ENABLE_WEBUI_NTP)` include blocks of removed files (3 in 157).
  - **A point-release respin can still be a near-full rebuild** (158.0.8127.18 → .31, 2026-11-10): upstream changed
    partition_alloc headers (`thread_cache_internal.h`) on the branch, so the Mac dev build was 31,170 steps (hours
    on sccache-dist). Check `git diff --stat chromium <new> -- base build` before choosing where to build; the VM
    release builds took 1-11 min (mac-lto) and 18 min (linux-lto). V8, Skia, ANGLE, Dawn, ICU and WebRTC moved too.
  - **Point releases can restructure WebUI**: .31 split `resources/omnibox_popup` into `full/ aim/ shared/` bundles
    (renames, new BUILD.gn files, resource ids). For a security respin we kept main's layout wholesale (resources,
    `omnibox_popup_ui.cc`, test BUILD.gn, lit deps, eslint list); SH-Review then found one real fix inside the
    renamed files (IME composition across tab switches), ported by hand. Diff the renamed files for fixes before
    discarding them.
  - **Merged-in uses of pruned features only show at compile time**, one error at a time: `xbuild-run.sh` stops at the
    first failure unless you pass `-- -k 0`. .31 brought five (AI mode chip, contextual-tasks pin icon,
    `OmniboxPopupState::kAim`, vertical tab strip retrieval id, Omnibox Everywhere launch mode). Sweep the merge diff
    first: new `#include`s of missing files and new enum values / action ids / switches that don't exist in the fork.
  - **Clean merges can drop live code next to fork deletions**: hunks the fork removed (OCR in the PDF builder,
    HaTS forward decls) took adjacent new upstream code with them (`current_graphic`, `namespace tabs`). Compare
    the failing file with `chromium` outside the fork's own removals.
  - **Blink bindings generators** each start a `cpu_count()` multiprocessing pool; 11 of them in parallel ran ~96
    Python processes (Mac load 70). They now share a depth-1 GN pool (`third_party/blink/renderer/bindings/BUILD.gn`).
  - **The merge can drop whole dep blocks and `gn gen` stays green**: chrome/browser/BUILD.gn lost upstream's
    block of `*_impl` deps for the dissolved `ui` target (and the views/win/chromeos blocks). Unreferenced targets
    are no error, so it only showed as ~20+ undefined symbols when linking `libchrome_dll`. Check after `gn gen`:
    `gn desc <out> //chrome:chrome_dll deps --all` must reach upstream's new `:impl`/`*_impl` targets, and upstream
    labels missing from merged BUILD.gn files whose target still exists in the fork are merge losses.
  - **Files split upstream lose their new half**: 157 split `devtools/protocol/page_handler.cc` into
    `page_handler_desktop.cc` / `_android.cc`; the merge kept the fork's sources list (undefined `PageHandler` ctor).
  - **Member order in feature-holder classes**: `TabFeatures` kept the fork's 156 member order, so
    `TabAlertController` was destroyed after the VR/audible helpers it observes (upstream 157 moved it after them):
    SIGSEGV on every tab close (intermittent smoke failures). Compare the member order of `TabFeatures` /
    `BrowserWindowFeatures` with upstream after a merge (longest-increasing-subsequence of common members; 0 out of
    place is the goal).
  - **m157 prune (2026-11-06)**: `prune.py --apply` refuses a dirty tree, so commit the manifest edit first (a
    `shuttle/:` commit). `keep <path>` lines override `remove` (used for carve-outs: the CDP
    `Page.getAnnotatedPageContent` path inside optimization_guide). Restoring a deleted target later is a trap:
    `gn-fix-loop.py` / `fix-gn-refs.py` already dropped every dep on it and `gn gen` stays green without them. After
    a restore, list the removed dep lines (`git diff -U0 -- '*.gn' '*.gni'`, `^-` lines naming the target) and put
    them back (26 lines for `components/language_detection` + the TFLite op resolver). Before deleting a component,
    grep content/, blink, services/ and media/ for it: engine code there (LanguageDetector, WebRTC voice isolation)
    needs it, and we keep engine code close to upstream.
    Wave B batch 1 build (2026-11-06, 3 runs): a `.proto` still imported a removed component's proto
    (`filter_execution_metadata.proto` -> multistep_filter; protoc fails and blocks ~17k steps, so scan proto
    imports for missing absolute paths before building), and a kept .cc compiled only because a removed target
    supplied TFLite include dirs (`client_side_detection_service.cc`, unused `image_embedder.h` include).
- **158 merge (157.0.8103.39 → 158.0.8127.18, 2026-11-06, into the open 157 branch, in progress)**: 35,554 upstream
  files; 16,146 modify/delete + 516 content conflicts (55 auto, 461 by 6 agents with a shared brief, ~25 min wall).
  Gotchas:
  - **Sub-agents can't write report files** (the harness refuses: "return findings as text"): have them reply with
    the report and save it yourself. One agent "resolved" a file by deleting it from the work tree (still `UU` in
    the index): after the agents, check every listed file exists, not only that no markers are left.
  - **Upstream splits a target (`components/omnibox/common:features`, `password_manager/core/common:features`)**:
    gn-fix-loop calls the missing label "not removed by the fork" and stops; point the dep at the fork's
    combined target instead of restoring the split.
  - **A target disappearing upstream** (`//chrome/browser:browser_public_dependencies`, gone in 158) breaks
    fork-only BUILD files the merge never touched: grep fork BUILD files (`chrome/browser/shuttle/`) for labels
    missing upstream.
  - **New clang ⇒ new sccache-dist toolchain archive** (158: llvmorg-24-init-14453): remote compiles fail with
    "unknown warning option" and sccache silently compiles on the Mac. Check the first minutes of the build
    (buildmon remote count, `local:N(+M)` in siso's line) and stop at once; 158 deleted
    `tools/clang/alloc_token/ignores_apple.txt` from the toolchain file list.
  - **gitleaks blocks the merge commit on upstream extension manifests** (`"key"` in
    `new_tab_page_extension/manifest.json`): the gatekeeper hook scans the staged state before the command runs,
    so `git rm` and `git commit` must be separate commands.
  - **DIR_METADATA mixins into pruned dirs** came back with new upstream test data / histogram metadata (5 in 158):
    the location-tags hook aborts `gclient runhooks`. Sweep: `git grep -h -o 'mixins: "//[^"]*"' -- '*DIR_METADATA'`
    and test each path.
  - **Merge damage that `gn gen` can't see, found only by the build** (158, 4 rounds, ~5 h): a `<message>` nested
    inside another in `generated_resources.grd` (grit `update_resource_ids` fails in the first seconds and blocks
    every grit dependent while the rest of the build runs on for an hour: read the first FAILED line, not only the
    count), orphan string fragments (`"delay.";`) in `flag_descriptions.h`, unbalanced `#if`/`#endif`, a fork include
    swapped for two upstream ones. Before the first build, scan the merge-touched files: nested `<message>` in
    `*.grd*`, `#if`/`#endif` balance in `*.h/*.cc/*.mm`, and run the resource-id step by hand
    (`grit.py update_resource_ids -o /tmp/x --input ../../tools/gritsettings/resource_ids.spec` from the out dir).
  - **Upstream moving code between files loses the fork's half**: 158 deleted `chrome/browser/ui/tab_helpers.cc` and
    moved its helpers into `tab_features.cc`; the merge took the deletion and kept the fork's `tab_features.cc`, so
    session/zoom/infobar helpers were never created and the browser crashed at startup (`CanZoomIn`, null
    ZoomController) with a green build. For every upstream-deleted file the fork had modified, find where upstream
    moved its contents.
  - **Removed features come back through kept code**: most of the ~50 compile errors were upstream 158 code in kept
    files calling removed features (web apps, user education, HaTS, sync, supervised user, enterprise net /
    connectors, indigo, screen_ai, vertical tabs, OTR profiles). Default: restore the fork's pre-merge function or
    file (`git show "<merge>^1:<path>"`) and re-apply only the upstream API renames (158: `WindowOpenDisposition`
    `NEW_*` → `kNew*`, also in fork-only code); two Opus agents per area with the error list worked well.
  - **sccache-dist path limit**: a few compiles fail remotely with "provided value is too long when setting path"
    (deep gen paths in the input tar) and sccache compiles them on the Mac; harmless at 3 per 14k.
- **Security respin 158.0.8127.31 → .45 (2026-11-17)**: 830 upstream files (206 ios/); 512 modify/delete → deletion,
  72 new files in pruned dirs dropped, 30 conflict hunks in 24 files (all `ours-deleted-new`/`ours-subset-new`/other:
  none resolvable by script). ~1 h from snapshot to `gn gen` green. V8 15.8.62.31 merged cleanly. Gotchas:
  - **Which CVE fixes are missing**: match the crbug ids from the Chrome Releases post against `+log/<old>..<new>` of
    chromium/src *and* the DEPS repos (V8, Skia, PDFium, ANGLE, Dawn; their revisions from each tag's DEPS) on the
    157 and 158 branches; fixes found on neither branch landed on main before the branch point (check the 157
    cherry-pick's origin with `+log/<branch-base>..<origin>` = empty). A crbug id can match an unrelated commit:
    CVE-2026-126912's src commit was only image baselines, the fix was in Skia.
  - **A "theirs" hunk brings back base lines the fork deleted**: page_info's theirs side re-added
    `//chrome/browser/ui/web_applications` next to the new `views/site_data` dep (`gn gen`: unable to load). Take
    theirs only for the new lines.
  - **An "ours" hunk in a fork-deleted region drops new upstream declarations** whose definitions merged cleanly
    elsewhere: `TriggerKeyboardLockUniformImageRetry` (CSD host .h) only failed at compile time.
  - **New upstream code points at removed WebUI**: speech `GetRoutingParams` used `chrome://new-tab-page`
    (`ChromeUINewTabPageURLAsGURL`, gone with the WebUI NTP). Sweep the merge diff for removed URL constants too.
  - **Builds**: Mac dev (out/Sccache, last green at .18) ~13.4k steps, ~3 h 50 min on sccache-dist at 8 jobs (remote CPUs
    8/10 busy; Blink/V8 heavy: `web_feature.mojom` 5.1k objects, `paint_op_buffer.h` 3.4k); VM mac-lto 10 min,
    linux-lto 18 min, ~$1.70; release rebuild at the merge commit (same tree) ~$0.60.
- **159 merge (158.0.8127.45 → 159.0.8154.34, 2026-11-25; merged on the early-stable tag, respun onto .53 on 11-28,
  see below)**: 48,240 upstream files (13,485 added); 17,968 modify/delete + 1,380
  rename/delete + 694 content conflicts (125 by script, 568 by 7 agents, ~25 min wall); `gn gen` green ~1.5 h after
  the merge commit. Gotchas:
  - **Upstream migrated settings pages from Polymer to Lit**: the fork-edited `.html` templates were deleted
    upstream (UD) and came back as new `.html.ts` without the fork's removals. Port the old `.html` diff onto the
    `.html.ts` template + `.ts` class (159: personalization_options, privacy_page, security_page, settings_menu).
  - **Upstream renamed a component the fork edited** (`components/dom_distiller` → `components/web_distiller`,
    `chrome/browser/dom_distiller` → `reader_mode`): rename detection carries the fork's state across, but files the
    fork had deleted stay deleted under the new name (`COMMON_METADATA`, which DIR_METADATA mixins point at).
  - **Upstream moved a target into a subdirectory** (`safe_browsing/content/common` → `file_type_policies/`): the
    merge kept the old source_set (sources gone) next to the moved one and dropped unrelated typemaps; gn only says
    "unable to load .../proto/BUILD.gn". Diff the BUILD file against upstream; if the fork only removed test targets
    there, take upstream's file.
  - **New upstream dirs bring their own test targets** depending on pruned test support (`//chrome/test:test_support`
    → `proto_library("test_proto")` with no sources: "Array subscript out of range"); remove those blocks by hand
    before prune-tests (159: browser_window_theme_observer, image_writer_private).
  - **Remove-only manifests go stale**: `m156.txt` still removed `chrome/browser/origin_gating`, which the 157 merge
    restored for DevTools navigation gating. Dry-run the manifests after a merge and check each hit against `main`.
  - **`git fetch --depth=1 origin refs/tags/X:refs/tags/X` also fetches every other tag** without `--no-tags`.
  - **Clang rolled again** (llvmorg-24-init-14453 → init-17044): new sccache-dist toolchain archive before the build.
  - **Cheap pre-build checks that paid off** (159, before the first full build):
    - WebUI TS-only check: `autoninja -C out/<dir> $(gn ls out/<dir> '//chrome/browser/resources/*' '//ui/webui/resources/*'
      '//components/*' | grep ':build_ts$')` (~650 steps, no C++). It found the settings general page / settings search
      2026 / omnibox popup holes. `build-sccache.sh` appends `chrome` to any targets you pass (full build): run raw
      `autoninja` from the real path for partial targets.
    - IDS sweep: `git grep -w` (BSD `\b` in `git grep -E` matches nothing), then keep only users in compiled files
      (`gn refs out/<dir> //<file>`).
    - i18n keys: parse `loadTimeData.get*(...)` / `this.i18n(...)` across lines (ternaries span lines), compare with string
      literals in C++, diff against `main`.
    - Unguarded includes of pruned headers in merge-touched sources that the Mac build compiles (source list from
      `out/<dir>/obj/**/*.ninja`, include at `#if` depth 0, header missing): found 13 breaks the build had not reached.
  - **Merge dropped `<part>` lines on a rename**: dom_distiller → web_distiller lost `web_distiller_resources.grdp` /
    `web_distiller_strings.grdp` from `components_resources.grd` / `components_strings.grd` (undeclared IDR_/IDS_).
    After touching a `.grd`, regenerate its `.grd.gritdeps` with the command in its header (no extra header lines).
  - **Pruned-feature leftovers dominate the build rounds** (waap, isolated mode, actor, glic, guest profiles, AIM,
    user_education, PiP window manager, reading list, sync sessions): restore `main`'s hunk where one exists, else stub.
  - **Conflicts next to pruned lines lose upstream additions**: 159 moved `image_writer_private.webidl` into the main
    list of `api_sources.gni` next to pruned `gcm`/`glic_private`/`instance_id`; the merge kept the removal, not the
    addition (link error: undefined `api::image_writer_private::*`). Same in `browser_prefs.cc`: the tail of
    `RegisterProfilePrefsForMigration` was lost while the `ClearPref` calls stayed, so startup hit `NOTREACHED` clearing an
    unregistered pref (a green build that only smoke-all catches). Sweep: every `ClearPref(k...)` new since `main` needs a
    `Register*Pref(k...)` on the same platforms.
  - **Raw `autoninja` on `out/Sccache` with no sccache server running starts one without the dist config** (no
    `SCCACHE_CONF`): compiles run locally and the next `build-sccache.sh` refuses ("no build servers"). Stop that server
    (`sccache --stop-server`, after checking no build uses it) and rerun the script, or start the script first.
  - **Dev builds keep DCHECKs** (non-official default): 159 hits `compositor_animations.cc:589`
    `!any_compositor_properties_present` in the renderer (error code 6) while scrolling some pages; Blink untouched by the
    fork, compiled out in official release builds. Not a merge regression.
    **TODO at the next full dev rebuild (e.g. the 160 merge; Toby, 2026-11-28, deferred because it rebuilds
    everything):** add `dcheck_is_configurable = true` to the dev args (not release). DCHECKs stay compiled in but are
    non-fatal by default (`DcheckIsFatal` feature, disabled by default; `--enable-features=DcheckIsFatal` restores the
    crash): a failure logs `DCHECK failed: ...` plus a dump without crash, so upstream DCHECKs like this one no longer
    kill tabs during hand tests. Keep DCHECKs on rather than `dcheck_always_on = false`: they caught fork bugs before
    (e.g. the `lock_impl_posix.cc` use-after-free in Gotchas). In the same change add `DCHECK failed` to smoke-all's
    `log-fatals` pattern (`scripts/smoke-all.sh`, `G=`), or fork DCHECK failures would pass silently. If this DCHECK
    blocks testing before then: patching that one line in `compositor_animations.cc` rebuilds one object, not everything
    (numbered fork commit).

- **Respin 159.0.8154.34 → .53 (2026-11-28, PR #46)**: 1,741 upstream files; 1,014 modify/delete, 105 conflict
  hunks in 59 files (16 by script, the rest by 2 Opus agents, ~8 min); `gn gen` green ~30 min after the merge commit.
  "What's new": `+log/<old>..<new>?format=JSON&n=1000` paginated (1,191 commits, ~290 outside rolls, XTBs, test
  disables and mobile). Gotchas new with it:
  - **Don't check out a stale local `main` to fast-forward it**: the session's `main` was still pre-159, so
    `git checkout main` + `merge --ff-only` rewrote ~30k files and the next Mac dev build was ~61k steps (10 remote
    CPUs on MAGWIN: still at 27k after 2 h). Use `git checkout -B main github/main` (same as step 7 of "After an
    upstream merge"), always.
  - **`FETCH_HEAD` in the V8 snapshot recipe**: any later `git fetch` in `v8/` overwrites it. Snapshot from the
    explicit upstream SHA (`git commit-tree <sha>^{tree} ...`); a snapshot from the wrong FETCH_HEAD showed up as a
    4,421-file V8 diff instead of 180.
  - **Clean merges keep upstream test-API members of removed features**: the site data dialog's test API gained
    `OnRelatedApplicationLinkToAppSettings(webapps::AppId)` (related web apps, removed) in a cleanly merged header;
    only the compile showed it. The VM release builds are the fastest full compile after a respin: `xbuild-run.sh
    linux-lto --committed -- -k 0` (with `SHUTTLE_ALLOW_FULL=1` when the VM dir is on an older major).
  - **Builds**: VM linux-lto ~10 min, mac-lto ~12 min (c4d-192, both full after 158), ~$2.20 VM total incl. the
    failed first runs. The 192 type can be out of Spot capacity: the -96 fallback then timed out on ssh once.
- **Respin 159.0.8154.53 → .76 (2026-12-04, PR #56)**: 789 upstream files; 404 modify/delete, 11 conflict hunks in
  11 files by hand (no agents), ~1 h from snapshot to a green `gn gen` + 0 missing inputs. VM linux-lto `-k 0`
  compile check 9 min (~$1.06), Mac dev 3h32m on sccache-dist while MAGWIN built Linux at 8 jobs. Gotchas:
  - **A fork-removed dir can survive as an empty directory** (`chrome/browser/contextual_cueing`, and the
    `third_party/pdfium` / `shape_detection/internal` gitlink dirs): `ls` says it exists, so a "does the fork still
    have X" check must use `git ls-tree main <dir>`, not the disk. gn's "Unable to load BUILD.gn" is the symptom.
  - **Classify upstream additions with a set of main's dirs** (`git ls-tree -r -d --name-only main`), not a shell
    loop walking `dirname` with `git cat-file -e main:<dir>`: `dirname` of a top-level path ends at `.`, which never
    exists, so the loop never ends.
  - **The release VM build after a respin PR is a no-op** when the merge commit has the PR head's tree: the PR's
    `-k 0` check already built that out dir, so release linux-lto was 0 min build + package + smoke (13 min, ~$0.64).
  - **Release-day failures outside the build** (159.1.1): the notarytool keychain profile `shuttle-notary` was
    gone ("No Keychain password item found"; it signed 159.1.0 two days earlier), and MAGWIN went offline (Tailscale
    ssh timeout), which stops `publish-packages.sh` at the metadata step before any upload. Before a release, check
    `xcrun notarytool history --keychain-profile shuttle-notary` and `ssh magwin true` first.
  - **Notarization from an agent shell vs the maintainer's shell** (159.1.1): the profile existed (the maintainer's
    `$` shell listed its history) but every agent-started shell got "No Keychain password item found", including
    unsandboxed ones. Workaround: the agent proposes `release-mac-xbuild.sh` with `shell_propose` and the maintainer
    runs it. Cause still open (agent shells run under the `claude` process; WorkerDeck says its spawning didn't change).
  - **A failed `release-mac-xbuild.sh` run leaves files in the prebuilt dir** (`shuttle-version` in the framework's
    Resources, `Shuttle Packaging/signing/__pycache__`), and the next run stops with "rebuilt after the receipt".
    Delete those two (the script rewrites `shuttle-version`) and remove the empty `release/v<X.Y.Z>/mac`, then rerun.
  - **The prebuilt receipt pins the built commit**: a docs PR merged after the release build moves `main`, and the
    receipt check (`source_sha == HEAD`) fails. Sign from `git checkout --detach <built sha>` (it must still be on
    github/main), then move back with `git checkout -B main github/main`.
  - **Update-banner probe needs a headful browser and > 1 min**: headless never checks, and the first check runs 1 min
    after startup. Serve a `latest.json` with a higher version on 127.0.0.1, start the signed app with
    `--shuttle-update-check-url=http://127.0.0.1:<port>/latest.json` (`open -g -n`, temp profile), and reload
    `chrome://agents` until the banner text appears (shadow DOM: walk shadow roots for the text).

- **160 merge (159.0.8154.76 → 160.0.8195.37, 2026-12-10/11, branch `sh/merge-160`; Linux dev compiles + links on 2026-12-12)**: 32,627
  modify/delete + 696 content conflicts (169 files + 259 gn hunks by script, 527 files by 5 agents in ~37 min); gn gen
  green on Mac and Linux one session after the merge. Gotchas:
  - **Pure upstream additions in fork-deleted dirs merge silently** (no conflict): 5,578 files (iOS, Android,
    web_tests, glic, actor, ttc, NTP modules...). List `git diff --diff-filter=A <base> chromium` ∩ HEAD whose dir is
    absent at `github/main`, split by whether the dir existed at the base snapshot (fork deleted it: remove wholesale)
    or is new upstream (judge each; 160 kept bidi_mapper, login_detection, script_tools, new Rust crate versions).
    A reference-count classifier is useless here (PRESUBMIT/DEPS/.gn mention everything).
  - **Upstream moved files into subdirectories** (Safe Browsing CSD, intelligent_scan_delegate): the rename targets
    came back with upstream contents and the old BUILD targets stayed. Align file by file with what `main` had at
    the old path; `intelligent_scan_delegate` looked new but `main` had it under the old name.
  - **A kept feature can need a pruned tree**: BiDi mapper is built into chrome since 160, but 86's unread pass had
    pruned `third_party/chromium-bidi/src` and `devtools_protocol/scripts` (rules dropped from `prune/unread.txt`).
    Check new keep decisions against the remove-only manifests (grep without `head`).
  - **prune.py's used set comes from the last build's deps log**: right after a merge it is the old major's, so a rule
    whose file the build still compiles passes (`passkey_detail_view`); check-ninja-inputs catches it.
  - **Duplicate paths across manifests stop `prune.py --apply` mid-run** (`git rm` of an already removed file):
    commit and rerun until exit 0.
  - **gitleaks on `github/main..HEAD` scans the upstream snapshot commit** (9 hits in 160): use
    `--log-opts="github/main..HEAD ^chromium"`.
  - **New upstream unit/browser test targets in kept dirs load `//chrome/test`** (empty `test_proto`): remove them by
    hand before prune-tests (renderer_host, ui/sessions, login_detection, bidi_mapper/host).
  - **Unguarded-include sweep**: resolve includes by suffix against `git ls-files` (gen headers by pattern); found
    Private Insights, bookmarks menu and HaTS leftovers in compiled merge-touched files.
  - **First builds (2026-12-11/12, Linux dev, 4 rounds of `-k 0`, then a link error)**: 10 → 71 → 4 → 0 failed steps;
    each round reached deeper into `chrome/browser`. Fix shared code on the Mac between rounds, Linux only rebuilds.
    - **New clang ⇒ new sccache-dist toolchain archive again** (160: `-fno-module-local-hints`). SH-MagWin builds it
      with `~/sccache/toolchain-src/sccache-toolchain-158.sh` (not in `tools/shuttle/scripts/`, despite its usage
      line), versioned `ac-clang-toolchain-160.tar.gz`; the Mac copies it over `~/.shuttle/sccache/ac-clang-toolchain.tar.gz`
      and stops the sccache server. No server restart needed (toolchains keyed by archive hash).
    - **WebUI TS check target names**: pass `gn ls` labels to autoninja without the leading `//` (siso reports
      `unknown target "/..."`). Include `:lint_ts` targets: lit-member-visibility, loop var `item` and
      `accessor` rules only show there. Green on 160: 159 build_ts + lint_ts targets.
    - **Conflict resolution kept upstream declarations without the fork's definitions**: an `#if` without `#endif`
      (`GetChildProcessPath`), a header override with no definition (link error,
      `ChromeRenderFrameObserver::DidSetPageLifecycleState`), a dropped declaration
      (`CanIncludeIpAddressesInReferrerChain`). When a class gained a new base upstream only for pruned features,
      revert the class to `main`'s shape instead of stubbing the new overrides (`OnFrameDetached` is pure virtual).
    - **Linux builds use clang modules**: a header reached only through a pruned include is "undeclared" there even
      when the file exists (`layout_constants.h`, `toast_features.h`); include it directly.
    - **Upstream API changes in fork code**: `TabStripModelObserver::TabGroupedStateChanged(…, tabs::TabHandle)`,
      `views::TableView::SetObserver`, `base::Base64UrlEncode` returning the string, `base::i18n::GetConfiguredLocale`
      removed (`GetDefaultIcuLocale().tag_string()`).
    - **Don't run a targeted autoninja in the out dir before saving `siso_output`**: it overwrites the full build's
      error output (`logs/build-Dev.log` keeps it).
  - **Respin .37 → .39 + first release build (2026-12-12)**: upstream .39 = 398 files (141 in kept code), V8
    16.0.141.17 → .21, Skia/Dawn rolls; 239 modify/delete, 10 content conflicts, ~15 min from fetch to pushed merge,
    `gclient sync -j 4` 23 s, Mac `gn gen` + check-ninja-inputs 0 first try. Linux release (official x64, 10 jobs on
    MAGWIN) 42,943 steps / 2 h 17 min, smoke-all 24/24 headless, X11 and Wayland. Gotchas:
    - **`merge-autoresolve.py` needs zdiff3 markers**: a plain `git merge` leaves 2-way markers and the script writes
      nothing ("separator outside the base section"). Run `git checkout --conflict=zdiff3 -- <files>` first, and grep
      for markers before `git add`.
    - **prune-tests removed a target official Linux gen needs**: `python_library("run_isolated_script_test")` in
      `testing/BUILD.gn` (testonly) is a dep of the `private_code_test` wrapper that official Linux builds generate
      (`chrome_private_code_test`); dev and Mac gens never see it (87 fix 2). After a prune, `gn gen` the Linux
      release config too (the Mac can't cross-gen it: no Linux toolchain).
    - **gitleaks `--log-opts=... ^chromium` scans 0 bytes of a merge commit**: the merge's own resolutions (DEPS, hand
      hunks) are not scanned that way; they are tiny, but check them by eye.
    - **A bare `out/Release` has no agent-browser sidecar**: smoke-all fails page-tools/network and skips
      tab-guards/throwaway. `scripts/fetch-agent-browser.sh out/Release linux-x64` first (package-linux.sh adds it to
      the tarball only).
    - **Wayland: `outerHeight - innerHeight` includes Chrome's client-side title bar** (+42 px on WSLg, 129 px total);
      the automation smoke's infobar limit is 152 px there, 110 px elsewhere (`--$mode` passed through).
  - **Respin .39 → .83 (2026-12-23)**: 1,406 upstream files, 536 in kept code; 742 modify/delete, 124 additions in pruned
    areas dropped, 32 content conflicts, nearly all in fork-removed test targets and glic / actor flags; V8 16.0.141.30,
    Skia, Dawn, ANGLE, DevTools rolls. Gotchas:
    - **Which base a security respin needs**: Chrome's posts list the older major's fixes. Match their bug ids with the
      `Bug:` lines of `+log/<our tag>..<newest tag>` on googlesource: 19 published fixes were missing in .39, five of them
      also in the early stable .45.
    - **What a merge dropped**: compare, per kept file, the changed lines of old snapshot → new snapshot with those of
      main → merge. Everything left over is an upstream change that didn't arrive; read that list instead of whole files.
    - **A clean hunk can call a helper of a removed base class** (`GetTabForProfile`, found by SH-Review): list the names on the
      merge's added lines that occur only once in the tree. What's left after system APIs and generated flags is undefined.
    - **Release 160.1.0**: both VM release builds of the respin were green on the first run (Mac 10 min, Linux 9 min on 192
      cores, $1.86); the release builds of the merge commit (same tree) were no-ops ($0.77 with packaging and smoke).
      Two upgrade-test distros run side by side if each has its own CDP port and test-site port (WSL distros share localhost).
  - **First Mac build of 160 = a cross build on the Linux host** (2026-12-12; the Mac was busy): the Mac dev
    (component, arm64) config built on MAGWIN like the cloud VM's Mac release builds (private cloud-build
    `docs/MAC-CROSS-GCP.md`: the macOS SDK copied into `build/mac_files/xcode_binaries`, `target_os` mac in
    `.gclient`, GN `target_os = "mac"` + `use_system_xcode = false` + `enable_dsyms = false` via `SHUTTLE_GN_EXTRA`,
    `SHUTTLE_OUT_DIR=MacDev build-linux.sh dev`). Green in 3 h 35 min at 10 jobs, 0 failures (no Mac-only
    leftovers this time). Smoke it on the Mac: copy `Shuttle.app` **plus every `*.dylib`** of the out dir (component
    build: the framework's rpath is the out dir), add the sidecar (`fetch-agent-browser.sh
    out/MacDev/Shuttle.app/Contents/Helpers darwin-arm64`). The first smoke-all after the copy fails every launch
    ("browser not ready after 30 s": macOS checks 476 fresh ad-hoc-signed dylibs on first launch); rerun. 23/23.
    **macOS Game Mode slows these builds about 5 times** (2026-12-29): with a full-screen game in front, a page load of the component build took
    3.3 to 4 s instead of 0.65 s (each new renderer binds about 480 dylibs first), at any `nice` level and a low load average. The probes' limits
    of 1 to 6 s failed then, with any build; most now wait for the page (not rerun with Game Mode on). Check `xcrun gamepolicyctl game-mode status` before a Mac run.
    In a fresh copy the extension popup also hangs in the first launches (`openPopup` never answers, the 3 popup checks of
    `test-tab-owner.mjs` fail), with any build; it works after some launches. Screenshots can hang then too (`capture-tab`: no answer). A launch that
    ends with "Library not loaded: @rpath/libchrome_dll.dylib" and names a path in `…/X/dev.silkweave.shuttle.code_sign_clone/`
    comes from a leftover clone: the browser hard-links its app there, the clone can outlive the browser (killed, or a quick
    restart), and macOS then sometimes starts the app under the clone's path, without the dylibs. Delete the clones whose
    `Contents/MacOS/Shuttle` has the inode of the test copy's (`stat -f %i`), no others: a running Shuttle uses its own.

## Gotchas

- **Mac brew tools** (2026-12-15, after a brew cleanup): the Mac tooling needs brew `sccache` (dev builds), `gnupg` +
  `pinentry-mac` (package signing), `rpm` (`rpmsign`), `shellcheck` (`check-scripts.sh`), `gh`, `gitleaks`,
  `coreutils` (`gtimeout`, `gsha256sum`), `xz`, `zstd`, `rsync`, `pkg-config`, `ripgrep`. nfpm, dpkg, lintian,
  apt-ftparchive and createrepo_c run on the Linux build host; sccache-dist on MAGWIN. A new shellcheck can add
  checks that fail `check-scripts.sh` on unchanged scripts (0.12.0: SC2337, `cmd | grep -q` under pipefail; use
  `grep -q … < <(cmd)`).
- **Session CDP filter vs upstream protocol additions** (160): `chrome/browser/shuttle/session_cdp_filter.cc` checks a
  fixed list of methods; new upstream commands pass unchecked. 160's `Target.loadTarget` (any tab by id, browser-wide)
  slipped through until 87 fix 3. After every merge, diff `third_party/blink/public/devtools_protocol/` between the
  old and new snapshot and judge each new command that takes a `targetId` or acts browser-wide; commands wrapped in
  `Target.sendMessageToTarget` need the same check (`WrappedCommandError`). Probe in `smoke-isolation.mjs`.
- **Small fixes on MAGWIN** (2026-12-13): an incremental `MacDev` cross build of a few `chrome/browser/shuttle` files
  takes about 25 s; only `libchrome_dll.dylib` relinks. Copy just that dylib to the Mac's `out/MacDev` (checksum), then
  `smoke-all`. Switching MAGWIN's branch changes the build for the Linux `out/Dev` too.
- **smoke-all `tab-guards` flake** (2026-12-13, once in 7 runs): "the allocate-tab beforeunload tab has a user
  gesture" failed, passed on rerun; the createTarget variant passed in the same run. Not fixed; rerun first.

- **fix-gn-refs on file-level prunes** (2026-12-10, fork 84): three bugs that whole-directory prunes never hit, all
  fixed. (1) A label/path into a dir that merely lost files and has no BUILD.gn counted as dead, so it dropped
  `//third_party/protobuf/src` from `proto_library.gni` (protoc "File not found" on Linux) and opus/puffin
  `include_dirs`: a dir is dead now only when no tracked file is left under it. (2) A lone string continuing a wrapped
  `x =` / `f(` was deleted as a list entry (syntax error). (3) `x -= [ "dead" ]` stayed (gn: "Item not found"). After
  a prune, `git diff` the GN files for removed strings that still name existing dirs.
- **`git rm` of a gitlink empties the DEPS checkout** (2026-12-10, fork 86): it absorbs the checkout's `.git` into
  `.git/modules/<path>` and deletes the files, even `git rm -n` moves the git dir. `prune.py` now skips gitlinks
  (remove them with `prune-deps.py`, `git rm --cached`, `.gitmodules`); to repair one, move `.git/modules/<path>` back
  to `<path>/.git`, `git config -f <path>/.git/config --unset core.worktree`, `git -C <path> checkout -f HEAD`.
- **Read sets miss undeclared inputs of node/python actions** (2026-12-10, fork 86): `bundle_js`, `ts_library` and
  similar read .js/.ts/.html/.css they don't list as inputs, so those look unread. Prune non-C files only when no
  BUILD.gn names them (or they are tests); C-family files are covered by the deps log. `scan-webui-imports.py` after.
  Fork 86 still lost 72 such files (grit `flattenhtml` of a .grd/.grdp structure inlines the CSS, images and sounds
  it references, rollup follows bare imports): before building, grep every kept .grd/.grdp/.html/.css/.js/.ts for the
  basename of each deleted non-code file and repeat until no new hits (a restored CSS file references more images).
  `.grdp` paths are relative to the including .grd, not the .grdp. Also check the non-build readers: gclient hooks
  (`generate_location_tags.py` reads every DIR_METADATA mixin; only a VM sync runs hooks), `tools/shuttle/` scripts
  (`rebrand.py` runs `tools/mac/icons/compile_car.py`) and fork-added files (`git diff --diff-filter=A chromium`).
- **`scripts/sweep-undeclared.py --base <rev>`** (2026-12-10, fork 87): the basename sweep above as a script (plus
  relative imports / grd `file=` / `url()` resolved per file, DIR_METADATA, tools/shuttle scripts, fork-added files).
  Exit 1 lists `deleted <- reader`; restore, drop the manifest line, rerun. Replaying 86's 72 restores finds 67; the
  rest are named only through generated paths (`${branding_path_component}`, component-extension manifests).
- **Test-target prunes break the Linux gen, not the Mac's** (2026-12-10, fork 87): `prune-tests.py` reads the Mac
  `gn --ide=json`, so Linux-only branches keep deps on removed targets and templates whose body was emptied
  (`v8_fuzzer` in testing/libfuzzer/fuzzers: "Assignment had no effect" in every caller). Run the Linux gen check
  before any build. `gn-fix-loop.py` handles `target(type_var, "name")` blocks and deps on template-generated
  sub-targets (`foo_js_data_deps` of a removed `mojom("foo")`) since 87.
- **Release read sets** (2026-12-10): `unread-dirs.py --dump-read-set` on the cloud VM after a release build
  (`--out-dir out/Release --no-official --targets chrome,chrome/installer/mac`; `out/LinuxRelease --targets chrome`),
  then `--read-list` on the Mac; Linux out/Dev the same way on the Linux host.
- **gn gen evaluates every target in a loaded BUILD.gn** (2026-12-10): emptying a `proto_library` /
  `fuzzable_proto_library` / `mojom` target's sources fails gen ("Action has no outputs") even when nothing builds
  it. Remove unread `.proto`/`.mojom` together with their targets, not through a file manifest alone.
- **PCH headers look unread but aren't optional** (2026-12-10): `enable_precompiled_headers` is on for Mac builds
  without `cc_wrapper` / remote exec, so `build/precompile.*` and Blink `precompile_*.h` stay.
- **Release read sets need a release build** (2026-12-10): `unread-dirs.py`'s official pass is a `gn gen` only (no
  deps log), and both platforms' dev builds are component builds, so files only an official / non-component build
  includes look unread (fork 84 lost 32 such files, plus `chrome/updater/tools/tag_main.cc`: the Mac official build
  packages the `tag` tool for the DMG (`chrome/installer/mac:copies`); fix-gn-refs emptied `tag_exe`'s `sources` and
  the link failed without `main`). Validate a read-set prune with release builds on both platforms,
  on the cloud build VM (`cloud-build/scripts/xbuild-run.sh mac|linux`, ~15 min) rather than locally (hours).
- **Disk guard** (2026-12-10): `build.sh` refuses below 20 GB free. A staged macOS update can take 15 GB in
  `/System/Volumes/Update` overnight; per-agent Shuttle caches (`~/Library/Caches/Shuttle/Default/Storage/ext`) grew
  to 20 GB (no per-agent cap yet).

- **prune-strings missed `<message name ="IDS_…">`** (2026-12-09): a space before `=` (48 such messages in
  generated_resources alone) hid 87 messages from its regex; fixed (`\bname\s*=\s*"`). It also left an emptied
  grdp's line in `components/strings/BUILD.gn`: `gn gen` passes, the build fails on the missing input. Now it drops
  GN source/input and OWNERS per-file lines too. After any grdp removal, `git grep <name>.grdp` must be empty.
- **Mac `out/Dev` is a stale raw dir; the Mac dev dir is `out/Sccache`** (2026-12-09): `gn gen out/Dev` fails on a
  missing remoting gni. Check and build `out/Sccache` (`cloud-build/scripts/build-sccache.sh -local_jobs N`; compiles
  run on MAGWIN's sccache-dist, the Mac preprocesses and links).
- **smoke-all needs `Shuttle.app` by name** (2026-12-09): `out/Sccache/*.app | head -1` picks a stale
  `Agent Chrome Helper (Alerts).app` (old brand) and every launch aborts on a missing framework.
- **buildmon `--remote-log` wants the full remote path** (2026-12-09): a bare file name resolves nowhere ("NO LOG");
  use `--remote magwin --remote-log '~/projects/shuttle-browser/logs/<name>.log'` when a peer logs under its own name.
- **`unread-dirs.py --files cc,h,mm,mojom,proto`** (2026-12-09) lists single unread files inside read dirs; run it on
  both platforms (Linux with `--no-official`) and intersect: on 159.0.8154.76 + forks 77-82, 9,302 Mac / 9,039 Linux,
  7,952 in both (6,408 test/fuzz/mock sources whose targets fork 13 removed, 1,544 others: flag-off code such as print
  preview and media remoting, other platforms).
- **"Unread" has blind spots: tools, undeclared grit inputs, gitignored checkouts** (fork 76, 2026-12-04): the used
  set (siso inputs + deps log) misses (1) tools named in `.gn`/`args.gn` (`script_executable` = the CIPD python under
  `third_party/cpython3`: every python action breaks on the next `gclient sync`), (2) grit `chrome_scaled_image` files
  (resolved against `default_*_percent/` next to the `.grd`) and (3) files html_inline flattens through
  `<include src>`. `unread-dirs.py` / `prune.grd_refs` now cover all three; other undeclared readers (rollup, TS)
  are why resource dirs are only pruned by explicit rules. After any DEPS-entry removal, delete leftover checkouts
  by hand, gitignored ones too (`git status` doesn't list `third_party/webgl/src`); never `third_party/cpython3`.
- **A Mac smoke run on a loaded Mac fails random timing checks** (2026-12-04, load ~20 from other sessions): three
  runs failed three different checks (launch deadline, home-tab, throwaway list), each passing in the others. Check
  `uptime` and rerun with `SHUTTLE_SMOKE_READY_S=120` before treating a single FAIL as a regression.
- **Raw `grep '^FAILED' build-Dev.log` counts 0 on a failed build** (SH-MagWin, 2026-12-04): siso colors the
  `FAILED:` lines, so the anchor never matches. Strip ANSI first (`sed 's/\x1b\[[0-9;]*m//g'`) or use
  `scripts/build-errors.sh` / `build-watch.py`, which already do.
- **CDP `Input.dispatchKeyEvent` that opens a native modal dialog blocks until it closes** (SH-MagWin, 2026-12-04):
  plain-tab Ctrl+P opens the native Print dialog and the key event gets no reply until the dialog is dismissed. Send
  it without awaiting (or with a timeout) and check the dialog's effect separately.
- **AppleScript probes can reach the maintainer's Shuttle**: the dev build and the installed `/Applications/Shuttle.app`
  share the bundle id `dev.silkweave.shuttle`, so `osascript` may address the running installed browser. Only probe
  AppleScript when no other Shuttle runs.
- **Sandbox parameters of a removed feature: read the `.sb` branch before picking a value**: "the feature is gone,
  pass false" can widen a sandbox. Fork 75 set the Mac GPU param `WEBNN_COMPILER_PROCESS` to false; in `gpu.sb` false
  selects the legacy branch with read/create/unlink on the whole user temp dir, true the narrow `webnn_gpu_protected`
  one (SH-Review P2, 2026-12-04; fixed to true). Keep the narrowest branch, or remove the allowance in `sandbox/`
  deliberately.
- **Refuse a renderer request at its first browser IPC**: refusing `window.print()` in `ScriptedPrint` was too late
  (the renderer had already run `GetDefaultPrintSettings`: error dialog, queued printer query, UI-client registration
  left behind). `IsPrintingEnabled`, which only the renderer's script-print check asks, refuses before any of that
  (2026-12-04).
- **WorkerDeck shells can't reach the LAN build host**: a process started from a WorkerDeck shell (`shell_run`) has no
  macOS Local Network access, so an sccache server it starts reports `NotConnected` to MAGWIN's scheduler and
  `build-sccache.sh` refuses ("no build servers reachable"). Start the sccache server from the agent's own shell
  first (`SCCACHE_IDLE_TIMEOUT=0 SCCACHE_CONF=~/.shuttle/sccache.toml SCCACHE_DIR=$SHUTTLE_ROOT/sccache-cache
  SCCACHE_ERROR_LOG=$SHUTTLE_ROOT/logs/sccache.log sccache --start-server`, check `sccache --dist-status`), then run
  the build in the WorkerDeck shell: it only talks to the server over localhost. Without `SCCACHE_IDLE_TIMEOUT=0` the
  server exits after 10 idle minutes and the next build starts a LAN-less one again (2026-11-29).
- **A killed build leaves a stale lock**: `out/.<dir>.build-lock` (pid file) stays when a build is killed;
  `build.sh` refuses and names it. Check that the pid is gone and no siso/autoninja runs, then remove it.
- **Many failed distributed compiles = a slow night**: sccache falls back to compiling locally when MAGWIN drops out
  (3,218 of ~7,500 compiles on 2026-11-29/30; the remaining 22k-step Mac build took 6.5 h). `sccache --show-stats`
  after a build shows the count. That night MAGWIN was unreachable (no ping/ssh) by morning: check it's awake before
  a long build.
- **Unsigned release builds wait on the Keychain**: a release (official) Shuttle copy that isn't the signed app asks
  for the "Shuttle Safe Storage" item, which belongs to the signed app. macOS queues a prompt per launch, and until it
  is answered the cookie store never loads, so every http(s) navigation hangs with an empty title while `data:` URLs
  work (2026-11-28, mac-lto RC: looked like a network regression). Probes and hand checks on unsigned release apps
  need `--use-mock-keychain`; dev builds aren't affected. After a burst of such launches the prompts loop until
  SecurityAgent is restarted.
- **smoke-all never loads a real web page**: its probes use `data:`/WebUI pages, so a build that can't load http(s)
  pages passes. `check-popup-cookies.mjs` (local http server) catches it; a network-page step in smoke-all is still TODO.
- **New `generated_resources.grd` strings go outside the title-case blocks.** Messages between
  `<if expr="not use_titlecase">` and its `use_titlecase` twin exist only on one side (Mac uses title case): a string
  added next to `IDS_NEW_TAB_IN_ANOTHER_AGENT` compiled on Linux and failed on Mac with an undeclared `IDS_`. Any grd
  change regenerates `generated_resources.h`, so expect a large incremental rebuild (~1,100 steps on the Mac, fork 68).
- **Fork code that includes `chrome/browser/shuttle/` from upstream UI targets needs the BUILD dep** (fork 64 and 68:
  `//chrome/browser/shuttle` in the UI target's `deps`). The build passes through transitive deps; only
  `gn check out/<dir> '//chrome/browser/shuttle/*' '<touched targets>/*'` shows it. The `shuttle_service.h` →
  `profile_registry.h` error (`:shuttle` vs `:impl`) predates 159 and is known.
- **Test extensions with a manifest `key`** (to pin the extension ID): the key is a public key, but gitleaks flags it
  as `generic-api-key`. It is allowlisted per file in `.claude/gatekeeper.json` and `.gitleaksignore` (popup-extension,
  forks 67/68); a new fixture needs its own entries.
- **WebUI icons: the fork's `cr:` iconset is pruned** (`ui/webui/resources/cr_elements/icons.html.ts`): no
  `cr:help-outline`, `cr:expand-more/less`; an unknown icon renders as nothing, no error. List the ids with
  `grep -o 'id="[a-z0-9-]*"' ui/webui/resources/cr_elements/icons.html.ts`. For Settings-style rows use the CSS icon
  classes of `cr_icons_lit.css` on `cr-icon-button` (`icon-expand-more`, `subpage-arrow`, `icon-delete-gray`,
  `icon-more-vert`), as Settings does.
- **Settings look on a fork WebUI page**: Settings' `<html>` carries `$i18n{roundedIconsAttribute}
  $i18n{webuiRoundedIconsAttribute}` (rounded trash/chevron variants in `cr_icons_lit.css`), includes
  `cr-page-host-style-lit` (154% line height) and forces the toolbar shadow (`cr-scrollable` +
  `cr-scrollable-top-shadow force-on`). Without them the page looks close but not the same (chrome://agents,
  2026-11-18). The strings come from `webui::SetupWebUIDataSource` defaults: no C++ needed.
- **Screenshots/DOM of chrome://agents over CDP**: the pinned home tab isn't in `/json/list`. Open the page in a
  background tab from the browser endpoint (`Target.createTarget {url: "chrome://agents", background: true}`,
  attach flat, `Emulation.setDeviceMetricsOverride`, `Page.captureScreenshot`, close). Measure Settings the same way
  (`chrome://settings/content/all`; its iron-list renders entries only after a first `captureScreenshot`). Run a
  second dev instance next to the installed Shuttle with `SHUTTLE_APP=<out>/Shuttle.app scripts/launch-shuttle.sh
  9223 ~/.shuttle/dev-profile`.
- **Controls next to the toolbar search** (chrome://agents sort): `cr-toolbar` has a fork-added `center-end` slot
  after the search field and a `centered-content` part. Style the center with `cr-toolbar:not([narrow])::part(...)`
  (scope to `:not([narrow])`, or the rule also overrides the narrow-mode search icon width); `white-space: nowrap` on
  `cr-toolbar` keeps the right-hand buttons on one line (they wrap otherwise). The Mac window minimum is 500 px wide
  (`Browser.setWindowBounds` clamps), the narrow threshold 900 px.
- **Testing idle-agent cleanup**: `lastActiveAt` is never earlier than the agent's creation. To make an agent look
  idle, backdate both `last_active` and `created` in `<profile>/Default/Preferences` (`shuttle.profiles.<id>`,
  base::Time microseconds as a string) while that browser is closed.
- **WebUI lint in the build**: `@webui-eslint/lit-element-template-structure` fails the build on a ternary in a
  template whose true branch isn't an `html\`` literal (e.g. `${cond ? list.map(...) : nothing}`); return `[]` from a
  method instead. `#include=` in a CSS wrapper header must stay on one line.

- **`xbuild-run.sh linux-lto --version X` makes only the tarball**: the .deb/.rpm need `--deb X` as well (158.0.2:
  `--version 158.0.2 --deb 158.0.2`). `--version` refuses an existing `release/v<X>/linux`, so move a tarball-only
  result aside before rerunning.
- **`publish-packages.sh` wants the per-file `.sha256` next to each package**: pass the copies in
  `release/v<X>/linux/`, not the top-level copies in `release/v<X>/` ("FATAL: no <file>.sha256").
- **Local Network privacy can hit sccache mid-build**: once the WorkerDeck gateway loses LAN access, every compile
  falls back to the Mac without an error (`logs/sccache.log`: "Could not perform distributed compile, falling back
  to local ... No route to host"). `build-sccache.sh`'s preflight only catches it at start ("no build servers
  reachable" while `nc`/`curl` reach the scheduler). Fix: restart the gateway under the current VS Code, stop the idle
  sccache server (`sccache --stop-server`), restart the build.
- **Don't wait on a process with `pgrep -f <pattern>` from a shell whose command line contains the pattern**: it
  matches itself and never ends. Wait on the PID (`while kill -0 <pid>`) or a log line.
- **What a `runtime_enabled_features.json5` edit rebuilds** (2026-12-22): 24 generator targets read it, but a `status` flip
  changed only `runtime_enabled_features.cc`. Check without a build: `gn refs` for the targets, `gn desc --format=json` for
  script and args, run old and new into scratch dirs, compare with the scratch path stripped (outputs embed it).
- **Estimating a rebuild**: a siso dry run (`siso ninja -C out/<Dir> -n -offline chrome`) undercounts, because
  regenerated headers (mojom, json5, grit) only dirty their includers at build time. `siso query deps -C out/<Dir>`
  dumps the deps log of the last build (~18M lines, 6 s); counting objects that include a changed file or a
  regenerated header gave ~10.8k of 40k for .18 → .45 (real: ~13.4k steps incl. regeneration and links).
- **Spot preemption right after a VM build** (2026-11-10): a preemption 30 s after the link lost the unwritten pages:
  `out/<Dir>/shuttle` all zeros ("Exec format error"), 1,878 zero-filled `thinlto-cache` entries (later links reuse
  them: hundreds of "undefined hidden symbol" errors), lost siso state (the rerun became a near-full rebuild the
  ALLOW_FULL guard didn't catch) and a stale `out/.<Dir>.build-lock`. Recovery: delete the zero-filled outputs and
  cache entries (`head -c 16 <f> | tr -d '\0' | wc -c` = 0), remove the lock when no siso runs, rebuild.
  xbuild-run now runs `sync` on the VM as soon as the build is green (cloud-build 52eb5d3).
  **Mid-build preemption** (160.0.0, 2026-12-14): the relaunch failed on the stale lock, and after removing it plus
  the 26 fully zero-filled files the build still failed on a 41 KB `.mojom-module` pickle with a valid head and a
  zeroed tail: the zero-head check misses partly written files. xbuild-run now recovers on its own before the
  relaunch (cloud-build 609e164): lock removed, every file the killed build wrote (`find out/<Dir> -newermt <launch>`,
  `thinlto-cache` included, it lives in the out dir) deleted, `args.gn` too if `build.ninja` went (gn gen reruns).
  The resumed build is then near-full (linux-lto: 100,408 files removed, 13 min on 96 cores).
- **Installed-.deb smoke on a freshly booted VM**: `unattended-upgrades` holds the dpkg lock for minutes ("Could not
  get lock /var/lib/dpkg/lock-frontend", smoke rc 2). xbuild-run's apt-get now waits up to 10 min
  (`DPkg::Lock::Timeout`, cloud-build 934afbb).
- **Don't edit a shell script while it runs**: bash reads scripts as it goes; editing `xbuild-run.sh` mid-run ended
  it with "unexpected EOF" (after the fetch, so nothing was lost that time).
- **Linux headless screenshot latency** (fork 61): captures on background agent tabs can take ~3 s (fallback after an
  unacknowledged ForceRedraw); `scripts/repro-screenshot-hang.mjs` measures it per capture. Not a regression if a
  probe's screenshot takes ~3 s on Linux headless.

- **Starting the build VM by hand** (2026-11-10): `gcloud compute instances <verb> <name> --project=… --zone=…`
  (flags after the verb), and in zsh a command stored in a string is not word-split (use an array). A failed lookup
  blanked `HostName` in `~/.ssh/config` through the same `sed` xbuild-run uses: check the IP is non-empty before
  rewriting. Prefer `xbuild-run.sh` (`--keep`) or `gcloud compute ssh`. The VM may power itself off (idle watchdog,
  Spot preemption) while you test by hand.
- **Release smoke needs the sidecar** (158.0.0, 2026-11-09): the app `xbuild-run.sh mac-lto` fetches has no
  agent-browser (release-mac.sh adds it at signing, in place in the prebuilt dir, signature stripped for the signing
  pipeline: an app smoked after that has a sidecar that dies at launch). `release-mac-xbuild.sh` now smokes a temp
  copy with the pinned sidecar added. Without a sidecar, tab-guards' busy-call check and throwaway's save-text check
  SKIP (save-text hides sidecar errors, the probe asks `get-text`).
- **`out/LinuxReleaseLTO` lags `out/LinuxRelease` on the VM**: Linux PR checks build the non-LTO dir, so the first
  `linux-lto` release after a Chromium merge refuses ("last green on <old major>: near-full rebuild"). Rerun with
  `SHUTTLE_ALLOW_FULL=1` after the maintainer's OK: 158 took 22 min on 192 cores (~$1.11).
- **publish-packages.sh takes the files from `release/v<X.Y.Z>/linux/`**: it wants the `.sha256` next to each package
  (the copies in `release/v<X.Y.Z>/` for the GitHub release have none).
- **Chrome release posts without a browser**: the Blogger feed `https://chromereleases.googleblog.com/feeds/posts/default?alt=json`
  has the full post HTML (security-fix count via `(\d+) security fix`).
- **VM restarted outside xbuild-run**: its ephemeral IP changes and the `shuttle-xbuild` ssh alias keeps the old one;
  use `gcloud compute ssh shuttle-xbuild-1 --project … --zone …` (or let the next xbuild-run update the alias).

- **Headless smoke on the cloud VM after a rebuild** (2026-11-07): three setup steps or most probes fail.
  (1) The rebuild replaces `out/LinuxRelease/chrome_sandbox` without its SUID bit ("No usable sandbox!", every launch
  aborts): install a root-owned copy once, `sudo install -o root -g root -m 4755 out/LinuxRelease/chrome_sandbox
  /usr/local/sbin/chrome-devel-sandbox`, and export `CHROME_DEVEL_SANDBOX=/usr/local/sbin/chrome-devel-sandbox` (a
  later build can't clobber it). (2) A non-login ssh shell has no `node` (probes exit 127): put
  `third_party/node/linux/node-linux-x64/bin` on `PATH`. (3) `tab-guards`' wait-for needs the sidecar next to the
  binary: `scripts/fetch-agent-browser.sh out/LinuxRelease linux-x64`. Then 15/15.
- **Headful probes on the cloud VM** (2026-12-01): the VM has `Xvfb`, so a headful Linux run needs no MAGWIN:
  `Xvfb :99 -screen 0 1280x800x24 &` and `DISPLAY=:99` for the browser. A probe that expects "no request" (headless,
  a switch, a missing file) proves nothing on its own: start a headful control next to it on the same local server
  (`?run=<tag>` per instance) and check that the control's request shows up. Files the browser reads at startup (e.g.
  `shuttle-version`) need their own extracted copy per case, not an edit between launches.
- **In-memory storage partitions still write GPU shader caches to disk** (2026-11-07, fork 59): an in-memory
  `StoragePartition` (throwaway agents) gets `Storage/ext/<domain>/def/{GPUCache,DawnGraphiteCache,DawnWebGPUCache}`
  (~1.5 MB); no cookies or site data. Delete them with the partition; `smoke-throwaway` allowlists exactly these.
- **clang-format reflows whole fork files** (2026-11-07): many fork files predate clang-format (include order from
  rebranding, long lines), so `clang-format -i` on a touched file adds 100+ lines of unrelated noise. Format only the
  changed lines: `python3 third_party/clang-format/script/git-clang-format --binary "$(command -v clang-format)" --diff
  HEAD -- <paths>` (and apply the hunks you own). `clang-format -i --assume-filename` ignores the style for files
  outside the checkout; pipe through stdin instead.
- **Blogger pages (chromereleases.googleblog.com) render their posts with JS**: a plain fetch returns only the title.
  Read them in Shuttle (MCP `allocate-tab` + `get-text .post-body`).
- **Killing a build's shell leaves `out/.<Dir>.build-lock` behind** (2026-11-04): the next build refuses with
  "stale lock (owner N not running)". Remove the lock when no `siso ninja` runs. Stop builds with
  `pkill -INT -f 'siso ninja'` instead: siso exits cleanly and the script removes the lock.
- **`smoke-all` launch FAIL on a fresh dev build** (2026-10-29): the first launch of a freshly built component build
  on a loaded Mac can take longer than the 30 s startup deadline (`browser not ready`, empty log). Rerun with
  `SHUTTLE_SMOKE_READY_S=120`; it is not a regression unless the log shows a crash.
- **Linux host builds use `scripts/build-linux.sh`** (2026-10-14): `build.sh` is the zsh/Mac script; on the Linux host
  it fails without output (no zsh), and the old `logs/build-<Dir>.log` then looks like a fresh result. Check the
  `Script started on <date>` line of the log before trusting a step count.
- **Dry run after a BUILD.gn change reports 0 steps** (2026-10-14): `-n` can't regenerate the ninja files. Run
  `gn gen out/<dir>` (from the real path) first, then the dry run. Read the count from raw
  `autoninja -C out/<dir> -n --quiet=false chrome`: the build script's `-n` showed 0 for v0.1.3 where the real
  number was 158, and in agent shells autoninja adds `--quiet`, which hides the step line. A 0-step dry run on
  MAGWIN after a `git checkout` reset (mtimes only) still built 13 steps (v0.1.3): treat "0" as unknown, not
  "nothing to do".
  Same after a branch switch that changes `chrome/VERSION` (a GN input): `gn gen` first. An out dir checked only
  this way can be stale for days (the Mac dev build: "0 steps" after the 155.0.8059.85 merge, 15,582 after `gn gen`).
- **Way back from a respin trial** (2026-10-18): after building the trial in an out dir, switch back with a fresh
  `chrome/VERSION` mtime and rebuild (~160 steps); `touch -t` to the old mtime would leave the trial's version
  stamps in an "up to date" out dir. `touch -t` only fits out dirs the trial never built. Rerun
  `build/util/lastchange.py -o build/util/LASTCHANGE` too (the gclient hook wrote the trial's SHA).
- **siso metrics credit compiles to the final link target** (2026-10-19): `gn_target` of most compiles in
  `siso_metrics.json` is `chrome:chrome_framework_shared_library`; group by the output path (`obj/<dir>/…`) instead
  (`scripts/siso-report.py`). `duration_nanos` includes the wait for a local slot: use `run_nanos` /
  `utime_nanos + stime_nanos`. An interrupted run's metrics stay as `siso_metrics.0.json` next to the new one.
- **`pkill -f` over ssh kills its own shell** when the pattern appears in the ssh command line (`ssh host 'pkill -f X;
  rm -rf /tmp/X'`). Put the commands in a script file, or use a pattern the command line doesn't contain literally
  (`'user-data-dir=/tmp/sh-pro[f]'`).
- **Call `linux-nsw-check.sh` with an absolute path**: it `cd`s into `src/`, so a relative `scripts/…` call breaks its
  `$(dirname "$0")` lookups. Non-interactive ssh on the Linux host has no node on PATH: export the nvm bin dir first
  (also for `smoke-all.sh`).
- **chrome:// URLs are rejected as command-line arguments** (`ValidateLaunchUrlWebUnsafe`, except headless opt-in);
  inject the tab in `StartupTabProviderImpl` instead (fork commit 38).
- **`-Wunsafe-buffer-usage`** rejects libc calls like `strtoul` and pointer arithmetic in fork code; use base helpers
  (`base::HexStringToUInt`, `std::string_view`).

- **No `scoped_refptr` in DevTools target notifications** (2026-10-12): worker and tab `DevToolsAgentHost`s start with a zero
  refcount and call `NotifyCreated()` from their constructor, so `Target.targetCreated` reaches fork code (e.g.
  `SessionCdpFilter`) synchronously inside that constructor. A temporary `GetForId()` ref deletes the half-built host
  (dev: DCHECK `lock_impl_posix.cc:85 ... use-after-free`; release: silent UAF). Use `DevToolsAgentHost::GetWebContentsForId()`.
  Crash reports: `~/Library/Logs/DiagnosticReports/Shuttle-*.ips`; the DCHECK text is in the Crashpad `.dmp` (`strings`).
- **Astro scoped CSS vs runtime markup** (website): styles in a component's `<style>` don't reach elements created with
  `innerHTML`/`createElement`; wrap those selectors in `:global(...)` under a static parent (`RobotCheck`, `/pro` resets).
- **README video on GitHub** (2026-10-11): `<video>` only plays for GitHub-hosted uploads (`github.com/user-attachments/...`,
  web-editor drag and drop); a committed MP4 or a CDN URL is stripped or shown as a link. Use a GIF for autoplay
  (`ffmpeg ... palettegen=max_colors=192:stats_mode=diff ... paletteuse=dither=bayer`).
- **Worker custom domains vs existing DNS** (2026-10-11): `wrangler deploy` with `custom_domain: true` fails (code 100117) if the
  hostname already has A/CNAME records; delete them in the dashboard first (the wrangler OAuth token has no DNS scope).
- **Releases `/latest` skips pre-releases**: `releases/latest/download/<file>` links only work for a release not marked
  pre-release, with file names matching the uploaded assets.
- **Website mockups: flared tab corners** (2026-10-11): draw them as 13x12 boxes with a `radial-gradient` quarter ring
  (transparent → group color → toolbar color) laid over the tab's side borders, plus `box-shadow: 0 1px 0 <toolbar>`; the old
  border + offset box-shadow trick leaves notches and seams, worst at fractional scale (hero clip).

- **siso agent mode** (2026-10-11): with `CLAUDECODE`/`AI_AGENT` set, siso runs `--quiet` (no progress lines), so
  `build-watch.py` stays silent. `build.sh` and `build-linux.sh` unset both.
- **Unsigned sidecar in `out/Release` gets SIGKILLed** (2026-10-11): `release-mac.sh` strips agent-browser's ad-hoc
  signature so the pipeline can sign it, so page tools fail ("agent-browser exited unexpectedly", exit 137) when you
  smoke the unsigned `out/Release` app. Smoke the signed app from the DMG (or `out/Dev`) instead.
- **Network mode smoke** (2026-10-11): `scripts/smoke-all.sh <binary> --with network` launches a second browser with
  `--shuttle-listen=0.0.0.0` and runs `smoke-network.mjs <port> <udd> [lanIp]` (it waits up to 15 s for
  `<udd>/ShuttleAccessToken`: a cold first start can take >5 s). The default probes must still pass without the flag.

- **Don't touch low-level shared headers for cosmetic removals** (2026-10-07): deleting two unused
  ids from `ui/color/color_id.h` (B2b side panel phase) recompiled most of Blink, because
  `ui/native_theme/native_theme.h` includes it and Blink's theme code includes that (~4,500-step
  incremental build instead of a few hundred). Leave dead ids/enum values in `ui/color/color_id.h`,
  `ui/base/**`, `ui/gfx/**`, `base/**`, `content/public/**`, `third_party/blink/public/**` unless
  something else forces an edit; batch such cleanups for an upstream merge (full rebuild anyway).
  Say so in every surgery brief.
- **macOS icons** (2026-10-08, rebrand): (1) in an Icon Composer `.icon` the whole 1024 canvas is
  the tile (the system masks/insets it), unlike legacy `.icns`/appiconset art drawn in an 824 px
  squircle; layers drawn on the legacy grid look small in the Dock. (2) The asset catalog's `Icon`
  (`Assets.xcassets/Icon.iconset`, document badge) also shows up in the app switcher: rebrand it too.
  (3) Layer SVGs must be standalone valid XML (actool/CoreSVG). (4) Compile with Chromium's
  `tools/mac/icons/compile_car.py` (Xcode 26 actool works; it warns about icns). (5) Renaming the
  product leaves stale `Chromium*.app` bundles in the out dir; delete them.
- **Changing English strings orphans translations** (2026-10-08): grit keys `.xtb` entries by a
  fingerprint of the English message, so edited messages silently fall back to English.
  `scripts/rebrand.py` shows the fix: parse the grd with `grit.grd_reader` before/after, remap the
  ids in every xtb, and edit the translated text the same way.
- **String prunes rebuild a lot too** (2026-10-08): `prune-strings.py --apply` on 6 grd/grdp files
  regenerates `generated_resources.h` etc. (siso showed ~5,250 steps, ~500 after restat skips;
  ~25 min for the Mac build, ~40 min on Linux). Run it once per batch, right before the final build,
  and pause the Linux build while the Mac rebuilds.
- **Deleting a target can orphan a still-used source_set** (2026-10-08): `views:find_bar_owner` was
  linked into the browser only via `ui/webui_browser`'s deps; removing webui_browser compiled fine and
  failed at the final `libchrome_dll.dylib` link (undefined `FindBarOwner::*`). After deleting a
  target, `git grep` its deps list for targets with no other dependent and add them where the
  sources are still used.
- **Git load on the 334k-file checkout** (2026-10-07): `git status`/`git diff` stat every file
  and `git grep` uses all cores (200–460% CPU bursts). `$SHUTTLE_ROOT/src` now sets
  `core.fsmonitor=true` (built-in watcher daemon, `git fsmonitor--daemon status`),
  `core.untrackedCache=true` and `grep.threads=4`: `git status` 1.46 s → 0.07 s. Re-apply on a
  fresh checkout. Syntax checks are separately capped (`SHUTTLE_SYNCHECK_SLOTS`, default 2).
- **Don't build while sources are being edited** (surgery agents): a file edited during its
  compile can leave an object that ninja/siso considers up to date. Stop the build first; the
  finished objects stay valid.
- **Sub-agent temp files:** give each agent its own prefix (`/tmp/<ID>-*`); a shared
  `/tmp/b2b/ed.py` got overwritten by a parallel agent in B2b.

- **Lid closed on battery = no build.** `caffeinate -i` can't prevent clamshell sleep on
  battery; the Mac only dark-wakes every ~15 min (~15 compiles each). Keep it on power with the
  lid open, or `sudo pmset -a disablesleep 1` (undo with `0`).
- **Never send keystrokes to the GUI** (osascript/System Events): the user works in parallel and
  input lands in their apps. Drive the fork via CDP (`--remote-debugging-port=9333`, Node 24 has
  a global `WebSocket`; Python lacks `websockets`), and ask the user for omnibox/keyboard tests.
- **Sub-agents:** Sonnet 5.5 context is >200k (an agent ran to 290k without compacting); watch
  usage from the transcript JSONL. Long agents occasionally stall on the API stream watchdog;
  resuming via SendMessage stalled again — finishing the remainder directly was faster.
- **zsh:** `$V:r` is a filename modifier, write `${V}`; no bash-style array joins; `//chrome/*`
  globs fail unquoted (`gn check out/Dev '//chrome/*'`).
- **googlesource 429s:** rerun gclient with `-j 4`.
- **Metal Toolchain** for ANGLE: `xcodebuild -downloadComponent MetalToolchain` (done).
- **GN args:** `enable_nacl` no longer exists; don't set `use_lld=false`; official build needs PGO
  profiles or `chrome_pgo_phase=0`.
- **Throttling:** the build scripts set nice 19 and `-local_jobs`; `taskpolicy -c background` only on request
  (`SHUTTLE_BG=1`: efficiency cores only, ~14× slower).
- **Restoring files rewrites mtimes** and forces dependent rebuilds; prefer dry runs.
- **Full-tree `git grep`:** ~2s over `chrome components ui`; fine sequentially, never several in
  parallel from scouts.
- **Checking a failed grit/TS step without the build:** copy the command from
  `out/Dev/siso_output` (or the live ninja graph via `subninja`; stale `obj/**/*.ninja` mislead).
  For grit redirect `-o`, `--depfile`, `--depdir` to `/tmp` and drop `--write-only-new`,
  `--depend-on-stamp`, `--assert-output-file-list`. `.grd` entries may use backslash paths.
- **Dev builds crash on WebUI JS errors** and `DUMP_WILL_BE_NOTREACHED`. A WebUI page whose Mojo
  handler was removed fails at startup; disable the feature that loads it.
  `--disable-crash-on-webui-js-error` helps triage.
- **Static include-fix agents over-delete** generated `buildflags.h` includes and headers of
  still-existing classes; check before building.
- **`deadfiles` vs. GN args:** code behind a disabled arg can be pruned while still called; link
  errors reveal it; restore with `git checkout chromium -- <files>`.
- **Orphaned sources:** deleting a GN target can drop `.cc` files that other code still needs
  (B1: `ChromeColorsFactory` compiled only in the deleted `new_tab_page:impl`). Shows as a link
  error.
- **Deleted tab helpers / services can create others as a side effect** (SearchTabHelper created
  `OmniboxTabHelper`; ToastController CHECKs it at startup). Grep a deleted class's constructor
  for `CreateForWebContents`/`GetForProfile` before removing its attach site.
- **`build/util/MINIBRANCH`** is untracked noise; never commit it.
- **`pgrep -f` self-match:** a monitor's own command line matches its pattern.
- **macOS:** the checkout (`~/projects/shuttle-browser/shuttle`, was `~/chromium`) is excluded from Time Machine (sticky, survived the
  move) and Spotlight (path-based Privacy list: re-add after a move); XProtect scans each new
  binary (~0.5s).
- Old profiles from pre-batch builds trip migration DCHECKs; always use a fresh
  profile (`smoke-all.sh` makes one per run).
- **Stubbed KeyedService factories (B2a):** a factory's `DependsOn()` calls also *register* the
  factories it depends on. Stub or delete one and those others hit "Trying to register
  KeyedService Factory … after EnsureBrowserContextKeyedServiceFactoriesBuilt" at startup. Diff
  the old `DependsOn` list (`git show HEAD:<factory>.cc`) against
  `chrome_browser_main_extra_parts_profiles.cc` and register the survivors explicitly.
- **`-k 0` stops early** when a generator (grit, mojom, ts) or the link fails ("cannot make
  progress"). Before the build: scan `.grd`/`.grdp` `<part>`/`<include>` files and
  `siso query inputs -C out/Dev chrome` for missing sources.
- **Frameworks linked by deleted targets:** macOS frameworks (e.g. SystemConfiguration) may have
  reached the link only through a deleted target; add `frameworks = [...]` to the real users.
- **Agent sizing:** B2a's 3 ownership areas each needed 3 agent waves (~140k context per agent).
  Split big batches into 5–6 areas and ask the user for the agent cap up front.
- **`*.grd.gritdeps` (B2c):** `components/components_strings.grd.gritdeps` and
  `chrome/app/generated_resources.grd.gritdeps` are checked-in input lists for grit. When a
  `.grdp` is deleted, delete its line there too, or siso fails at schedule time with
  "`<file>.grdp`, needed by `…__strings_grit.d.stamp`, missing and no known rule". (This, not
  kept code, is why B2a had to restore `saved_tab_groups_strings.grdp`.)
- **Never break `gn gen` while agents run (B2c):** `syntax-check-file.sh` calls `gn outputs`;
  one bad BUILD.gn dep makes it print "no object" for *every* file, so all agents silently skip
  verification. After any BUILD.gn edit during surgery, run `gn outputs` on one file.
- **Agent sizing (B2c):** 6 areas, 6 Sonnet agents: 4 finished, 2 stopped at ~70% within 5–10
  min (WebAuthn + Safe Browsing, actor + misc). Heavy-reading areas (big dialog
  controllers/models) need half the scope of mechanical areas.
- **Smoke test must end with `Browser.close` (B2c):** late KeyedService registrations
  (`AppSessionServiceFactory`) only fire at shutdown. `scripts/smoke-all.sh` owns that: it closes the browser it
  started, checks its exit status (`close-*` rows) and greps the log (`log-fatals`). Probes never close the browser.
- **Removed `IDS_*` pass syntax checks (B2c):** `out/Dev/gen/**/grit/*.h` are stale until grit
  reruns. Before the build, grep kept code for the removed grdps' message names.
- **Don't steal focus:** smoke tests run `--headless` (`"…/Shuttle.app/Contents/MacOS/Shuttle" --headless … &`):
  since commit 22 the first agent tab creates a window, which macOS orders in front even with
  `open -g` (2026-10-08). Windowed: `open -g -n -a …/Chromium.app --args …`;
  `smoke-cdp.mjs` opens targets with `background: true`. `open --stdout` appends to the log.
- **Per-session CDP (2026-10-08, `ac/session-cdp`):** `open-session` returns
  `ws://<host>/devtools/session/<id>`; `chrome/browser/shuttle/session_cdp_filter.cc` filters it (and page
  connections to leased tabs). `scripts/smoke-session-cdp.mjs [port]` (env `PLAYWRIGHT_CORE`, `AGENT_BROWSER` for
  the optional checks). Gotchas: commands a filter sends from inside an agent-host event must be **posted**
  (re-entrant `Target.detachFromTarget` during auto-attach crashed `TargetHandler::AutoAttach`); a
  `DevToolsAgentHostClient::GetTypeForMetrics()` must be DevTools/Extension/RemoteDebugger/Other (DCHECK in
  `chrome_devtools_session_base.cc`); a client that auto-attached with `waitForDebuggerOnStart` holds new
  navigations until it **disconnects**, even after `setAutoAttach false` (upstream). Emulation on a tab without a
  view crashed the browser upstream (fixed in `WebContentsImpl::SetDeviceEmulationSize`).
- **Page tools / agent-browser sidecar (2026-10-08, `ac/agent-browser`):** `scripts/fetch-agent-browser.sh
  <app>/Contents/Helpers [platform]` installs the pinned agent-browser (npm tarball, via `npm pack` or `curl` from the
  registry when npm is missing, checked against its pinned sha512,
  the platform binary against its pinned sha256 before it is copied or run; LICENSE + NOTICE, ad-hoc codesign;
  `AGENT_BROWSER_SRC=<unpacked package>` skips the download but not the hash check). A version bump means new pins
  (`npm view agent-browser@<v> dist.integrity`, `shasum -a 256 package/bin/agent-browser-*`). The browser finds it in
  `Contents/Helpers/agent-browser`, or `SHUTTLE_AGENT_BROWSER=<binary>` for dev runs. Relinking `chrome` keeps
  the Helpers copy. The page tool list lives in `config/agent-browser-tools.json`; after edits run
  `node scripts/gen-page-tools.mjs` and commit the regenerated fork file `chrome/browser/shuttle/page_tools_data.inc`.
  smoke-mcp checks a
  list of required tool names (not a count). Gotchas: `AGENT_BROWSER_PIN_TAB=1` makes a fresh daemon open a stray tab; the daemon
  outlives the MCP process (send `close`, idle timeout as fallback).
  Version bump check (0.41.2, 2026-11-10): diff the `tools/list` of old and new binary for every `ab` tool in the
  config plus `tab_switch`, `scroll_into_view` and `close`. `agent-browser mcp --tools all` **paginates** `tools/list`
  (64 per page, `nextCursor` "64", "128"; 156 tools): follow the cursor, or tools look missing.
- **zsh in the Bash tool:** `$VAR` holding several words does **not** split (`scripts/x.sh $FILES` passes one
  argument). Pass arguments literally or use `${=VAR}`.
- **Popup cookie regression:** `node scripts/check-popup-cookies.mjs <binary> <evidence-dir>` launches its own
  temporary profile and debugging port. It loads `test-data/popup-extension` and serves only neutral loopback pages.
  It checks extension-created app popups, child popups, session ownership and explicit ungrouping in a normal window.
  It runs headless by default. For native window checks use a dedicated X11 display, with both `DISPLAY` and
  `SHUTTLE_POPUP_TEST_DISPLAY` set to that display. Never point it at an existing profile or browser.
- **Probes share a profile:** each uses its own agent id prefix (`smoke-`, `smoke-sc-`, `smoke-agents-`,
  `smoke-focus-`, `smoke-net`) and deletes its agents/sessions/tabs at exit, even on failure; only smoke-mcp
  `--phase1` leaves `smoke-persist` for `--phase2`.
- **Moving the checkout loses siso's state unless you rewrite it first** (2026-10-13, `~/chromium` →
  `~/projects/shuttle-browser/shuttle`): `.siso_fs_state` (zstd, so `strings`/`grep` show nothing) is keyed by
  absolute path; the first siso run at the new path, even `-n`, drops every old entry → "command line not found in
  log", full rebuild (~48k steps). `.ninja_log` is truncated each run, no help. Before ANY siso run after the move:
  `siso fs export -C out/<Dir> > state.json` per out dir (and back up `.siso_fs_state*`, `.siso_deps`,
  `siso_explain*`), `mv`, rewrite old→new path in the JSON, `siso fs import -C out/<Dir> < state.json`, `gn gen`
  (Xcode paths like gperf are stored relative, so their `../` depth changes). Keep an old→new symlink:
  `.siso_deps` holds absolute depfile paths from some generators (v8 inspector_protocol → ~155 Blink files
  recompile otherwise). They are not plain text there, and an entry only changes when its action reruns, so neither a
  0-step dry run nor a real build proves it's gone (the Linux host dropped its symlink after real builds of every out
  dir and still rebuilt ~220 steps per dir: regenerated inspector headers, mostly unchanged). Keep the symlink until you're ready to pay that rebuild. Done this way on 2026-10-13 (`shuttle/src` → `src` one level up): dry runs matched (503 and
  6,174 steps); only 12 Blink gperf actions reran (the relative Xcode gperf path changes with the depth), 4 outputs
  changed. Linux build host, same day (`~/chromium` → `~/projects/shuttle-browser`): dry runs matched (Dev 1 → 1,
  Release 0 → 1: `about_credits.html` lists `build.ninja` as an input, so any `gn gen` makes it stale). Build only via the real path: the scripts resolve it (`pwd -P` / `realpath`), so a symlinked cwd is safe for
  them, but raw `gn`/`siso` from a symlinked cwd would register a second path. If the state is already lost: the siso "adopt" patch + pre-move explain logs
  (`_docs/siso-adopt/`) brought the Mac dev build from 47,948 to ~1,060 steps.
- **`-local_jobs` is the real parallelism cap:** siso ignores `-j` above the core count ("Ignoring -j 24"), and until
  2026-10-16 `build.sh` put extra args after the target, where siso never read them. The scripts now always pass one;
  unthrottled, a local build loaded the Mac to 58 and cut the maintainer off.
- **Official builds link with export lists** (`chrome/app/app.exports` for the app + helpers,
  `chrome/app/framework.exports` for the framework); dev builds don't use them, so pruning can break only the
  release link. After removals, check both lists for deleted files/symbols (2026-10-11 release failure).
- **Agent workerdeck shells die with the Claude session:** a long build started via `shell_run` is killed when
  the session ends (no `BUILD EXIT` in the log). Keep the session open or have the maintainer start the shell.
- **The build host disk:** WSL2's `df /` shows the virtual disk size (~1 TB), not real space. Real free space is the
  Windows host drive: `ssh <build-host> df -h /mnt/c` (the WSL disk image `ext4.vhdx` lives on C:).
- **MCP server (2026-10-08, `ac/mcp`):** `scripts/launch-shuttle.sh [port] [dir]` starts the
  `out/Dev` build on **9222** (persistent `~/.shuttle/profile`) and refuses if another browser
  holds the port (Shuttle owns 9222 by design; don't run Google Chrome with remote debugging).
  The repo's `.mcp.json` points Claude Code at `http://127.0.0.1:9222/mcp` (approve it once at session
  start). `scripts/smoke-mcp.mjs <port>` tests the server; popups triggered over CDP need
  `Runtime.evaluate` with `userGesture: true` (popup blocker). Official SDK check:
  `npx @modelcontextprotocol/inspector --cli http://127.0.0.1:9222/mcp --transport http --method tools/list`
  (run from an empty temp dir).
  `scripts/smoke-agents-page.mjs [port] [shotDir]` drives `chrome://agents` (fresh profile; create, edit +
  avatar, open tab, show tab, end session, delete, live refresh, search; screenshots optional). CDP gotchas
  for WebUI tests: pages opened with `background: true` are hidden, so a `cr-dialog` 'close' event can
  arrive late (after a reopen); type into `crInput.inputElement` + dispatch `input` to fire `value-changed`.
  Live-test findings (2026-10-08): the Claude Code MCP client caches tool schemas, so after
  renaming tools (`ac/agent-identity`) relaunch Shuttle with the new build and run `/mcp`
  reconnect. Tab groups aren't visible over CDP: group label/color/sync checks need a human check.
  Google's `/sorry` reCAPTCHA on our network is IP-level (plain `curl` gets it too), not an
  Shuttle fingerprint; the agent profile keeps the cookie once he solves it.
  Test-browser loop: close it before relinking `out/Dev` (new renderers would load the new dylibs);
  launch with `open -g -n --stderr <log> ... --enable-logging=stderr` to catch renderer crashes; a dead
  (Aw-Snap) tab makes CDP `Runtime.evaluate` hang, so probe tabs with `timeout 5`.
- **Scripts added in sweep 2:**
  - `scripts/prune-tests.py`: computes the delete set from `gn gen --ide=json` (written to `out/TestScan`). Targets that test
    targets outside scope still need (blink, cc, net, headless) stay pinned. It skips `.gitignore`
    files: deleting them un-ignores CIPD test data, which `git add -A` then stages. It also skips
    submodule gitlinks and untracked (CIPD) `BUILD.gn` files. Afterwards run `fix-gn-refs.py`, then
    `gn-fix-unresolved.py` (since replaced by `gn-fix-loop.py`), then fix leftovers by hand:
    "Assignment had no effect" for unused GN variables, and `get_target_outputs` on removed
    targets (content_shell's Mac bundle).
  - `scripts/prune-policies.py`: upstream marks a deleted policy as `N: ''` in `policies.yaml`.
    A `policy_atomic_groups.yaml` file left empty must be deleted, because pyyaml loads it as
    None. Leave the device proto maps alone (not validated). On Mac only policies supported on Mac
    generate `key::k*` constants, so deleting non-Mac policies needs no Mac C++ change. Validate
    with `autoninja -C out/Dev components/policy:policy_code_generate`.
  - `scripts/prune-strings.py`: `.gritdeps` paths are repo-relative. Components grdps are also
    listed in `components/strings/BUILD.gn`, so run `fix-gn-refs.py` afterwards.
  - `git grep -E` has no `\w`: use `[A-Za-z0-9_]`.
  - A big `-w -E` alternation over the tree is very slow (minutes). Grep `-o` a broad pattern once,
    then intersect sets in Python.
- **Linux / two-machine tooling (2026-10-06, details in `docs/LINUX.md`):**
  `scripts/build-linux.sh`, `config/args-linux.gn`, `scripts/linux-read-set.py` (base read set on
  the Linux host), `scripts/linux-restore-set.py`, `scripts/gn-fix-loop.py`,
  `scripts/restore-includes.py`, `scripts/restore-strings.py`, `fix-gn-refs.py --base REF`.
  `restore-strings.py` wraps each restored message in its base `<if>` stack (an earlier version
  anchored by neighbour and put 43 Linux strings under `is_macosx`); afterwards run
  `scripts/grd-if-check.py` (messages whose `<if>` stack differs from branch `chromium`; expects no
  output). Stale `gen/` headers in `out/Dev` can hide includes of deleted mojoms on Mac.
  Every removal batch from now on must build on macOS *and* Linux before its commit.
- **Git:** fork remote `github` (private). Snapshot commits have no `Change-Id`; `lastchange.py`
  is patched to fall back to the newest commit (otherwise LASTCHANGE = 0, build year 1970).
- **Sweep 2 runtime gotchas:**
  - A factory may be registered *only* through `DependsOn()` from another factory. Deleting the
    dependent factory leaves it unregistered, and the first lazy `GetInstance()` hits the
    late-registration DCHECK in `dependency_manager.cc`. Before deleting a factory, check
    whether its `DependsOn` targets are registered anywhere else.
  - Replacing a function body with `return {}` can break callers that assume a non-empty
    result (`.front()`): `FluentLanguageModel` crashed Read Anything. Grep the callers.
  - Capture the browser log with `open -g -n --stdout /tmp/sh-smoke.log --stderr
    /tmp/sh-smoke.log -a …`. Read Anything is `chrome-untrusted://read-anything-side-panel.top-chrome/`.
  - `scripts/prune.py` `grd_refs()` protects every file a used `.grd`/`.grdp` references
    (grit reads `.xtb` files and some parts without declaring them as inputs).
- **Helpers added in B2c:** `scripts/gn-fix-unresolved.py` (since replaced by `gn-fix-loop.py`; gn-gen loop that strips deps on
  removed targets; run after `fix-gn-refs.py`), `scripts/delete-classes.py` (remove whole classes
  from a .h/.cc pair, handles split return types and `= default` dtors). Manifest generation for
  big batches: script it from the scout report with `git ls-files` + regex (see `prune/b2c.txt`),
  since `remove` rules match exact paths or directories only.
- **`git checkout` of an unchanged file still triggers a rebuild (B2d):** Siso decides by mtime.
  Reverting an agent's edit to `base/threading/thread_restrictions.h` with `git checkout` gave it
  a new mtime and scheduled ~30k steps instead of ~9k. Fix: `touch -t <old time>` on files whose
  content equals HEAD. Never edit `base/` headers for a batch (A4 did for one friend
  declaration; an overload in the caller avoids it).
  Same after `git checkout main && git merge --ff-only` from a branch (2026-10-16): 11,284 files of the merge diff
  got a new mtime, the Mac's `out/Dev` scheduled 58k steps. Recovery: files with that mtime minus those changed since the
  last green build → `touch -t <before the build>`; the rest → `touch -t` their last commit time
  (`git log -1 --format=%cd --date=format-local:%Y%m%d%H%M.%S`). `out/Release` went back to a 5 min build. Don't
  start (and kill) a build before the restore: those runs relinked `protoc` and regenerated headers, so
  `out/Dev` still needed ~44k steps. Move branches with `git branch -f`.
  After a PR merge (2026-10-18, both hosts): `git switch main` while local `main` still points at the old commit, then
  `merge --ff-only`, is the same round-trip (44 files on the Mac, 99 on MAGWIN; `chrome/VERSION` among them). Move
  the ref first, then switch: `git fetch github && git branch -f main github/main && git switch main`.
  `touch` times are local time: agent shells on MAGWIN run in UTC, so `touch -d "2026-10-17 12:00"` landed 8 h late
  and fixed nothing. Give an offset (`touch -d "2026-10-17 12:00 +0800"`) and check with `siso_explain` / a dry run.
  Testing a change on the other host before it's pushed: send it as a patch, `git apply` it there (uncommitted).
  After the push, `git merge --ff-only` refuses ("local changes would be overwritten") even when the content is
  identical: `git add` those files first (index = target), then the fast-forward leaves them and their mtimes alone
  (fork 45 on Linux, 2026-10-17: dry run 0 steps). Never stash or checkout them.
- **Deleted `.grdp` also lives in the `.grd` itself (B2d):** remove the `<part file=...>` line in
  `components/components_strings.grd` as well as the `.gritdeps` entry.
- **Checked-in TS API definitions (B2d):** `tools/typescript/definitions/*.d.ts` mirror the
  extension IDL/webidl; when an agent removes a member from the webidl, drop it there too, or the
  WebUI `build_ts` step fails (TS2741).
- **B2d sizing:** 4 Sonnet agents on 80-120 files each all finished in one pass (~35 min each,
  250-460k context). A file-disjoint ownership by directory plus per-agent file lists from
  `git grep` of removed symbols worked; cross-agent requests in the reports were few (~10).
- **Official-only build inputs (2026-10-11, first release build):** removals that dev builds never notice break
  only `is_official_build`: `chrome/app/app.exports` (helpers link with it), exported symbols in
  `chrome/app/framework.exports`, and the symbol list in `chrome/app/framework.order` (checked by
  `verify_chrome_framework_order`). When a removal deletes an entry point, grep `chrome/app/*.exports`,
  `*.order` and the signing parts (`chrome/installer/mac/signing/parts.py`) for it.
- **Release signing (2026-10-11):** `scripts/release-mac.sh` runs Chromium's `sign_chrome.py`; it calls `codesign`
  without `--force` (so the sidecar's ad-hoc signature is stripped first), rejects non-code files in
  `Contents/Helpers` (sidecar license files live in `Contents/Resources`), and its pre-notarization `spctl` check is
  off (macOS 26 rejects an unnotarized Developer ID app). It keeps only the DMG; the verify step mounts it.
  `codesign --strict` fails on any copy of the app from the DMG (`hdiutil makehybrid` sets
  `com.apple.FinderInfo`; installed Google Chrome fails the same way); Gatekeeper accepts it, so verify without
  `--strict`. Timing: small change ~45 s release build + ~5 min sign/notarize (two Apple round trips).
- **Smoke flakes under load (2026-11-06):** with the Mac at load ~18, `smoke-all.sh` failed one different probe per
  run (`session-cdp` "foreign tab created during auto-attach is not stalled", `home-tab` "Runtime.evaluate: no reply
  in 20000 ms"); the third run passed 14/14. Rerun once before debugging a single smoke failure.
- **sccache-dist stale job slots after a network drop (2026-11-06):** when the build host loses Wi-Fi mid-build
  (adapter reset), jobs whose state POST failed stay counted: `sccache --dist-status` showed `in_progress` 11 with 1
  clang running, and the client fell back to local compiles ("Insufficient capacity across 2 available servers").
  Restarting `sccache-dist-scheduler` on the host clears it (servers re-register within ~15 s). MAGWIN's Wi-Fi
  receive rate was 52 Mbit/s until adapter power saving was turned off (then ~700): a slow host link makes the
  build upload-bound and adds 300-500 ms LAN latency for everyone on MAGWIN.
  The scheduler/server ports are allowed by Hyper-V firewall rules pinned to the Mac's LAN IP
  (`Get-NetFirewallHyperVRule`, `SH-Sccache-LAN`): after the Mac got a new DHCP address the build hung at
  `sccache --dist-status` (ssh still worked). Fix: `Set-NetFirewallHyperVRule -Name SH-Sccache-LAN -RemoteAddresses
  <mac ip>` (admin PowerShell) or a DHCP reservation for the Mac.
- **`smoke-mcp.mjs` timing flake (2026-10-11):** on a fresh profile the first one or two runs can fail "cookies
  isolated" / "opened tabs join the session" (fixed 1.5-2 s sleeps); reruns pass. Poll instead of sleeping.
- **en-US-only UI (B3, 2026-10-11):** `scripts/prune-locales.py` keeps `lang="en-US"` and `lang="en"` grit elements
  (`lang="en"` marks untranslated data packs and the English omnibox pedal synonyms xtb: dropping them breaks the
  build), deletes every other `<output>`/`<file lang=...>`, per-language `<if expr="'xx' == lang">` includes (Google ToS)
  and the `.xtb` files, and empties `<if>` blocks left behind. Hardcoded locale lists that GN can't subtract from an
  en-US-only `all_chrome_locales` (`Item not found`) were in `components/strings` (locale settings),
  `components/omnibox/resources`, `base/win/embedded_i18n` and `components/policy` (`policy_templates.gni`); after a
  merge, `gn gen` points at new ones. `scripts/rebrand.py` no longer remaps xtb ids.
- **What the on-device model stack still feeds (B3):** `third_party/blink/public/mojom/ai/*.mojom` import
  `services/on_device_model/public/mojom`, so `services/on_device_model` stays (unbuilt service:
  `use_on_device_model_service=false`, `build_with_model_execution=false`). `OptimizationGuideGlobalState` also owns the
  prediction manager for the former TFLite models (omnibox scoring, language detection, permissions), so it stays
  with its on-device parts cut; TFLite itself went in fork 75 (decision/safety models refuse to load). `feature_registration.*` stays for the GenAI policy/settings prefs (`kGeminiSettings` etc.).
- **Renderer-requested interfaces:** when removing a browser-side implementation whose interface renderers still request
  (`safe_browsing::mojom::ExtensionWebRequestReporter`), keep the binder registered and drop the receiver instead of
  unregistering it.
- **`fix-gn-refs.py` and partly deleted dirs:** deleting only some files of a directory whose `BUILD.gn` is already gone
  (here `.xtb` files under `ui/android`) makes it strip refs to that dir's targets everywhere (dead `is_android` deps,
  harmless). Review the `del` lines when a batch also deletes data files.
- **`prune-tests.py` and other platforms' sources (B3):** the scan runs `gn gen` with the Mac's args, so Linux-only
  production sources named like tests (`stub_*`, `fake_*`: ozone stubs, `fake_input_method_context`, bluetooth
  dbus/floss fakes) looked unreferenced and were deleted (78 files, Linux build broke). It now skips any file that an
  enclosing `BUILD.gn` still names. Any Mac-only scan that deletes files needs the same guard, or a Linux `gn gen` check.
- **Agent avatars are PNG/JPEG only (2026-10-11):** `create-agent`/`update-agent` accept any `data:image/` URL, but the
  sandboxed image decoder doesn't decode SVG, so an SVG avatar leaves the tab-group chip and `chrome://agents` empty.
- **`allocate-tab` width/height = device emulation:** in a visible window the page renders at that size and leaves a grey
  band; `set-tab-viewport` has no reset (release the tab and allocate a new one). Leave them off for screenshots/footage.
- **Open codecs in release builds:** Shuttle release builds can't play H.264/AAC; web content we ship (site videos) needs
  a WebM (VP9/AV1, Opus) source first.
- **Window footage on macOS without input:** get the window id via `CGWindowListCopyWindowInfo` (owner "Shuttle", layer 0),
  then `screencapture -x -o -l<id> shot.png` or `screencapture -v -V <seconds> -l<id> clip.mov`; drive the page with MCP
  page tools / CDP (never keystrokes).

### Popup identity probe

On Linux, `DISPLAY=<dedicated-display> SHUTTLE_POPUP_TEST_DISPLAY=<dedicated-display>` with
`node scripts/check-popup-agent-label.mjs <binary> patched <evidence-dir>` checks native popup titles and captures
browser chrome through `scripts/lib/popup-window.py` (Python 3 and libX11). It launches its own browser and profile,
uses `test-data/popup-extension`, and serves only neutral loopback pages. Checks cover ordinary and agent popups,
app popups, redirects, nested popups, narrow windows, live name/color edits and page titles. The `baseline` mode
records the appearance before the label change; cookie-preservation assertions still fail before the cookie fix.

### Agent cache purge check

`scripts/check-cache-purge.sh <binary|Shuttle.app>` (fork 88, manual, not in `smoke-all`): the agent caches live in
the platform cache tree (`~/Library/Caches/<product>/<profile>`, `~/.cache/...`) only when the profile sits under the
app-data dir (`~/Library/Application Support`, `~/.config`). smoke-all's temp profiles map the cache into the profile,
so the purge code never runs there. The script uses its own `ShuttleCachePurgeCheck` profile in the real location
(removed afterwards) and a local cacheable page: delete after close and while loaded, the restart sweep, owner marker,
trash, id reservation, and the guards (non-cache content, uppercase names, unrelated `.trash-*`, regular files, links,
another profile's marker, shared tree, a FIFO marker). 23 checks; on a build without 88 eight of them fail.

## Agent tab restoration

See [Agent tab restoration](AGENT-TAB-RESTORE.md) for ownership and isolated checks.
