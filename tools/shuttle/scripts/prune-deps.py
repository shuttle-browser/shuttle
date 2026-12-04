#!/usr/bin/env python3
"""Drop the DEPS entries, hooks and recursedeps that fetch into paths a prune manifest removes.

Usage: scripts/prune-deps.py [--apply] [--deps FILE] prune/<manifest>.txt ...

A `deps` entry goes when its checkout path ('src/<path>') is a manifest `remove` path or lies under one, unless a
`keep` rule covers it, an ancestor or a descendant (a kept part of a checkout keeps the whole entry). A hook goes
when any 'src/<path>' it names lies under a removed path (its download target or the script it runs). Comment lines
directly above a dropped entry go with it. Prints what it would drop; --apply edits DEPS in place (check the diff:
`gclient` must still parse it, e.g. `gclient revinfo --spec` or `gn gen`).
"""

import argparse
import ast
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prune as P  # noqa: E402

DEPS = os.path.join(P.SRC, "DEPS")


def within(path, root):
    return path == root or path.startswith(root + "/")


def under(path, removed, kept=()):
    """True when `path` lies under a removed path and no `keep` rule claims it, an ancestor or a descendant of it
    (a checkout with a kept subdirectory stays: dropping its DEPS entry would drop the kept part on sync)."""
    return (any(within(path, r) for r in removed)
            and not any(within(path, k) or within(k, path) for k in kept))


def src_paths(node):
    """'src/...' strings anywhere inside an AST node, without the 'src/' prefix."""
    return [n.value[4:] for n in ast.walk(node)
            if isinstance(n, ast.Constant) and isinstance(n.value, str) and n.value.startswith("src/")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--apply", action="store_true")
    ap.add_argument("--deps", default=DEPS, help="DEPS file to edit (default: the fork's)")
    ap.add_argument("manifests", nargs="+")
    a = ap.parse_args()
    removed, kept = [], []
    for m in a.manifests:
        try:
            rules = P.load_rules(m)
            removed += rules["remove"]
            kept += rules["keep"]
        except (ValueError, KeyError):
            print(f"skipping {m}: not a prune manifest (e.g. a policy-name list)", file=sys.stderr)

    text = open(a.deps).read()
    lines = text.splitlines(keepends=True)
    tree = ast.parse(text)
    spans = []  # (first line, last line), 1-based inclusive

    for stmt in tree.body:
        if not isinstance(stmt, ast.Assign) or not isinstance(stmt.targets[0], ast.Name):
            continue
        name, value = stmt.targets[0].id, stmt.value
        if name == "deps" and isinstance(value, ast.Dict):
            for key, val in zip(value.keys, value.values):
                if (isinstance(key, ast.Constant) and str(key.value).startswith("src/")
                        and under(key.value[4:], removed, kept)):
                    spans.append((key.lineno, val.end_lineno, f"deps {key.value}"))
        elif name == "hooks" and isinstance(value, ast.List):
            for hook in value.elts:
                hits = [p for p in src_paths(hook) if under(p, removed, kept)]
                if hits:
                    hook_name = next((v.value for k, v in zip(hook.keys, hook.values)
                                      if isinstance(k, ast.Constant) and k.value == "name"), "?")
                    spans.append((hook.lineno, hook.end_lineno, f"hook {hook_name} ({hits[0]})"))
        elif name == "recursedeps" and isinstance(value, ast.List):
            for elt in value.elts:
                if (isinstance(elt, ast.Constant) and str(elt.value).startswith("src/")
                        and under(elt.value[4:], removed, kept)):
                    spans.append((elt.lineno, elt.end_lineno, f"recursedeps {elt.value}"))

    drop = set()
    for first, last, what in spans:
        print(what)
        while first > 1 and re.match(r"\s*#", lines[first - 2]):  # comment block attached above the entry
            first -= 1
        drop.update(range(first, last + 1))
    print(f"{len(spans)} DEPS items to drop", file=sys.stderr)
    if a.apply and drop:
        new = "".join(line for i, line in enumerate(lines, 1) if i not in drop)
        ast.parse(new)  # still valid Python syntax
        open(a.deps, "w").write(new)
        print("DEPS edited", file=sys.stderr)


if __name__ == "__main__":
    main()
