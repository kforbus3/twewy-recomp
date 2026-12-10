#!/usr/bin/env python3
"""gen_romfs_files.py <extracted romfs dir> > runtime/romfs_files.h: the game's romfs files as hashes of their paths
and their sizes - no file names and no data of the game's (runtime/romfs_build.c romfs_check_files)."""
import os
import sys


def path_hash(rel):
    """FNV-1a 64 of a path relative to the romfs folder, '/' between its parts (romfs_build.c path_hash: the same)."""
    h = 0xcbf29ce484222325
    for b in rel.encode('utf-8'):
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


def header(rows):
    """rows: (path_hash, size) pairs -> the header's text."""
    out = ["// TWEWY -Final Remix- v1.0.0's romfs: for each of its files, the FNV-1a 64 hash of its path (relative to the",
           "// romfs folder, '/' between its parts) and its size - no file names and no data of the game's. Sorted by hash.",
           "// Made by tools/gen_romfs_files.py from an extracted romfs; runtime/romfs_build.c romfs_check_files checks a",
           "// player's romfs folder against it.",
           "#pragma once", "",
           "static const struct { unsigned long long path_hash, size; } k_romfs_files[] = {"]
    out += ['    {0x%016xull, %dull},' % r for r in sorted(rows)]
    out.append("};")
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    root = sys.argv[1]
    rows = []
    for d, ds, fs in os.walk(root):
        ds[:] = [x for x in ds if not x.startswith('.')]  # (hidden entries aren't the game's: romfs_build.c scan)
        for f in fs:
            if f.startswith('.'):
                continue
            p = os.path.join(d, f)
            rows.append((path_hash(os.path.relpath(p, root).replace(os.sep, '/')), os.path.getsize(p)))
    if len({h for h, _ in rows}) != len(rows):
        sys.exit('gen_romfs_files.py: two paths with the same hash')
    sys.stdout.write(header(rows))
