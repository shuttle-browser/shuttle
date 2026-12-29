#!/usr/bin/env bash
# smoke-all.sh: the owned smoke run. Launches <binary> with its own temp profile (--remote-debugging-port=0, port read
# from DevToolsActivePort), runs the probes, closes the browser itself (Browser.close, bounded wait, kill -9 only of
# the PID it started), checks the exit status and the log for fatals, removes its temp dir, prints PASS/FAIL/SKIP.
# Usage: scripts/smoke-all.sh <binary|Shuttle.app> [--with network] [--mode headless|x11|wayland]
#   Groups of probes, each with its own browser and profile; headless runs SHUTTLE_SMOKE_JOBS (4) of them at a time:
#   agents (storage, sessions, page tools; again after a restart), guards (what a session can't reach, what ends with
#   it), browser (pages, home tab, chrome://agents, focus, Linux sandbox), webmcp. Opt-in: network (LAN, access token).
#   x11/wayland use the WSLg defaults (DISPLAY=:0, /mnt/wslg/runtime-dir) unless set. Run it under nice -n 19 on a
#   shared machine. Env: SHUTTLE_SMOKE_READY_S (startup deadline, default 30).
#   A new check has to earn its place: only for a failure that would really hurt and that nothing else shows.
# Exit: 0 all passed, 1 a FAIL, 2 usage, 3 no FAIL but something skipped (open, not green).
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd -P)"
G='FATAL|Check failed|DUMP_WILL_BE|Trying to access an unregistered pref|Trying to register KeyedService Factory|DanglingRawPtrDetected'
usage() { echo "usage: smoke-all.sh <binary|Shuttle.app> [--with network] [--mode headless|x11|wayland]" >&2; exit 2; }
[[ $# -ge 1 ]] || usage
bin=${1%/}; shift; mode=headless; with=,
while [[ $# -gt 0 ]]; do
  [[ $# -ge 2 ]] || usage
  case $1 in --with) with=",$2," ;; --mode) mode=$2 ;; *) usage ;; esac
  shift 2
done
[[ $mode =~ ^(headless|x11|wayland)$ ]] || usage
for w in ${with//,/ }; do [[ $w =~ ^(network)$ ]] || usage; done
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
  # Without the code-sign clone: macOS can start a dev build under another run's clone, which lacks its dylibs.
  [[ $(uname) == Darwin ]] && a+=(--use-mock-keychain --disable-features=MacAppCodeSignClone)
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

# windowed focus check: macOS windowed and X11 only (Wayland has no foreign-window query; xprop sees XWayland only)
focus=(); [[ $mode == x11 || ($mode != headless && $(uname) == Darwin) ]] && focus=(windowed)

# Groups: each has its own launch and profile, so they can run side by side.
g_agents() {  # 2x display: screenshots must come in CSS px; then a restart on the same profile
  if launch "$tmp/agents" --remote-debugging-port=0 --force-device-scale-factor=2; then
    probe agents 90 smoke-agents.mjs; closed agents
    if launch "$tmp/agents" --remote-debugging-port=0; then probe agents-restart 40 smoke-agents.mjs --after-restart; closed agents-restart
    else note relaunch FAIL; stop; fi
  else note launch-agents FAIL; stop; fi
}
g_guards() {  # a short idle timeout (it would close the other probes' sessions)
  if launch "$tmp/guards" --remote-debugging-port=0 --shuttle-session-idle-timeout=3s; then
    probe guards 90 smoke-guards.mjs "$tmp/guards"; closed guards
  else note launch-guards FAIL; stop; fi
}
g_browser() {
  if launch "$tmp/browser" --remote-debugging-port=0 --enable-automation; then
    probe browser 90 smoke-browser.mjs ${focus[@]+"${focus[@]}"}; closed browser
  else note launch-browser FAIL; stop; fi
}
g_webmcp() {
  if launch "$tmp/webmcp" --remote-debugging-port=0; then probe webmcp 60 smoke-webmcp.mjs; closed webmcp
  else note launch-webmcp FAIL; stop; fi
}
g_network() {
  if launch "$tmp/net" --remote-debugging-port=0 --shuttle-listen=0.0.0.0; then
    probe network 40 smoke-network.mjs "$tmp/net"; closed network
  else note launch-network FAIL; stop; fi
}
groups=(agents guards browser webmcp)
[[ $with == *,network,* ]] && groups+=(network)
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
