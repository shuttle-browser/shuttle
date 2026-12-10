#!/usr/bin/env bash
# unread-dirs.py: a path .gn sets (script_executable = an untracked CIPD python) protects its tracked ancestors in
# the listing and in --check; out-dir-relative args.gn values count too. A --read-list (a release read set dumped
# on the cloud VM) protects its paths; --dump-read-set round-trips. used_files/grd_refs are stubbed (no siso).
. "$(dirname "$0")/lib.sh"; fake_src
cd "$SHUTTLE_SRC" || exit 1
mkdir -p third_party/cpython3 third_party/live third_party/dead third_party/wrap out/Dev
echo r > third_party/cpython3/README.chromium; echo s > third_party/live/source.cc; echo d > third_party/dead/old.cc
echo w > third_party/wrap/README
printf 'script_executable = "//third_party/cpython3/host/bin/python3"\n' > .gn
printf 'cc_wrapper = "../../third_party/wrap/bin/wrapper"\n' > out/Dev/args.gn
git add -A && git -c user.name=f -c user.email=f@f commit -q -m files
printf 'remove third_party/cpython3\nremove third_party/wrap\nremove third_party/dead\n' > m.txt
run() {  # run unread-dirs.py main() with the build-dependent parts stubbed
  python3 - "$@" <<PY
import importlib.util, sys
sys.path.insert(0, "$SCRIPTS")
import prune as P
P.used_files = lambda out_dir, deps_log=True, targets=("chrome",): {"third_party/live/source.cc"}
P.grd_refs = lambda used: set()
spec = importlib.util.spec_from_file_location("ud", "$SCRIPTS/unread-dirs.py")
ud = importlib.util.module_from_spec(spec); spec.loader.exec_module(ud)
sys.argv = ["unread-dirs.py", "--out-dir", "out/Dev", "--no-official"] + sys.argv[1:]
ud.main()
PY
}
expect 0 run
expect_out "third_party/dead"
[[ $OUT == *third_party/cpython3* || $OUT == *third_party/wrap* ]] && { echo "listing calls a .gn/args.gn tool dir unread:"; echo "$OUT" | sed 's/^/  | /'; failures=$((failures + 1)); }
expect 1 run --check m.txt
expect_out "remove third_party/cpython3"; expect_out "remove third_party/wrap"
[[ $OUT == *"remove third_party/dead"* ]] && { echo "--check flags an unread dir"; failures=$((failures + 1)); }
printf '# release read set\nthird_party/dead/old.cc\n' > rl.txt
expect 0 run --read-list rl.txt
[[ $OUT == *third_party/dead* ]] && { echo "--read-list path still listed unread"; failures=$((failures + 1)); }
expect 0 run --read-list rl.txt --dump-read-set dump.txt
grep -qx third_party/dead/old.cc dump.txt && grep -qx third_party/live/source.cc dump.txt ||
  { echo "--dump-read-set lacks a read path"; failures=$((failures + 1)); }
done_fixture
