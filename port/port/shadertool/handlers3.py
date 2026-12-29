"""VDUAL and SOP2 handlers. Semantics follow Vita3K (shader/src/translator/alu.cpp, GPL-2.0-or-later)."""
from usse import *

_U = CUNDEF
DUAL_V4_EXT = [(CY,CZ,CX,CW), (CZ,CW,CX,CY), (CX,CZ,CW,CY), (CY,CY,CW,CW), (CW,CY,CZ,CW), (CW,CZ,CW,CZ),
               (CX,CY,CZ,CX), (CZ,CZ,CW,CW), (CX,CW,CZ,CX), (CY,CY,CY,CX), (CY,CY,CY,CZ), (CZ,CW,CZ,CW),
               (CY,CZ,CX,CZ), (CX,CX,CY,CY), (CX,CZ,CW,CW), (CX,CY,CZ,C1)]
DUAL_V3_STD = [t + (CX,) for t in [(CX,)*3, (CY,)*3, (CZ,)*3, (CW,)*3, (CX,CY,CZ), (CY,CZ,CW), (CX,CX,CY), (CX,CY,CX),
               (CY,CY,CX), (CY,CY,CZ), (CZ,CX,CY), (CX,CZ,CY), (C0,)*3, (CH,)*3, (C1,)*3, (C2,)*3]]
DUAL_V3_EXT = [t + (CX,) for t in [(CX,CY,CY), (CY,CX,CY), (CX,CX,CZ), (CY,CX,CX), (CX,CY,C0), (CX,C1,C0), (CX,CZ,CY),
               (CY,CZ,CX), (CZ,CY,CX), (CZ,CZ,CY), (CX,CY,C1)] + [(_U,)*3]*5]

OPS = ['VMAD', 'VDP', 'VSSQ', 'VMUL', 'VADD', 'VMOV', 'FRSQ', 'FRCP',
       'FMAD', 'FADD', 'FMUL', 'FSUBFLR', 'FEXP', 'FLOG', None, None]
# name: (source count, vector load, vector store)
INFO = {'VMAD': (3,1,1), 'VDP': (2,1,0), 'VSSQ': (1,1,0), 'VMUL': (2,1,1), 'VADD': (2,1,1), 'VMOV': (1,1,1),
        'FRSQ': (1,0,0), 'FRCP': (1,0,0), 'FMAD': (3,0,0), 'FADD': (2,0,0), 'FMUL': (2,0,0),
        'FSUBFLR': (2,0,0), 'FEXP': (1,0,0), 'FLOG': (1,0,0)}

U, I0, I1, I2 = 'U', 'I0', 'I1', 'I2'
L1 = {1: [(U,), (I0,), (I1,), (I2,)],
      2: [(U,I1), (I0,U), (I0,I1)],
      3: [(U,I1,I2), (I0,U,I2), (I0,I1,U), (I0,I1,I2)]}
L2 = {(1,1): [(I0,), (U,), (U,), (U,)],
      (1,2): [(I0,I1), (U,I1), (I0,U), (I1,U)],
      (1,3): [(I0,I1,I2), (U,I1,I2), (I0,U,I2), (I0,U,I1)],
      (2,1): [(I0,), (I1,), (U,)],
      (2,2): [(I0,I2), (I1,I2), (I2,U)],
      (3,1): [(I0,), (I1,), (I2,), (U,)]}


def install3(T):
    from translate import Unsupported

    def i_vdual(self, f):
        vec4 = bool(f['comp_count_type']); f16 = bool(f['type_f16']); sec = self.second
        prim = bool(f['prim_ustore'])
        ext3 = f['dual_op1_ext_vec3_or_has_w_vec4']
        n1 = OPS[((not vec4 and ext3) << 3) | f['dual_op1']]
        n2 = OPS[(f['dual_op2_ext'] << 3) | f['dual_op2']]
        if n1 is None or n2 is None: raise Unsupported('vdual opcode')
        i1, i2 = INFO[n1], INFO[n2]
        uvec = bool((prim and i1[2]) or (not prim and i2[2]))
        dtype = F16 if f16 else F32
        udest = dec_dest(f['prim_dest_num'], f['prim_dest_bank'], 0, uvec, 8 if uvec else 7, sec)
        udest.type = dtype
        idest = Op(3); idest.bank = FPINTERNAL; idest.num = f['prim_dest_num_gpi_case']; idest.type = dtype
        d1, d2 = (udest, idest) if prim else (idest, udest)
        cfg = f['src_config']
        t1, t2 = L1[i1[0]], L2.get((i1[0], i2[0]), [])
        if cfg >= len(t1) or cfg >= len(t2): raise Unsupported('vdual source layout')

        def dmask(info, dest):
            if dest.bank == FPINTERNAL: return 0b1111 if vec4 else 0b0111
            if info[2]: return 0b1111 if f16 else 0b0011
            return 0b0011 if f16 else 0b0001
        fixed = f['write_mask_non_gpi'] | (8 if vec4 and ext3 else 0)
        m1 = dmask(i1, d1) if prim else fixed
        m2 = fixed if prim else dmask(i2, d2)
        one_src = i1[0] < 2

        def swz(enc, ext):
            if vec4: return (DUAL_V4_EXT if ext else DUAL_V4_STD)[enc]
            return (DUAL_V3_EXT if ext else DUAL_V3_STD)[enc]

        def source(sid, info):
            if sid == U:
                o = dec_src12(f['unified_store_slot_num'], f['unified_store_slot_bank'], 0,
                              bool(info[1]), 8 if info[1] else 7, sec)
                o.swz = swz(f['unified_store_swizz'], one_src and f['gpi2_slot_num_bit_1'])
                o.abs = bool(one_src and f['gpi2_slot_num_bit_0_or_unified_store_abs'])
                o.neg = bool(f['unified_store_neg'])
            else:
                o = Op(0); o.bank = FPINTERNAL
                if sid == I0:
                    o.num = f['gpi0_slot_num']; o.swz = swz(f['gpi0_swizz'], 0)
                elif sid == I1:
                    o.num = f['gpi1_slot_num']; o.swz = swz(f['gpi1_swizz'], f['gpi1_swizz_ext'])
                    o.neg = bool(f['gpi1_neg'])
                else:
                    o.num = ((f['gpi2_slot_num_bit_1'] << 1) | f['gpi2_slot_num_bit_0_or_unified_store_abs']
                             if i1[0] >= 2 else 2)
                    o.swz = SW_DEF
            o.type = dtype
            return o

        def run(name, layout, info, wm):
            if not wm: return None
            vdp = name in ('VDP', 'VSSQ')
            smask = ((0b1111 if vec4 else 0b0111) if vdp else wm) if info[1] else 0b0001
            v = [self.load(source(s, info), smask) for s in layout]
            a = v[0][0]; n = v[0][2]
            b = v[1][0] if len(v) > 1 else None
            if name == 'VMOV': e = a
            elif name in ('VADD', 'FADD'): e = f'({a} + {b})'
            elif name in ('VMUL', 'FMUL'): e = f'({a} * {b})'
            elif name in ('VMAD', 'FMAD'): e = f'({a} * {b} + {v[2][0]})'
            elif name in ('VDP', 'VSSQ'):
                if name == 'VSSQ': b = a
                e = f'dot({a}, {b})' if n > 1 else f'({a} * {b})'; n = 1
            elif name == 'FRCP': e = f'(1.0 / {a})'
            elif name == 'FRSQ': e = f'inversesqrt({a})'
            elif name == 'FEXP': e = f'exp2({a})'
            elif name == 'FLOG': e = f'log2({a})'
            else: e = f'fract({a})' if a == b else f'({a} - floor({b}))'
            return (self.tmp('f', n, e), 'f', n)   # evaluate before either store

        r1 = run(n1, t1[cfg], i1, m1)
        r2 = run(n2, t2[cfg], i2, m2)
        if r1: self.store(d1, r1, m1)
        if r2: self.store(d2, r2, m2)

    def i_sop2(self, f):
        sec = self.second
        src1 = dec_src12(f['src1_n'], f['src1_bank'], f['src1_bank_ext'], False, 7, sec, index=1)
        src2 = dec_src12(f['src2_n'], f['src2_bank'], f['src2_bank_ext'], False, 7, sec, index=2)
        dest = dec_dest(f['dest_n'], f['dest_bank'], f['dest_bank_ext'], False, 7, sec)
        for o in (src1, src2, dest):
            o.type = F32 if o.bank == FPINTERNAL else U8
        csel = ['zero', 'c1', 'c2', 'a1', 'a2']
        asel = ['zero', 'a1', 'a2']
        if f['csel1'] >= 5 or f['csel2'] >= 5 or f['asel1'] >= 3 or f['asel2'] >= 3:
            raise Unsupported('sop2 selector')

        def norm(op, mask, off):
            v = self.load(op, mask, off)
            n = v[2]
            t = 'float' if n == 1 else f'vec{n}'
            e = v[0] if v[1] == 'f' else f'({t}({v[0]}) / 255.0)'
            return self.tmp('f', n, e)

        def comp(x, inv):
            return f'(1.0 - {x})' if inv else x

        ops = ['({} + {})', '({} - {})', 'min({}, {})', 'max({}, {})']
        for r in range(f['count'] + 1):
            o1, o2, od = [self.rep_off(o, r, 3, o.bank) for o in (src1, src2, dest)]
            c1 = norm(src1, 7, o1); c2 = norm(src2, 7, o2)
            a1 = norm(src1, 8, o1); a2 = norm(src2, 8, o2)
            c1 = self.tmp('f', 3, comp(c1, f['src1_mod'])); a1 = self.tmp('f', 1, comp(a1, f['src1_mod']))
            col = {'zero': 'vec3(0.0)', 'c1': c1, 'c2': c2, 'a1': f'vec3({a1})', 'a2': f'vec3({a2})'}
            al = {'zero': '0.0', 'a1': a1, 'a2': a2}
            rgb = ops[f['cop']].format(f"({comp(col[csel[f['csel1']]], f['cmod1'])} * {c1})",
                                       f"({comp(col[csel[f['csel2']]], f['cmod2'])} * {c2})")
            alpha = ops[f['aop']].format(f"({comp(al[asel[f['asel1']]], f['amod1'])} * {a1})",
                                         f"({comp(al[asel[f['asel2']]], f['amod2'])} * {a2})")
            rgb = self.tmp('f', 3, rgb); alpha = self.tmp('f', 1, alpha)
            for val, n, mask in ((rgb, 3, 7), (alpha, 1, 8)):
                if dest.bank == FPINTERNAL:
                    self.store(dest, (val, 'f', n), mask, od)
                else:
                    t = 'uint' if n == 1 else f'uvec{n}'
                    e = f'{t}(round(clamp({val}, 0.0, 1.0) * 255.0))'
                    self.store(dest, (self.tmp('u', n, e), 'u', n), mask, od)

    def i_i32mad2(self, f):
        sec = self.second
        d = dec_dest(f['dest_n'], f['dest_bank'], f['dest_bank_ext'], False, 7, sec)
        s0 = dec_src0(f['src0_n'], f['src0_bank'], f['src0_bank_ext'], False, 7, sec)
        s1 = dec_src12(f['src1_n'], f['src1_bank'], f['src1_bank_ext'], False, 7, sec, index=1)
        s2 = dec_src12(f['src2_n'], f['src2_bank'], f['src2_bank_ext'], False, 7, sec, index=2)
        for o in (d, s0, s1, s2): o.type = I32 if f['is_signed'] else U32
        s1.neg = bool(f['negative_src1']); s2.neg = bool(f['negative_src2'])
        self.repeat_mult = [1] * 4
        for r in range(f['count'] + 1):
            o0, o1, o2, od = [self.rep_off(o, r, 3, o.bank) for o in (s0, s1, s2, d)]
            a = self.load(s0, 1, o0); b = self.load(s1, 1, o1); c = self.load(s2, 1, o2)
            v = c if f['sn'] else (f'({a[0]} * {b[0]} + {c[0]})', a[1], 1)
            self.store(d, v, 1, od)
        self.repeat_mult = [2] * 4

    T.i_i32mad2 = i_i32mad2
    T.i_vdual = i_vdual
    T.i_sop2 = i_sop2
