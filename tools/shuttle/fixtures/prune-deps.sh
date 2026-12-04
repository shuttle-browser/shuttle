#!/usr/bin/env bash
# prune-deps.py: drops DEPS entries/hooks/recursedeps under `remove` paths, but never one a `keep` rule covers
# (the entry itself, an ancestor or a kept subdirectory of its checkout); non-manifest lists are skipped.
. "$(dirname "$0")/lib.sh"
fake_src
cat > DEPS <<'DEPS_EOF'
deps = {
  # gone with its directory
  'src/third_party/gone/src': 'https://example.invalid/gone.git@1',
  'src/third_party/example/kept': 'https://example.invalid/kept.git@1',
  'src/third_party/example/other': 'https://example.invalid/other.git@1',
  'src/third_party/stays/src': 'https://example.invalid/stays.git@1',
}
hooks = [
  {
    'name': 'gone_data',
    'action': ['python3', 'src/third_party/gone/fetch.py'],
  },
  {
    'name': 'stays_data',
    'action': ['python3', 'src/third_party/stays/fetch.py'],
  },
]
recursedeps = [
  'src/third_party/gone/src',
  'src/third_party/stays/src',
]
DEPS_EOF
printf 'remove third_party/gone\nremove third_party/example\nkeep third_party/example/kept\n' > m.txt
printf 'SomePolicyName\nOtherPolicy\n' > policies.txt
expect 0 python3 "$SCRIPTS/prune-deps.py" --apply --deps DEPS m.txt policies.txt
expect_out "skipping policies.txt"
for gone in "third_party/gone/src'" "gone_data" "third_party/example/other" "# gone with its directory"; do
  grep -q "$gone" DEPS && { echo "still in DEPS: $gone"; failures=$((failures + 1)); }
done
for kept in "third_party/example/kept" "third_party/stays/src" "stays_data"; do
  grep -q "$kept" DEPS || { echo "dropped from DEPS: $kept"; failures=$((failures + 1)); }
done
python3 -c "import ast,sys; ast.parse(open('DEPS').read())" || { echo "DEPS no longer parses"; failures=$((failures + 1)); }
done_fixture
