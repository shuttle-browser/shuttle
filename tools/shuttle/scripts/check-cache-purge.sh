#!/bin/bash
# check-cache-purge.sh: fork 88 check. A deleted agent's cache dir in the separate cache tree
# (chrome::GetUserCacheDirectory: ~/Library/Caches on macOS, $XDG_CACHE_HOME or ~/.cache on Linux) is purged, the
# startup sweep removes caches of agents that no longer exist, and the guards hold (owner marker, shared tree,
# non-cache content, non-canonical names, unrelated trash, links, a FIFO marker). The profile must live under the
# platform's app-data dir, or the caches stay inside the profile and nothing here is exercised; smoke-all's temp
# profiles can't cover it. Manual helper (not in smoke-all): own headless launch, local page only, removes its
# profile and cache tree. Exit 0 all passed, 1 a FAIL.
# Usage: scripts/check-cache-purge.sh <binary|Shuttle.app>
set -u
. "$(dirname "$0")/lib/paths.sh"
[[ $# -eq 1 ]] || { echo "usage: check-cache-purge.sh <binary|Shuttle.app>" >&2; exit 2; }
APP=${1%/}
[[ -d $APP && $APP == *.app ]] && APP="$APP/Contents/MacOS/$(defaults read "$PWD/$APP/Contents/Info" CFBundleExecutable 2>/dev/null || echo Shuttle)"
[[ -x $APP ]] || { echo "not executable: $APP" >&2; exit 2; }
CALL="node $(dirname "$0")/mcp-call.mjs"
NAME=ShuttleCachePurgeCheck
if [[ $(uname) == Darwin ]]; then
  PROF="$HOME/Library/Application Support/$NAME"; CROOT="$HOME/Library/Caches/$NAME"
else
  PROF="${XDG_CONFIG_HOME:-$HOME/.config}/$NAME"; CROOT="${XDG_CACHE_HOME:-$HOME/.cache}/$NAME"
fi
CACHE="$CROOT/Default/Storage/ext"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/cache-purge.XXXXXX") || exit 1
LOG="$TMP/browser.log"
# A local page with a cacheable script (HTTP cache + code cache entries).
node -e '
  const big = "/*" + "x".repeat(4096) + "*/ function f(){return 1}; f();";
  require("http").createServer((q, r) => {
    r.setHeader("Cache-Control", "max-age=3600");
    if (q.url.startsWith("/s.js")) { r.setHeader("Content-Type", "text/javascript"); r.end(big); }
    else { r.setHeader("Content-Type", "text/html"); r.end("<title>c</title><script src=/s.js></script>"); }
  }).listen(0, "127.0.0.1", function () { require("fs").writeFileSync(process.argv[1], String(this.address().port)); });
' "$TMP/port" & SRV=$!
for _ in $(seq 20); do [[ -s $TMP/port ]] && break; sleep 0.2; done
PAGE="http://127.0.0.1:$(cat "$TMP/port")/"
trap 'kill "$SRV" 2>/dev/null; [[ -n ${PID:-} ]] && kill -9 "$PID" 2>/dev/null; rm -rf "$PROF" "$CROOT" "$TMP"' EXIT
launch() {
  rm -f "$PROF/DevToolsActivePort"
  local a=(--headless --user-data-dir="$PROF" --no-first-run --no-default-browser-check --remote-debugging-port=0)
  [[ $(uname) == Darwin ]] && a+=(--use-mock-keychain)
  "$APP" "${a[@]}" about:blank >>"$LOG" 2>&1 &
  PID=$!
  for _ in $(seq 60); do
    PORT=$(head -1 "$PROF/DevToolsActivePort" 2>/dev/null)
    [[ $PORT =~ ^[0-9]+$ ]] && curl -fsS -m 2 "http://127.0.0.1:$PORT/json/version" >/dev/null 2>&1 && return 0
    sleep 0.5
  done
  echo "browser not ready"; exit 1
}
stop() { kill "$PID"; for _ in $(seq 60); do kill -0 "$PID" 2>/dev/null || { PID=; return 0; }; sleep 0.5; done; kill -9 "$PID"; PID=; }
mcp() { $CALL "$PORT" "$@"; }
create() {  # retries while the startup cleanup runs
  local out
  for _ in $(seq 20); do out=$(mcp create-agent "{\"id\":\"$1\"}" 2>&1) && return 0
    [[ $out == *"starting up"* ]] || { echo "$out"; return 1; }; sleep 0.5; done; return 1
}
browse() {  # browse <agent>: load the cacheable page in an agent tab, leave the session open
  local s sid
  s=$(mcp open-session "{\"agent\":\"$1\"}") || return 1
  sid=$(node -pe 'JSON.parse(process.argv[1]).sessionId' "$s")
  mcp allocate-tab "{\"sessionId\":\"$sid\",\"url\":\"$PAGE\"}" >/dev/null || return 1
  sleep 3; echo "$sid"
}

rm -rf "$PROF" "$CROOT"
pass=0; fail=0
check() { if eval "$2"; then echo "ok   $1"; pass=$((pass+1)); else echo "FAIL $1"; fail=$((fail+1)); fi; }
launch
sleep 1
check "fresh cache home: marker claimed before any agent browses" '[[ $(cat "$CACHE/.shuttle-profile" 2>/dev/null) == "$PROF/Default" ]]'
create cache-a && create cache-b && create cache-c || { echo "create failed"; stop; exit 1; }
SA=$(browse cache-a); browse cache-b >/dev/null; browse cache-c >/dev/null
check "cache dirs written under ~/Library/Caches" '[[ -d $CACHE/shuttle-cache-a/def/Cache && -d $CACHE/shuttle-cache-b/def/Cache && -d $CACHE/shuttle-cache-c/def/Cache ]]'
du -sh "$CACHE"/* 2>/dev/null
# a: deleted after its session closed; b: deleted while its tab is still open (partition loaded).
mcp close-session "{\"sessionId\":\"$SA\"}" >/dev/null
mcp delete-agent '{"id":"cache-a"}' >/dev/null
mcp delete-agent '{"id":"cache-b"}' >/dev/null
sleep 2
check "deleted agent a: cache dir gone" '[[ ! -e $CACHE/shuttle-cache-a ]]'
echo "     (b after delete while loaded: $(ls "$CACHE" | tr '\n' ' '))"
check "live agent c: cache dir kept" '[[ -d $CACHE/shuttle-cache-c/def/Cache ]]'
stop
# Leftovers from older versions / crashes: an orphan with files, and a link that must not be followed.
mkdir -p "$CACHE/shuttle-ghost/def/Cache/Cache_Data" $TMP/outside
echo x >"$CACHE/shuttle-ghost/def/Cache/Cache_Data/f"; echo keep >$TMP/outside/keep
ln -s $TMP/outside "$CACHE/shuttle-linked"
launch
create cache-d || echo "create after restart failed"
sleep 2
check "startup sweep: orphan ghost gone" '[[ ! -e $CACHE/shuttle-ghost ]]'
check "startup sweep: deleted-while-loaded b gone" '[[ ! -e $CACHE/shuttle-cache-b ]]'
check "startup sweep: link removed, target kept" '[[ ! -L $CACHE/shuttle-linked && -f $TMP/outside/keep ]]'
check "startup sweep: live agent c kept" '[[ -d $CACHE/shuttle-cache-c/def/Cache ]]'
check "create-agent works after the sweep" 'mcp list-agents "{}" | grep -q cache-d'
check "owner marker names this profile" '[[ $(cat "$CACHE/.shuttle-profile") == "$PROF/Default" ]]'
sleep 2
check "trash emptied" '! ls -a "$CACHE" | grep -q "^\.trash-"'
# Same-id re-create while the delete is still running: refused (retryable) or created after; never lost.
browse cache-d >/dev/null
mcp delete-agent '{"id":"cache-d"}' >/dev/null & DEL=$!
r=$(mcp create-agent '{"id":"cache-d"}' 2>&1); wait $DEL
echo "     (create during delete: $(echo "$r" | head -c 90))"
check "create during delete: refused as still deleting, or created" '[[ $r == *"still being deleted"* || $r == *"cache-d"* ]]'
stop
# Guards: a dir with non-cache content, a non-canonical name, a tree owned by another profile.
mkdir -p "$CACHE/shuttle-nocache/def/Cookies" "$CACHE/shuttle-Upper/def/Cache"
launch; sleep 3
check "dir holding non-cache content kept" '[[ -d $CACHE/shuttle-nocache/def/Cookies ]]'
check "non-canonical name kept" '[[ -d $CACHE/shuttle-Upper ]]'
stop
# Unrelated trash-like entries and a regular file named like a partition survive; a genuine trash dir goes.
mkdir -p "$CACHE/.trash-backup" "$CACHE/.shuttle-trash-zzzz" "$CACHE/.shuttle-trash-0123456789abcdef/def/Cache"
echo x >"$CACHE/.trash-notes"; echo x >"$CACHE/shuttle-plainfile"
launch; sleep 3
check "unrelated .trash-* entries survive" '[[ -d $CACHE/.trash-backup && -f $CACHE/.trash-notes && -d $CACHE/.shuttle-trash-zzzz ]]'
check "genuine interrupted trash emptied" '[[ ! -e $CACHE/.shuttle-trash-0123456789abcdef ]]'
check "regular file named shuttle-* kept" '[[ -f $CACHE/shuttle-plainfile ]]'
stop
# Shared tree: a profile finding another's marker marks it shared; then neither cleans it.
printf '%s' "/some/other/profile" >"$CACHE/.shuttle-profile"
mkdir -p "$CACHE/shuttle-ghost2/def/Cache"
launch; sleep 3
check "another profile's tree left alone" '[[ -d $CACHE/shuttle-ghost2/def/Cache ]]'
check "tree marked shared" '[[ -e $CACHE/.shuttle-shared ]]'
stop
printf '%s' "$PROF/Default" >"$CACHE/.shuttle-profile"
launch; sleep 3
check "owner no longer sweeps a shared tree" '[[ -d $CACHE/shuttle-ghost2/def/Cache ]]'
stop
# A FIFO marker must not block startup, agent creation or quit.
rm -f "$CACHE/.shuttle-shared" "$CACHE/.shuttle-profile"; mkfifo "$CACHE/.shuttle-profile"
launch
check "FIFO marker: create-agent still works" 'create cache-f'
# shellcheck disable=SC2034  # read inside the check string below
t0=$SECONDS; stop
check "FIFO marker: quit within 20 s" '(( SECONDS - t0 < 20 ))'
check "FIFO marker: tree left alone" '[[ -d $CACHE/shuttle-ghost2/def/Cache ]]'
grep -c "FATAL\|Check failed" "$LOG" | sed 's/^/fatals in log: /'
echo "$pass passed, $fail failed"
(( fail == 0 ))
