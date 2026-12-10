#!/usr/bin/env python3
"""Find deleted non-code files that kept files still name: readers a build's read set misses.

Grit `flattenhtml` inlines the CSS/images/sounds a .grd/.grdp structure references, rollup follows bare imports,
ts html templates, DIR_METADATA mixins (the gclient hook `generate_location_tags.py`) and tools/shuttle scripts all
read files without declaring them, so a read-set prune can delete them (TOOLING gotcha "Read sets miss undeclared
inputs"). This resolves relative references (imports, grd file=, url(), src=/href=) and greps every kept .grd/.grdp/.html/.css/.js/.ts/.mjs, DIR_METADATA and tools/shuttle script for the
basename of each deleted non-code file (dir/basename when the basename is short, not unique or a kept file's), and lists fork-added
files (not on branch `chromium`) that were deleted. Restore the hits with `git checkout <base> -- <path>`, drop their
manifest lines, and rerun until it prints nothing (a restored CSS file references more images).

Usage: scripts/sweep-undeclared.py --base REV [--exclude REGEX]   (deleted = gone from the working tree since REV)
       scripts/sweep-undeclared.py --deleted FILE [--exclude REGEX] (one source-relative path per line)
--exclude drops reported paths matching REGEX (reviewed false hits: comments, other platforms, gen outputs).
Exit: 0 = no hits, 1 = hits listed (deleted <- first referencing file), 2 = usage/git error.
"""
import argparse, collections, os, re, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shuttle_paths import SRC  # noqa: E402

CODE = ("cc", "h", "mm", "c", "cpp", "cxx", "hpp", "hh", "inc", "S", "asm", "py", "java", "md", "gn", "gni",
        "sha1", "flags", "rs", "proto", "mojom")
READERS = ["*.grd", "*.grdp", "*.html", "*.css", "*.js", "*.ts", "*.mjs", "*DIR_METADATA", "tools/shuttle/**",
           ":!tools/shuttle/prune/**", ":!tools/shuttle/docs/**", ":!tools/shuttle/fixtures/**"]


def git(*a, check=True):
    r = subprocess.run(["git", *a], cwd=SRC, capture_output=True, text=True)
    if check and r.returncode:
        print(f"sweep-undeclared: git {' '.join(a)}: {r.stderr.strip()}", file=sys.stderr)
        sys.exit(2)
    return r


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--base", help="revision the deletions are measured against")
    src.add_argument("--deleted", help="file listing deleted paths")
    ap.add_argument("--exclude", help="regex of reported paths to ignore")
    a = ap.parse_args()
    if a.base:
        listed = git("diff", "--name-only", "--no-renames", "--diff-filter=D", a.base).stdout.split("\n")
    else:
        listed = open(a.deleted).read().split("\n")
    deleted = [p for p in dict.fromkeys(listed) if p and not os.path.lexists(os.path.join(SRC, p))]
    exclude = re.compile(a.exclude) if a.exclude else None

    hits = {}
    upstream = git("rev-parse", "--verify", "-q", "chromium", check=False).returncode == 0
    if upstream:
        for p in deleted:
            if git("cat-file", "-e", f"chromium:{p}", check=False).returncode:
                hits[p] = "(fork-added file)"
    noncode = [p for p in deleted if "." not in os.path.basename(p) or p.rsplit(".", 1)[-1] not in CODE]
    count = collections.Counter(os.path.basename(p) for p in noncode)
    gone = set(deleted)
    kept = {os.path.basename(f) for f in git("ls-files").stdout.split("\n") if f not in gone}  # DIR_METADATA, ...
    keys = collections.defaultdict(list)
    for p in noncode:
        b = os.path.basename(p)
        unique = count[b] == 1 and len(b) > 8 and b not in kept
        keys[b if unique else "/".join(p.split("/")[-2:])].append(p)
    if keys:
        r = subprocess.run(["git", "grep", "-n", "-F", "-o", "-f", "-", "--", *READERS], cwd=SRC,
                           input="\n".join(keys) + "\n", capture_output=True, text=True)
        if r.returncode > 1:
            print(f"sweep-undeclared: git grep: {r.stderr.strip()}", file=sys.stderr)
            sys.exit(2)
        for line in r.stdout.split("\n"):
            parts = line.split(":", 2)
            if len(parts) == 3:
                for p in keys.get(parts[2], ()):
                    hits.setdefault(p, parts[0])
    # Relative references resolved against the referencing file (`import ... from './ssl.js'`, grd `file="..."`,
    # css `url(...)`, html `src=`/`href=`): short basenames the grep above keys as dir/basename.
    want = set(noncode)
    if want:
        refs = re.compile(r"""(?:file=|from\s+|import\s*\(?\s*|url\(\s*|(?:href|src)=)['"]?([^'"\s)>]+)""")
        for f in git("ls-files", "--", "*.grd", "*.grdp", "*.html", "*.css", "*.js", "*.ts", "*.mjs").stdout.split("\n"):
            try:
                text = open(os.path.join(SRC, f), encoding="utf-8", errors="ignore").read()
            except OSError:
                continue
            d = os.path.dirname(f)
            for ref in refs.findall(text):
                if ref.startswith((".", "/")) or f.endswith((".grd", ".grdp")):
                    if "$" not in ref and "//" not in ref and ":" not in ref:
                        q = os.path.normpath(os.path.join(d, ref.split("?")[0].split("#")[0]))
                        if q in want:
                            hits.setdefault(q, f)
    shown = {p: f for p, f in hits.items() if not (exclude and exclude.search(p))}
    for p in sorted(shown):
        print(f"{p} <- {shown[p]}")
    print(f"{len(deleted)} deleted, {len(noncode)} non-code checked, {len(shown)} hits"
          + (f" ({len(hits) - len(shown)} excluded)" if len(hits) != len(shown) else ""), file=sys.stderr)
    sys.exit(1 if shown else 0)


if __name__ == "__main__":
    main()
