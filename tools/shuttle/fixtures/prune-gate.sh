#!/usr/bin/env bash
# prune.py --apply: refuses used-set rules (Mac-derived "unused", F4) and a dirty tree, before touching anything.
# A gitlink (DEPS checkout) under a removed dir stays with its .git; a non-ASCII file name is removed (fork 86).
. "$(dirname "$0")/lib.sh"; fake_src
cd "$SHUTTLE_SRC" || exit 1
mkdir -p old && echo x > old/a.cc && echo y > keep.cc && git add -A && git -c user.name=f -c user.email=f@f commit -q -m files
printf 'dir old\n' > used-set.txt; printf 'remove old\n' > remove-only.txt
expect 1 python3 "$SCRIPTS/prune.py" --apply "$PWD/used-set.txt"; expect_out "refusing --apply"
[[ -f old/a.cc ]] || { echo "old/a.cc deleted despite the refusal"; failures=$((failures + 1)); }
echo z >> keep.cc
expect 1 python3 "$SCRIPTS/prune.py" --apply "$PWD/remove-only.txt"; expect_out "uncommitted changes"
git checkout -q keep.cc
expect 0 python3 "$SCRIPTS/prune.py" --apply "$PWD/remove-only.txt"
[[ ! -e old/a.cc && -f keep.cc ]] || { echo "remove-only manifest didn't apply as expected"; failures=$((failures + 1)); }
mkdir -p deps/sub && git -C deps/sub init -q && git -C deps/sub -c user.name=f -c user.email=f@f commit -q --allow-empty -m s
echo b > deps/BUILD.gn; echo u > "deps/f-ABC~‾¥≈¤.txt"
git add deps/BUILD.gn "deps/f-ABC~‾¥≈¤.txt" && git update-index --add --cacheinfo "160000,$(git -C deps/sub rev-parse HEAD),deps/sub"
git -c user.name=f -c user.email=f@f commit -q -m deps; printf 'remove deps\n' > deps.txt
expect 0 python3 "$SCRIPTS/prune.py" --apply "$PWD/deps.txt"; expect_out "deps/sub is a gitlink"
[[ -d deps/sub/.git && $(git ls-files -s deps/sub | cut -c1-6) == 160000 ]] || { echo "gitlink deps/sub removed or its .git absorbed"; failures=$((failures + 1)); }
[[ -z $(git ls-files deps/BUILD.gn "deps/f-ABC~‾¥≈¤.txt") ]] || { echo "deps files not removed (non-ASCII name?)"; failures=$((failures + 1)); }
done_fixture
