#!/usr/bin/env python3
"""Hide every symbol a relocatable wasm object defines, but its header.

    localize.py in.o out.o name

Each codec and plugin is its own program, with its own `rb`, `ci` and
plugin_start. As shared objects they never meet; linked into one wasm they
all would. __header comes out as rbmod_<name>, and the marks around its data
(module-marks.c) as rbmod_<name>_data and so on, for the table build.sh
writes.
"""
import re
import sys

LOCAL, HIDDEN, UNDEFINED, EXPLICIT_NAME = 0x2, 0x4, 0x10, 0x40
WEAK, EXPORTED, NO_STRIP = 0x1, 0x20, 0x80
SYMTAB = 8


def uleb(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


class Reader:
    def __init__(self, data):
        self.d, self.p = data, 0

    def u(self):
        n = shift = 0
        while True:
            b = self.d[self.p]
            self.p += 1
            n |= (b & 0x7f) << shift
            shift += 7
            if not b & 0x80:
                return n

    def take(self, n):
        self.p += n
        return self.d[self.p - n:self.p]

    def more(self):
        return self.p < len(self.d)


def symtab(data, new_name):
    r, count = Reader(data), None
    count = r.u()
    out = bytearray(uleb(count))
    found = False
    for _ in range(count):
        kind = r.take(1)[0]
        flags = r.u()
        undefined = flags & UNDEFINED
        tail = bytearray()
        name = None
        if kind in (0, 2, 4, 5):             # function, global, tag, table
            tail += uleb(r.u())
            if not undefined or flags & EXPLICIT_NAME:
                name = r.take(r.u())
        elif kind == 1:                      # data
            name = r.take(r.u())
            if not undefined:
                tail += uleb(r.u()) + uleb(r.u()) + uleb(r.u())
        elif kind == 3:                      # section
            tail += uleb(r.u())
        else:
            sys.exit("localize: symbol kind %d" % kind)
        if not undefined and kind != 3:
            if name == b"__header" or name.startswith(b"__module"):
                found = found or name == b"__header"
                name = new_name + name[8:]
                flags &= ~(HIDDEN | LOCAL)
            else:
                flags = flags & ~(WEAK | EXPORTED | NO_STRIP) | LOCAL
        out += bytes([kind]) + uleb(flags)
        packed = b"" if name is None else uleb(len(name)) + bytes(name)
        out += packed + tail if kind == 1 else tail + packed
    if not found:
        sys.exit("localize: no __header")
    return bytes(out)


def linking(data, new_name):
    r = Reader(data)
    out = bytearray(uleb(r.u()))             # version
    while r.more():
        kind = r.take(1)[0]
        body = r.take(r.u())
        if kind == SYMTAB:
            body = symtab(body, new_name)
        out += bytes([kind]) + uleb(len(body)) + body
    return bytes(out)


def main():
    src, dst, name = sys.argv[1:]
    new_name = b"rbmod_" + re.sub(r"\W", "_", name).encode()
    data = open(src, "rb").read()
    r = Reader(data)
    out = bytearray(r.take(8))
    while r.more():
        kind = r.take(1)[0]
        body = r.take(r.u())
        if kind == 0:
            s = Reader(body)
            section = s.take(s.u())
            if section == b"linking":
                body = uleb(7) + section + linking(body[s.p:], new_name)
        out += bytes([kind]) + uleb(len(body)) + body
    open(dst, "wb").write(out)


main()
