#!/usr/bin/env bash
# smoke-all.sh: the owned smoke run. Launches <binary> with its own temp profile (--remote-debugging-port=0, port read
# from DevToolsActivePort), runs the probes, closes the browser itself (Browser.close, bounded wait, kill -9 only of
# the PID it started), checks the exit status and the log for fatals, removes its temp dir, prints PASS/FAIL/SKIP.
# Usage: scripts/smoke-all.sh <binary|Shuttle.app> [--with network,push,automation] [--mode headless|x11|wayland]
#   Groups of probes, each with its own browser and profile; headless runs SHUTTLE_SMOKE_JOBS (4) of them at a time.
#   Default: cdp, session-cdp, agents-page, isolation (agent storage across blank tabs), focus, sandbox (Linux only: the page is not built on macOS), mcp phase 1,
#   restart on the same profile, mcp phase 2, tab-guards, webmcp (own launch, ends with Browser.close), page-tools (2x), throwaway. Opt-in: network (own launch with --shuttle-listen=0.0.0.0, LAN),
#   push (needs SHUTTLE_SMOKE_NET=1, else SKIP), automation (own launch: --enable-automation, no debug port; binds
#   9222 when free, else a free port). x11/wayland use the WSLg defaults (DISPLAY=:0, /mnt/wslg/runtime-dir) unless
#   set. Run it under nice -n 19 on a shared machine. Env: SHUTTLE_SMOKE_READY_S (startup deadline, default 30).
# Exit: 0 all passed, 1 a FAIL, 2 usage, 3 no FAIL but something skipped (open, not green).
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd -P)"
G='FATAL|Check failed|DUMP_WILL_BE|Trying to access an unregistered pref|Trying to register KeyedService Factory|DanglingRawPtrDetected'
usage() { echo "usage: smoke-all.sh <binary|Shuttle.app> [--with network,push,automation] [--mode headless|x11|wayland]" >&2; exit 2; }
[[ $# -ge 1 ]] || usage
bin=${1%/}; shift; mode=headless; with=,
while [[ $# -gt 0 ]]; do
  [[ $# -ge 2 ]] || usage
  case $1 in --with) with=",$2," ;; --mode) mode=$2 ;; *) usage ;; esac
  shift 2
done
[[ $mode =~ ^(headless|x11|wayland)$ ]] || usage
for w in ${with//,/ }; do [[ $w =~ ^(network|push|automation)$ ]] || usage; done
# Windows of parallel runs would disturb the focus and window checks: only headless runs side by side.
jobs=${SHUTTLE_SMOKE_JOBS:-4}; [[ $mode == headless ]] || jobs=1
exe=$bin; [[ $bin == *.app ]] && exe="$bin/Contents/MacOS/$(basename "$bin" .app)"
[[ -f $exe && -x $exe ]] || { echo "not an executable: $exe" >&2; exit 2; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/shuttle-smoke.XXXXXX") || exit 2
log="$tmp/browser.log"; pid=; port=; ready=; ec=; fail=0; open=0; results=()
trap 'kill $(jobs -rp) 2>/dev/null; wait; rm -rf "$tmp"' EXIT; trap 'exit 130' INT TERM
note() { results+=("$(printf '%-17s %s' "$1" "$2")"); case $2 in FAIL*) fail=1 ;; SKIP*) open=1 ;; esac; }
to() { if command -v timeout >/dev/null; then timeout "$@"; else perl -e 'alarm shift; exec @ARGV or die "exec: $!"' "$@"; fi; }

launch() {  # launch <profile> [args...]: start the browser in the background, wait until CDP answers
  local prof=$1 a; shift
  rm -f "$prof/DevToolsActivePort"  # left over from the previous launch on the same profile
  a=(--user-data-dir="$prof" --no-first-run --no-default-browser-check --enable-logging=stderr "$@")
  [[ $(uname) == Darwin ]] && a+=(--use-mock-keychain)
  case $mode in
    headless) a=(--headless "${a[@]}") ;;
    x11) a=(--ozone-platform=x11 "${a[@]}"); export DISPLAY=${DISPLAY:-:0} ;;
    wayland) a=(--ozone-platform=wayland "${a[@]}")
             export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/mnt/wslg/runtime-dir} WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-wayland-0} ;;
  esac
  echo "== launch ${a[*]}" >> "$log"
  "$exe" "${a[@]}" about:blank >> "$log" 2>&1 &
  pid=$!; port=; ready=
  local end=$((SECONDS + ${SHUTTLE_SMOKE_READY_S:-30}))
  while (( SECONDS < end )); do
    kill -0 "$pid" 2>/dev/null || { echo "browser exited during startup"; tail -5 "$log"; return 1; }
    port=$(head -1 "$prof/DevToolsActivePort" 2>/dev/null)
    if [[ $port =~ ^[0-9]+$ ]] && curl -fsS -m 2 "http://127.0.0.1:$port/json/version" >/dev/null 2>&1; then
      ready=1; echo "browser pid $pid, CDP port $port"; return 0
    fi
    sleep 0.5
  done
  echo "browser not ready after ${SHUTTLE_SMOKE_READY_S:-30} s (port '$port')"; tail -5 "$log"; return 1
}
stop() {  # close our own browser (only $pid, never by port), wait at most 30 s, then kill -9; sets ec
  [[ -n $pid ]] || return 0
  if [[ -n $ready ]] && kill -0 "$pid" 2>/dev/null; then
    to 15 node -e 'fetch(`http://127.0.0.1:${process.argv[1]}/json/version`).then((r) => r.json()).then((v) => {
      const w = new WebSocket(v.webSocketDebuggerUrl); w.onopen = () => w.send(JSON.stringify({ id: 1, method: "Browser.close" }));
      w.onmessage = w.onclose = () => process.exit(0); })' "$port" >/dev/null 2>&1
    local end=$((SECONDS + 30))
    while kill -0 "$pid" 2>/dev/null && (( SECONDS < end )); do sleep 0.5; done
  fi
  if kill -0 "$pid" 2>/dev/null; then kill -9 "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; ec=killed
  else wait "$pid" 2>/dev/null; ec=$?; fi
  pid=; ready=
}
closed() { stop; if [[ $ec == 0 ]]; then note "close-$1" PASS; else note "close-$1" "FAIL (exit $ec; 133 = SIGTRAP)"; fi; }
probe() {  # probe <name> <seconds> <script> [args...]: probe deadline + hard timeout as backstop
  local name=$1 s=$2 rc t=$SECONDS; shift 2
  echo "== $name"
  SHUTTLE_SMOKE_DEADLINE_MS=$((s * 1000)) to $((s + 15)) node "$here/$1" "$port" "${@:2}" 2>&1 | sed 's/^/   /'
  rc=${PIPESTATUS[0]}
  t="$((SECONDS - t)) s"
  case $rc in 0) note "$name" "PASS $t" ;; 3) note "$name" "SKIP $t" ;; *) note "$name" "FAIL (rc $rc) $t" ;; esac
  return "$rc"
}

extra=(); [[ $with == *,push,* ]] && extra=(--vmodule="checkin_request=1,registration_request=1,gcm_*=1,mcs_client=1,push_messaging*=1")
# windowed focus check: macOS windowed and X11 only (Wayland has no foreign-window query; xprop sees XWayland only)
focus=(); [[ $mode == x11 || ($mode != headless && $(uname) == Darwin) ]] && focus=(windowed)

# Groups: each has its own launch and profile, so they can run side by side.
g_mcp() {  # first probe: needs a browser without windows (agent-opened window closes)
  if launch "$tmp/mcp" --remote-debugging-port=0; then
    probe home-tab 90 smoke-home-tab.mjs
    probe mcp-phase1 120 smoke-mcp.mjs --phase1; p1=$?
    closed run1
    if [[ $p1 != 0 ]]; then note mcp-phase2 "SKIP (phase 1 failed)"
    elif launch "$tmp/mcp" --remote-debugging-port=0; then
      probe mcp-phase2 60 smoke-mcp.mjs --phase2; probe home-tab-restart 30 smoke-home-tab.mjs --after-restart; closed run2
    else note relaunch FAIL; stop; fi
  else note launch-mcp FAIL; stop; fi
}
g_cdp() {
  if launch "$tmp/cdp" --remote-debugging-port=0; then probe cdp 300 smoke-cdp.mjs; closed cdp
  else note launch-cdp FAIL; stop; fi
}
g_sessions() {
  if launch "$tmp/sessions" --remote-debugging-port=0 ${extra[@]+"${extra[@]}"}; then
    # First, on a fresh browser: attaching to chrome://agents while it loads crashed its page in dev builds (fork 100).
    probe agents-page 120 smoke-agents-page.mjs
    probe session-cdp 120 smoke-session-cdp.mjs
    probe isolation 60 smoke-isolation.mjs
    probe focus 60 smoke-focus.mjs ${focus[@]+"${focus[@]}"}
    [[ $(uname) == Linux ]] && probe sandbox 60 smoke-sandbox.mjs
    [[ $with == *,push,* ]] && probe push 150 smoke-push.mjs
    closed sessions
  else note launch-sessions FAIL; stop; fi
}
g_guards() {  # a short idle timeout (it would close the other probes' sessions)
  if launch "$tmp/guards" --remote-debugging-port=0 --shuttle-session-idle-timeout=8s; then
    probe tab-guards 180 smoke-tab-guards.mjs "--$mode"; closed guards
  else note launch-guards FAIL; stop; fi
}
g_webmcp() {  # ends with Browser.close while event streams are open (closed checks exit 0) and churns 300 MCP clients
  if launch "$tmp/webmcp" --remote-debugging-port=0; then probe webmcp 120 smoke-webmcp.mjs --close; closed webmcp
  else note launch-webmcp FAIL; stop; fi
}
g_page_tools() {  # screenshots on an emulated 2x display (CSS vs device px, large captures, admission limit)
  if launch "$tmp/pagetools" --remote-debugging-port=0 --force-device-scale-factor=2; then
    probe page-tools 180 smoke-page-tools.mjs "--$mode"; closed page-tools
  else note launch-page-tools FAIL; stop; fi
}
g_throwaway() {  # short idle timeout, small cap, seeded profile (legacy persistent tmp- agent, a crashed run's files, links)
  node "$here/smoke-throwaway-seed.mjs" "$tmp/throwaway"
  if launch "$tmp/throwaway" --remote-debugging-port=0 --shuttle-throwaway-idle-timeout=6s \
      --shuttle-max-throwaway-agents=4; then
    probe throwaway 120 smoke-throwaway.mjs "$tmp/throwaway"; closed throwaway
  else note launch-throwaway FAIL; stop; fi
}
g_network() {
  if launch "$tmp/net" --remote-debugging-port=0 --shuttle-listen=0.0.0.0; then
    probe network 60 smoke-network.mjs "$tmp/net"; closed network
  else note launch-network FAIL; stop; fi
}
g_automation() {
  if launch "$tmp/auto" --enable-automation; then probe automation 60 check-automation.mjs "$tmp/auto" "--$mode"; closed automation
  else note launch-auto FAIL; stop; fi
}
groups=(mcp guards webmcp cdp sessions page_tools throwaway)
[[ $with == *,network,* ]] && groups+=(network)
[[ $with == *,automation,* ]] && groups+=(automation)
for g in "${groups[@]}"; do
  while (( $(jobs -rp | wc -l) >= jobs )); do sleep 0.2; done
  # Own log, results and browser per group; TERM ends the browser too.
  ( pid=; log="$tmp/$g.browser.log"; trap 'stop' EXIT; trap 'exit 130' INT TERM
    "g_$g"; printf '%s\n' ${results[@]+"${results[@]}"} > "$tmp/$g.results" ) > "$tmp/$g.out" 2>&1 &
done
wait
for g in "${groups[@]}"; do
  echo "=== group $g"; cat "$tmp/$g.out"
  [[ -s $tmp/$g.results ]] || { note "group-$g" "FAIL (ended early)"; continue; }
  while IFS= read -r line; do
    results+=("$line"); case $line in *" FAIL"*) fail=1 ;; *" SKIP"*) open=1 ;; esac
  done < "$tmp/$g.results"
done
cat "$tmp"/*.browser.log > "$log" 2>/dev/null
n=$(grep -acE "$G" "$log"); if [[ $n == 0 ]]; then note log-fatals PASS; else note log-fatals "FAIL ($n lines)"; fi
grep -aE "$G" "$log" | head -5 | cut -c1-250
echo "== summary ($mode, $exe, $SECONDS s, $jobs at a time)"; printf '  %s\n' "${results[@]}"
(( fail )) && exit 1; (( open )) && exit 3; exit 0
