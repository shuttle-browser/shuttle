#!/usr/bin/env bash
# sweep-undeclared.py: hits = a deleted CSS a kept .grd names, a short non-unique basename (matched as dir/basename),
# a short name a relative import resolves to (./ssl.js), a deleted fork-added file; not hits = deleted C++ and names
# only a prune manifest mentions; --exclude filters; exit 0 once nothing is left.
. "$(dirname "$0")/lib.sh"; fake_src
cd "$SHUTTLE_SRC" || exit 1
c() { git -c user.name=f -c user.email=f@f commit -q -m "$1"; }
mkdir -p ui/res a/b x/y tools/shuttle/prune src
echo 'body{}' > ui/res/style_main.css; echo p > a/b/icon.png; echo p > x/y/icon.png; echo 'int x;' > src/dead.cc
echo 'old' > ui/res/unnamed_resource.json; echo 'export const s = 1;' > ui/res/ssl.js
echo "import {s} from './ssl.js';" > ui/res/main.js
printf '<grit><include file="style_main.css"/><include file="../../a/b/icon.png"/></grit>\n' > ui/res/app.grd
printf 'remove ui/res/unnamed_resource.json\n' > tools/shuttle/prune/m.txt
git add -A && c upstream && git branch -f chromium
echo fork > ui/res/fork_added.txt && git add -A && c fork
git rm -q ui/res/ssl.js ui/res/style_main.css a/b/icon.png x/y/icon.png src/dead.cc ui/res/unnamed_resource.json ui/res/fork_added.txt
expect 1 python3 "$SCRIPTS/sweep-undeclared.py" --base HEAD
expect_out "ui/res/style_main.css <- ui/res/app.grd"
expect_out "a/b/icon.png <- ui/res/app.grd"
expect_out "ui/res/fork_added.txt <- (fork-added file)"
expect_out "ui/res/ssl.js <- ui/res/main.js"
for p in x/y/icon.png src/dead.cc unnamed_resource.json; do
  [[ $OUT == *"$p <-"* ]] && { echo "false hit $p:"; echo "$OUT" | sed 's/^/  | /'; failures=$((failures + 1)); }
done
expect 0 python3 "$SCRIPTS/sweep-undeclared.py" --base HEAD --exclude '^(ui/res|a/b)/'
printf 'ui/res/style_main.css\n' > "$FIXTURE_TMP/deleted.txt" && expect 1 python3 "$SCRIPTS/sweep-undeclared.py" --deleted "$FIXTURE_TMP/deleted.txt"
expect_out "ui/res/style_main.css <- ui/res/app.grd"; rm -f "$FIXTURE_TMP/deleted.txt"
expect 2 python3 "$SCRIPTS/sweep-undeclared.py" --base no-such-rev
done_fixture
