#!/usr/bin/env python3
"""Cari awal fungsi palsu di dalam f_81380c90. Jalankan dari folder port/."""
import sys
sys.path.insert(0, 'recomp')
import elfload, discover

LO, HI = 0x81380c90, 0x81383086
cls = next(v for v in vars(discover).values()
           if isinstance(v, type) and v.__module__ == 'discover' and hasattr(v, 'scan_data'))
d = cls(elfload.Image('input/eboot.elf'), meta_dir='emptymeta')
d.run()
for a in sorted(d.funcs):
    if LO <= a < HI:
        print(hex(a), sorted(d.source[a]), 'weak' if a in d.weak else 'strong')
cb = d.builder()
f = cb.build(LO, d.funcs[LO])
print('tailcalls:', [hex(x) for x in sorted(f.tailcalls)])
print('bad:', [hex(x) for x in sorted(f.bad)])
print('unresolved:', [hex(x) for x in sorted(f.unresolved)])
