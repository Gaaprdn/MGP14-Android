#!/usr/bin/env python3
"""Baca hasil C di gen/ (hemat memori): cari fungsi yang mulai di tengah f_81380c90."""
import glob, re

LO, HI = 0x81380c90, 0x81383086
DEF = re.compile(r'^void f_([0-9a-f]{8})\(GuestCtx \*c\) \{')
REF = re.compile(r'f_([0-9a-f]{8})\(c\)|rt_call\(c, 0x([0-9a-f]{8})u\)')

found, refs, name = [], [], None
for path in sorted(glob.glob('gen/**/*.c', recursive=True)):
    with open(path) as fh:
        for no, line in enumerate(fh, 1):
            m = DEF.match(line)
            if m:
                name = int(m.group(1), 16)
                if LO <= name < HI:
                    found.append((name, path, no))
                continue
            for a, b in REF.findall(line):
                t = int(a or b, 16) & ~1
                if LO < t < HI:
                    refs.append((t, name, path, no, line.strip()))

print('Fungsi di dalam rentang:')
for a, path, no in sorted(found):
    print('  f_%08x  %s:%d' % (a, path, no))
print('Panggilan/lompatan ke tengah rentang: %d' % len(refs))
for t, src, path, no, text in refs[:200]:
    print('  dari f_%08x  %s:%d  %s' % (src or 0, path, no, text))
