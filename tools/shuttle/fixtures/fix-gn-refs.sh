#!/usr/bin/env bash
# fix-gn-refs.py on a file-level prune (fork 84 bugs): a dir string into a dir that only lost a file stays; a label
# into a dir whose BUILD.gn was deleted goes even when a README remains, a bare dir string there stays; a wrapped
# `x =` continuation is reported, not deleted; `x -= [ "dead" ]` goes.
. "$(dirname "$0")/lib.sh"; fake_src
cd "$SHUTTLE_SRC" || exit 1
mkdir -p lib/src gone app hdrs
echo a > lib/src/keep.h; echo b > lib/src/dead.h; echo r > gone/README; echo 'group("gone") {}' > gone/BUILD.gn
echo p > app/pch.h
echo h > hdrs/keep.h; echo 'group("hdrs") {}' > hdrs/BUILD.gn
cat > app/BUILD.gn <<'EOF'
source_set("app") {
  include_dirs = [ "//lib/src" ]
  include_dirs += [ "//hdrs" ]
  deps = [
    "//gone:gone",
  ]
  sources = [ "//lib/src/keep.h" ]
  sources -= [ "//lib/src/dead.h" ]
  precompiled_source =
      "//app/pch.h"
}
EOF
git add -A && git -c user.name=f -c user.email=f@f commit -q -m files
git rm -q lib/src/dead.h gone/BUILD.gn app/pch.h hdrs/BUILD.gn
expect 1 python3 "$SCRIPTS/fix-gn-refs.py" --apply
expect_out "FIX app/BUILD.gn"  # the wrapped continuation is left for a manual fix
grep -q '"//lib/src"' app/BUILD.gn || { echo "dropped the include dir of a dir that still has files"; failures=$((failures + 1)); }
grep -q '"//hdrs"' app/BUILD.gn || { echo "dropped an include dir whose BUILD.gn went but headers stay"; failures=$((failures + 1)); }
grep -q '"//gone:gone"' app/BUILD.gn && { echo "kept a label into a dir whose BUILD.gn was deleted"; failures=$((failures + 1)); }
grep -q 'dead.h' app/BUILD.gn && { echo "kept sources -= of a deleted file"; failures=$((failures + 1)); }
grep -q '"//app/pch.h"' app/BUILD.gn || { echo "deleted the continuation of a wrapped assignment"; failures=$((failures + 1)); }
done_fixture
