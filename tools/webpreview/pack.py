#!/usr/bin/env python3
"""Pack files and directories into the one file the page downloads.

    pack.py out path...

base64 of gzip of: a uint32 (little endian) length, that much JSON
[[path, size], ...], then the files back to back. Base64 because an artifact
is served with its text files but not with binary ones.
"""
import base64
import gzip
import json
import os
import struct
import sys


def walk(path):
    if os.path.isfile(path):
        yield path
    for base, dirs, files in os.walk(path):
        dirs.sort()
        for f in sorted(files):
            yield os.path.join(base, f)


names, blobs = [], []
for arg in sys.argv[2:]:
    for path in walk(arg):
        with open(path, "rb") as f:
            blobs.append(f.read())
        names.append([path, len(blobs[-1])])
index = json.dumps(names, ensure_ascii=False).encode()
raw = struct.pack("<I", len(index)) + index + b"".join(blobs)
with open(sys.argv[1], "wb") as f:
    f.write(base64.b64encode(gzip.compress(raw, 9, mtime=0)))
print("%s: %d files, %.1f MB, %.1f MB packed" % (
    sys.argv[1], len(names), len(raw) / 1e6, os.path.getsize(sys.argv[1]) / 1e6))
