#!/usr/bin/env python3
"""Directories the build never reads, and a check of a prune manifest against this machine's build.

Usage:
  scripts/unread-dirs.py [--out-dir DIR] [--no-official] [--min-kb N]   list maximal unread directories
  scripts/unread-dirs.py [--out-dir DIR] [--no-official] --check prune/<manifest>.txt ...

"Read" is prune.py's used set: siso inputs + deps log of DIR (default $SHUTTLE_BUILD_DIR, needs a finished build),
gn files, files referenced by used .grd/.grdp, DEPS hook scripts, and (unless --no-official) a temporary gn gen of
the release config. A directory is listed when no tracked file under it is read and its parent has a read file.

--check prints every `remove` entry of the manifests that contains a read file (exit 1 if any): run it on each
platform before applying a manifest built from another platform's list (the Mac read set lacks Linux-only files).
The used set is per machine and config: Linux runs it on its own out/Dev with --no-official.
"""

import argparse
import os
import shutil
import subprocess
import sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prune as P  # noqa: E402


def used_set(out_dir, official):
    used = P.used_files(out_dir)
    if official:
        tmp = "out/PruneCheck"
        try:
            P.run("gn", "gen", tmp, "--args=" + P.official_args())
            used |= P.used_files(tmp, deps_log=False)
        finally:
            shutil.rmtree(os.path.join(P.SRC, tmp), ignore_errors=True)
    return used | P.grd_refs(used)


def tracked():
    """{path: size} of the blobs at HEAD."""
    out = subprocess.run(["git", "-C", P.SRC, "ls-tree", "-r", "-l", "-z", "HEAD"], capture_output=True,
                         check=True).stdout
    files = {}
    for entry in out.split(b"\0"):
        if entry:
            meta, path = entry.split(b"\t", 1)
            _, kind, _, size = meta.split()
            if kind == b"blob":
                files[path.decode("utf-8", "surrogateescape")] = int(size)
    return files


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", default=P.BUILD_DIR)
    ap.add_argument("--no-official", action="store_true", help="skip the temporary release-config gn gen")
    ap.add_argument("--min-kb", type=int, default=0)
    ap.add_argument("--check", nargs="+", metavar="MANIFEST")
    a = ap.parse_args()

    print(f"collecting used files: {a.out_dir}{'' if a.no_official else ' + release config'} ...", file=sys.stderr)
    used = used_set(a.out_dir, not a.no_official)

    if a.check:
        bad = 0
        for manifest in a.check:
            for rule in P.load_rules(manifest)["remove"]:
                hits = sorted(u for u in used if u == rule or u.startswith(rule + "/"))
                if hits:
                    bad += 1
                    print(f"{manifest}: remove {rule}: {len(hits)} read, e.g. {', '.join(hits[:3])}")
        print(f"{bad} remove entries contain files this build reads", file=sys.stderr)
        sys.exit(1 if bad else 0)

    size, read = Counter(), Counter()
    for path, n in tracked().items():
        parts = path.split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i])
            size[d] += n
            read[d] += path in used
    dirs = [d for d in size if not read[d] and ("/" not in d or read[d.rsplit("/", 1)[0]])]
    dirs = sorted((d for d in dirs if size[d] >= a.min_kb * 1024), key=lambda d: -size[d])
    for d in dirs:
        print(f"{size[d] / 1e6:9.2f} MB  {d}")
    print(f"{len(dirs)} unread directories, {sum(size[d] for d in dirs) / 1e6:.0f} MB", file=sys.stderr)


if __name__ == "__main__":
    main()
