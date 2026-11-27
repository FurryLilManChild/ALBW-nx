"""Generates C for every function of the game.

Each guest function becomes `void F_xxxxxxxx(Cpu* c)`: branches inside it are gotos, direct calls
are real C calls (followed by a check that the callee returned where the guest expects; if not,
control unwinds to the runtime, which looks up c->pc), returns are real C returns, jump tables are
switches. Output is split into units of about 5 MB for the compiler.

Usage: python3 generate.py <extract dir> <functions.csv> <out dir> [extra_entries.txt]
"""
import collections
import re
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decode  # noqa: E402
import emit  # noqa: E402
import regs  # noqa: E402

UNIT_BYTES = 5 * 1024 * 1024
UNIT_SPAN = 0x20000   # text bytes per generated unit


def write_if_changed(path, text):
    try:
        if open(path).read() == text:
            return
    except OSError:
        pass
    open(path, 'w').write(text)


def fname(addr):
    return 'F_%08X' % addr


class FnHooks:
    def __init__(self, prog, fn, stats):
        self.prog = prog
        self.fn = fn
        self.stats = stats

    def leave(self, e, target_expr):
        e.line(regs.sync_out())
        e.line('c->pc = %s; return;' % target_expr)

    def tail(self, e, target):
        e.line(regs.sync_out())
        e.line('%s(c); return;' % fname(target & ~1))
        self.stats['tailcalls'] += 1

    def branch(self, e, target):
        if target in self.fn.insns and (target != self.fn.addr or True):
            e.line('goto L_%08X;' % target)
        elif target in self.prog.entries:
            self.tail(e, target)
        else:
            self.unknown(e, 'branch to undecoded %08X' % target)

    def call(self, e, target, ret):
        if e.ins.addr in self.fn.tables:   # blx __ARM_common_switch8: a byte jump table
            targets = self.fn.tables[e.ins.addr]
            n = len(targets) - 1
            e.line('{ u32 sw_i = r3 < %du ? r3 : %du;' % (n, n))
            e.line('  r3 = (u32)rd8(%s + sw_i); r12 = %s + 2u * r3;'
                   % (emit.h((ret & ~1) + 1), emit.h(ret)))
            e.line('  switch (sw_i) {')
            for k, (x, _) in enumerate(targets):
                if x in self.fn.insns:
                    e.line('    case %d: goto L_%08X;' % (k, x))
            e.line('    default: break;')
            e.line('  } }')
            self.unknown(e, 'switch8 table %08X out of range' % e.ins.addr)
            self.stats['tables'] += 1
            return
        a = target & ~1
        e.line(regs.sync_out())
        if a in self.prog.entries:
            e.line('%s(c);' % fname(a))
        else:
            e.line('msr_call_indirect(c, %s);' % emit.h(target))
            self.stats['calls_to_unknown'] += 1
        e.line('if (__builtin_expect(c->pc != %s, 0)) { msr_unwind(c, %s, %s); return; }'
               % (emit.h(ret), emit.h(e.ins.addr), emit.h(ret)))
        e.line(regs.sync_in())

    def call_indirect(self, e, t, ret):
        e.line(regs.sync_out())
        e.line('msr_call_indirect(c, %s);' % t)
        e.line('if (__builtin_expect(c->pc != %s, 0)) { msr_unwind(c, %s, %s); return; }'
               % (emit.h(ret), emit.h(e.ins.addr), emit.h(ret)))
        e.line(regs.sync_in())
        self.stats['icalls'] += 1

    def bx(self, e, t, is_lr):
        if is_lr:
            self.leave(e, t)
        else:
            e.line(regs.sync_out())
            e.line('msr_jump_indirect(c, %s); return;' % t)
            self.stats['ijumps'] += 1

    def write_pc(self, e, t, is_load):
        addr = e.ins.addr
        if addr in self.fn.tables:
            targets = sorted({x for x, _ in self.fn.tables[addr]})
            e.line('switch (%s) {' % t)
            for x in targets:
                if x in self.fn.insns:
                    e.line('  case %s: goto L_%08X;' % (emit.h(x), x))
            e.line('  default: break;')
            e.line('}')
            self.unknown(e, 'jump table %08X out of range' % addr)
            self.stats['tables'] += 1
            return
        if not is_load and not e.ins.thumb:
            t = '(%s & ~3u)' % t
        ins = e.ins
        from_stack = ins.id in (emit.A.ARM_INS_POP, emit.A.ARM_INS_LDM) or (
            ins.id == emit.A.ARM_INS_LDR and ins.operands[1].type == emit.A.ARM_OP_MEM and
            ins.operands[1].mem.base == emit.A.ARM_REG_SP)
        if is_load and from_stack:
            self.leave(e, t)   # pop {pc} / ldr pc, [sp], #4: a return
        elif is_load:
            # A load into pc that is not a pop and not a detected table: try this function's
            # block starts first (an undetected jump table), otherwise leave through the runtime.
            self.switch_leaders(e, t)
            e.line(regs.sync_out())
            e.line('msr_jump_indirect(c, %s); return;' % t)
            self.stats['ijumps'] += 1
        else:
            # mov pc, lr is a return; anything else goes through the runtime.
            if e.ins.id == emit.A.ARM_INS_MOV and e.ins.operands[1].type == emit.A.ARM_OP_REG and \
                    e.ins.operands[1].reg == emit.A.ARM_REG_LR:
                self.leave(e, t)
            else:
                e.line(regs.sync_out())
                e.line('msr_jump_indirect(c, %s); return;' % t)
                self.stats['ijumps'] += 1

    def switch_leaders(self, e, t):
        targets = sorted(self.fn.leaders & set(self.fn.insns))
        e.line('switch (%s) {' % t)
        for x in targets:
            e.line('  case %s: goto L_%08X;' % (emit.h(x | (1 if self.fn.thumb else 0)), x))
        e.line('  default: break;')
        e.line('}')
        self.stats['leader_switches'] += 1

    def svc(self, e, imm):
        nxt = (e.ins.addr + e.ins.size) | (1 if e.ins.thumb else 0)
        e.line(regs.sync_out())
        e.line('c->pc = %s; msr_svc(c, 0x%X);' % (emit.h(nxt), imm))
        e.line(regs.sync_in())
        self.stats['svc'] += 1

    def unknown(self, e, what):
        e.line(regs.sync_out())
        e.line('msr_unknown(c, %s, "%s"); return;' % (emit.h(e.ins.addr), what))


# Instructions given their own C instead of the translation (game-specific patches). Samus Returns'
# frame rate patches lived here in MSR-nx; A Link Between Worlds has none yet. Each entry needs a
# PATCH_EXPECT mnemonic so a different game version is never patched blindly.
PATCHES = {}
PATCH_EXPECT = {}

# Game functions the runtime watches: each becomes a wrapper that calls msr_fn_hook(c, addr, 0)
# before the game's own body and msr_fn_hook(c, addr, 1) after it (the game's registers as they are
# at entry and at return). The body itself is unchanged.
#   001673D0: the game's layout setup (r0 its layout holder, r1 the layout's name as a SafeString):
#             the port knows each 2D screen by the name the game gives it (switch/albw_ui.c)
#   0048D088: the game's task setup (r0 the task; its update node at +0x6C): the port finds the
#             game's TaskMainGame by name and pauses it while the bottom screen page is up
FN_HOOKS = {0x001673D0, 0x0048D088, 0x0040430C, 0x004EF7EC, 0x004EF004}   # layout setup, task setup, layout CalculateMtx, area change, old area retired
# test18: game library functions run as the Switch's own code instead (runtime/cpu/native.c).
# Each was read in the game's code first and matches the C function exactly in what callers see:
#   0010FBAC strcmp: compares unsigned bytes up to the first difference or zero; r0 = the sign of
#            the difference (run029: called about 70,000 times in every area change)
FN_NATIVE = {0x0010FBAC: 'msr_native_strcmp'}
import os as _os
if _os.environ.get('MSR_EXTRA_HOOKS'):   # probe runs: more functions to watch (hex, comma separated)
    FN_HOOKS |= {int(x, 16) for x in _os.environ['MSR_EXTRA_HOOKS'].split(',')}


def gen_function(prog, fn, stats, problems):
    out = ['void %s(Cpu* __restrict c) {' % fname(fn.addr)]
    # every function marks its entry: a no-op unless the build defines MSR_FN_COUNT (probe runs,
    # runtime/probe/ui_probe.c) or MSR_FN_PROF (test17: area change call counts, switch/albw_ui.c)
    out.append('  MSR_FN_ENTER(0x%08Xu);' % fn.addr)
    out += ['  ' + l for l in regs.declare_in()]
    hooks = FnHooks(prog, fn, stats)
    addrs = sorted(fn.insns)
    if addrs and addrs[0] != fn.addr:
        # Code reached by a branch lies below the entry: start at the entry, not the lowest address.
        out.append('  goto L_%08X;' % fn.addr)
        stats['entry_not_first'] += 1
    for k, a in enumerate(addrs):
        ins = fn.insns[a]
        out.append('L_%08X: // %s %s' % (a, ins.mnem, ins.op_str))
        if a in PATCHES:
            if ins.mnem != PATCH_EXPECT[a]:
                raise SystemExit('patch at %08X expects %s, found %s %s' % (a, PATCH_EXPECT[a], ins.mnem, ins.op_str))
            out += ['  ' + l for l in PATCHES[a]]
            stats['patched'] += 1
            nxt = a + ins.size
            following = addrs[k + 1] if k + 1 < len(addrs) else None
            if following != nxt and nxt in fn.insns:
                out.append('  goto L_%08X;' % nxt)
            continue
        try:
            body = emit.emit(ins, hooks)
        except emit.Unsupported as ex:
            problems[str(ex)] += 1
            e = emit.Emit(ins, hooks)
            hooks.unknown(e, 'untranslated %s' % ins.mnem)
            body = ['{'] + ['  ' + l for l in e.out] + ['}']
        out += ['  ' + l for l in body]
        nxt = a + ins.size
        following = addrs[k + 1] if k + 1 < len(addrs) else None
        if following != nxt and can_fall_through(ins):
            if nxt in fn.insns:
                out.append('  goto L_%08X;' % nxt)
            elif nxt in prog.entries:
                e = emit.Emit(ins, hooks)
                hooks.tail(e, nxt)
                out += ['  ' + l for l in e.out]
            else:
                e = emit.Emit(ins, hooks)
                hooks.unknown(e, 'fell off the end')
                out += ['  ' + l for l in e.out]
                stats['fall_off'] += 1
    out.append('}')
    if fn.addr in FN_NATIVE:
        name = fname(fn.addr)
        out[0] = out[0].replace(name + '(', name + '_game(', 1)
        out[0] = 'static __attribute__((unused)) ' + out[0]
        out += ['void %s(Cpu* __restrict c);' % FN_NATIVE[fn.addr],
                'void %s(Cpu* __restrict c) { %s(c); }' % (name, FN_NATIVE[fn.addr])]
        stats['native'] = stats.get('native', 0) + 1
        return out
    if fn.addr in FN_HOOKS:
        name = fname(fn.addr)
        out[0] = out[0].replace(name + '(', name + '_body(', 1)
        out[0] = 'static ' + out[0]
        out += ['void msr_fn_hook(Cpu* c, u32 addr, int after);',
                'void %s(Cpu* __restrict c) {' % name,
                '  msr_fn_hook(c, 0x%08Xu, 0);' % fn.addr,
                '  %s_body(c);' % name,
                '  msr_fn_hook(c, 0x%08Xu, 1);' % fn.addr,
                '}']
        stats['hooked'] += 1
    # Labels nobody jumps to are fine; silence the warning in the build flags.
    return out


def can_fall_through(ins):
    """False for instructions that always leave (unconditional branch, return, table)."""
    from capstone import arm as A
    if ins.cc not in (A.ARM_CC_AL, A.ARM_CC_INVALID):
        return True
    if ins.id in (A.ARM_INS_B, A.ARM_INS_BX):
        return False
    if decode.writes_pc(ins):
        return False
    if ins.id == A.ARM_INS_UDF:
        return False
    return True


def main():
    extract, functions_csv, out_dir = sys.argv[1:4]
    extra = sys.argv[4] if len(sys.argv) > 4 else None
    prog = decode.load(extract, functions_csv, extra).run()
    os.makedirs(out_dir, exist_ok=True)
    stats = collections.Counter()
    problems = collections.Counter()
    header = ['#include "msr_cpu.h"', '#define DECL(a) void a(Cpu* __restrict c);']
    decls = ['void %s(Cpu* __restrict c);' % fname(a) for a in sorted(prog.functions)]
    open(os.path.join(out_dir, 'functions.h'), 'w').write('#pragma once\n#include "msr_cpu.h"\n' + '\n'.join(decls) + '\n')
    unit, size, n_units = [], 0, 0

    def flush():
        nonlocal unit, size, n_units
        if not unit:
            return
        path = os.path.join(out_dir, 'unit_%03d.c' % n_units)
        body = '\n'.join(unit)
        # Each unit declares only the functions it names, so a new function elsewhere does not
        # change it; and it is rewritten only when its text changed (keeps its object up to date).
        names = sorted(set(re.findall(r'\bF_[0-9A-F]{8}\b', body)))
        text = '#include "msr_cpu.h"\n' + ''.join('void %s(Cpu* __restrict c);\n' % n for n in names) + body + '\n'
        write_if_changed(path, text)
        unit, size = [], 0

    # Units cover fixed address ranges (UNIT_SPAN bytes of text each), so a function found later
    # changes only the unit it falls in and an incremental build recompiles just that one.
    # Units are named by their range, not by a running count.
    cur_bin = None
    for a in sorted(prog.functions):
        b = (a - decode.TEXT_BASE) // UNIT_SPAN
        if b != cur_bin:
            flush()
            cur_bin = b
            n_units = b
        lines = gen_function(prog, prog.functions[a], stats, problems)
        unit.append('\n'.join(lines))
    flush()
    # Function table for the runtime: sorted addresses (bit 0 = Thumb) and pointers.
    tab = ['#include "functions.h"', 'const unsigned msr_fn_count = %d;' % len(prog.functions),
           'const u32 msr_fn_addr[] = {']
    tab += ['  0x%08Xu,' % (a | (1 if prog.functions[a].thumb else 0)) for a in sorted(prog.functions)]
    tab += ['};', 'void (*const msr_fn_ptr[])(Cpu* __restrict) = {']
    tab += ['  %s,' % fname(a) for a in sorted(prog.functions)]
    tab += ['};']
    open(os.path.join(out_dir, 'table.c'), 'w').write('\n'.join(tab) + '\n')
    print('functions %d (%d found as pc-relative code pointers), units %d' % (len(prog.functions), getattr(prog, 'found_pc_relative', 0), n_units))
    print('found by the generator beyond the function list:', dict(prog.found_unreached))
    with open(os.path.join(out_dir, 'found_functions.txt'), 'w') as f:
        for t, thumb, why in prog.found_list:
            f.write('%08X %s %s\n' % (t, 'thumb' if thumb else 'arm', why))
    print('stats', dict(stats))
    print('untranslated', sum(problems.values()))
    for k, v in problems.most_common(30):
        print('  ', v, k)


if __name__ == '__main__':
    main()
