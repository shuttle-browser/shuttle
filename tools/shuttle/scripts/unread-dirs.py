#!/usr/bin/env python3
"""Directories the build never reads, and a check of a prune manifest against this machine's build.

Usage:
  scripts/unread-dirs.py [--out-dir DIR] [--no-official] [--min-kb N]   list maximal unread directories
  scripts/unread-dirs.py [--out-dir DIR] [--no-official] --check prune/<manifest>.txt ...

"Read" is prune.py's used set: siso inputs + deps log of DIR (default $SHUTTLE_BUILD_DIR, needs a finished build),
gn files, files referenced by used .grd/.grdp, DEPS hook scripts, and (unless --no-official) a temporary gn gen of
the release config. A directory is listed when no tracked file under it is read and its parent has a read file.

Paths set as string values in .gn / args.gn count as read too (script_executable = the hermetic python: a tool every
step runs, not a build input). --check prints every `remove` entry of the manifests that contains a read file
(exit 1 if any): run it on each platform before applying a manifest built from another platform's list (the Mac read
set lacks Linux-only files).
--files cc,h,mm lists single unread files of those types whose directory has read files (dirs mode covers whole
unread directories): code under build flags that are off (print preview, media remoting, ...) or other platforms.
The used set is per machine and config: Linux runs it on its own out/Dev with --no-official.
The release pass is a gn gen without a deps log (headers only an official build includes look unread), so dump the
read set of a finished release build on the cloud VM and pass it in:
  VM:  scripts/unread-dirs.py --out-dir out/Release --no-official --targets chrome,chrome/installer/mac \
         --dump-read-set /tmp/read-mac-release.txt   (out/LinuxRelease: --targets chrome)
  Mac: scripts/unread-dirs.py --files ... --read-list read-mac-release.txt --read-list read-linux-release.txt
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prune as P  # noqa: E402


def gn_paths(out_dir):
    """Source paths set as string values in .gn and <out_dir>/args.gn ("//x" or out-dir-relative "../../x"):
    tools every build step runs (script_executable = the hermetic python), which siso inputs and the deps log miss."""
    paths = set()
    for f in (os.path.join(P.SRC, ".gn"), os.path.join(P.SRC, out_dir, "args.gn")):
        if not os.path.exists(f):
            continue
        for value in re.findall(r'^\s*\w+\s*=\s*"([^"$]+)"', open(f).read(), re.M):
            if value.startswith("//"):
                paths.add(os.path.normpath(value[2:]))
            elif value.startswith("."):  # relative to the out dir (args.gn) or the source root (.gn)
                base = out_dir if f.endswith("args.gn") else ""
                path = os.path.normpath(os.path.join(base, value))
                if not path.startswith(".."):
                    paths.add(path)
    return paths


def used_set(out_dir, official, targets=("chrome",), read_lists=()):
    used = P.used_files(out_dir, targets=targets) | gn_paths(out_dir)
    for rl in read_lists:  # read sets dumped on another host (--dump-read-set), e.g. the cloud VM's release builds
        used |= {os.path.normpath(l.strip()) for l in open(rl) if l.strip() and not l.startswith("#")}
    if official:
        out_root = os.path.join(P.SRC, "out")
        os.makedirs(out_root, exist_ok=True)
        tmp_abs = tempfile.mkdtemp(prefix="PruneCheck-", dir=out_root)  # owned by this run only
        tmp = os.path.relpath(tmp_abs, P.SRC)
        try:
            P.run("gn", "gen", tmp, "--args=" + P.official_args())
            used |= P.used_files(tmp, deps_log=False, targets=P.RELEASE_TARGETS)
        finally:
            shutil.rmtree(tmp_abs, ignore_errors=True)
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
    ap.add_argument("--files", metavar="EXTS",
                    help="list unread tracked files with these extensions (e.g. cc,h,mm) inside read directories")
    ap.add_argument("--targets", default="chrome",
                    help="comma-separated targets whose inputs count as read in --out-dir (a Mac release out dir: "
                         "chrome,chrome/installer/mac, as the cloud VM builds it)")
    ap.add_argument("--read-list", action="append", default=[], metavar="FILE",
                    help="also count these source-relative paths as read (one per line; from --dump-read-set)")
    ap.add_argument("--dump-read-set", metavar="FILE",
                    help="write the read set (sorted, source-relative) to FILE and exit")
    a = ap.parse_args()

    print(f"collecting used files: {a.out_dir}{'' if a.no_official else ' + release config'} ...", file=sys.stderr)
    used = used_set(a.out_dir, not a.no_official, tuple(a.targets.split(",")), a.read_list)
    if a.dump_read_set:
        paths = sorted(u for u in used if not u.startswith(("..", "/", "out/")))  # source files only
        with open(a.dump_read_set, "w") as f:
            f.write("".join(u + "\n" for u in paths))
        print(f"{len(paths)} read source paths -> {a.dump_read_set}", file=sys.stderr)
        return

    if a.check:
        bad = 0
        under = {}  # path or ancestor dir -> read files under it (file-level manifests have thousands of rules)
        for u in used:
            p = u
            while p:
                under.setdefault(p, []).append(u)
                p = p.rpartition("/")[0]
        for manifest in a.check:
            for rule in P.load_rules(manifest)["remove"]:
                hits = sorted(under.get(rule, ()))
                if hits:
                    bad += 1
                    print(f"{manifest}: remove {rule}: {len(hits)} read, e.g. {', '.join(hits[:3])}")
        print(f"{bad} remove entries contain files this build reads", file=sys.stderr)
        sys.exit(1 if bad else 0)

    if a.files:
        exts = tuple("." + e.strip(".") for e in a.files.split(","))
        read_dirs = {u.rsplit("/", 1)[0] for u in used if "/" in u}
        hits = sorted(p for p in tracked() if p.endswith(exts) and p not in used and p.rsplit("/", 1)[0] in read_dirs)
        for p in hits:
            print(p)
        print(f"{len(hits)} unread {a.files} files in read directories", file=sys.stderr)
        return

    size, read = Counter(), Counter()
    for path, n in tracked().items():
        parts = path.split("/")
        for i in range(1, len(parts)):
            size["/".join(parts[:i])] += n
    # Read counts come from every used path, tracked or not: a CIPD tool (.gn's hermetic python) or an untracked
    # checkout file protects its tracked ancestors (third_party/cpython3) too. Sizes stay tracked blobs only.
    for path in used:
        parts = path.split("/")
        for i in range(1, len(parts) + 1):  # incl. the path itself: a used path may be a directory
            read["/".join(parts[:i])] += 1
    dirs = [d for d in size if not read[d] and ("/" not in d or read[d.rsplit("/", 1)[0]])]
    dirs = sorted((d for d in dirs if size[d] >= a.min_kb * 1024), key=lambda d: -size[d])
    for d in dirs:
        print(f"{size[d] / 1e6:9.2f} MB  {d}")
    print(f"{len(dirs)} unread directories, {sum(size[d] for d in dirs) / 1e6:.0f} MB", file=sys.stderr)


if __name__ == "__main__":
    main()
