#!/usr/bin/env python3
"""Write game/config/<code>/functions.txt for Explorers of Sky from a linked pmd-sky main.elf.

Developer-only step (needs your own pmd-sky build). Only addresses, sizes, ARM/Thumb mode and names are written.

  python tools/import_pmdsky.py ../pmd-sky/build/pmdsky.eu/main.elf game/config/eosEU/functions.txt
"""
import re, struct, sys, bisect
from elftools.elf.elffile import ELFFile

def module_of(name):
    if name == "main": return "main"
    if name == "ITCM": return "itcm"
    m = re.fullmatch(r"OVY_(\d+)", name)
    return "ov%03d" % int(m.group(1)) if m else None

def funcs_range(funcs, starts, a):
    i = bisect.bisect_left(starts, a) - 1
    if i < 0: return range(0)
    b = starts[i]
    return range(b, a)

def fragments(f, sec_ids, funcs, data):
    """pmd-sky labels some switch bodies in the middle of a function as functions. Such a symbol has no
    `push {..., lr}` prologue, is never the target of a BL/BLX, and is reached by a plain `b` from another
    function. Seeding it makes the recompiler give it a frame of its own, so drop it."""
    code = {}
    for si in sec_ids:
        sec = f.get_section(si)
        code[sec["sh_addr"]] = sec.data()
    def word(a):
        for base, d in code.items():
            if base <= a < base + len(d) - 3:
                return struct.unpack_from("<I", d, a - base)[0]
        return None
    bl_targets, b_in = set(), {}
    for base, d in code.items():
        for off in range(0, len(d) - 3, 4):
            w = struct.unpack_from("<I", d, off)[0]
            hi = w >> 24
            if hi in (0xEB, 0xEA, 0x0A, 0x1A, 0x2A, 0x3A, 0x4A, 0x5A, 0x6A, 0x7A, 0x8A, 0x9A, 0xAA, 0xBA, 0xCA, 0xDA) or (w >> 25) == 0x7D:
                imm = w & 0xFFFFFF
                if imm & 0x800000: imm -= 1 << 24
                t = (base + off + 8 + imm * 4) & 0xFFFFFFFF
                if hi == 0xEB or (w >> 25) == 0x7D: bl_targets.add(t)
                else: b_in.setdefault(t, []).append(base + off)
    def terminator(w):
        if (w >> 28) != 0xE: return False
        return ((w >> 24) == 0xEA or (w & 0xFFFFFFF0) == 0xE12FFF10 or (w & 0x0E108000) == 0x08108000
                or (w & 0x0C10F000) == 0x0410F000 or (w & 0xFFFFF000) == 0xE1A0F000)
    starts = sorted(funcs)
    out = []
    for a, (size, kind, name) in funcs.items():
        if kind != "a" or a in bl_targets: continue
        prev = word(a - 4)
        falls = prev is not None and (prev >> 28) == 0xE and (a - 4) not in data and not terminator(prev) and (a - 4) in funcs_range(funcs, starts, a)
        if not falls and a not in b_in: continue
        w = word(a)
        if w is not None and (w & 0xFFFF4000) == 0xE92D4000: continue  # stmdb sp!, {..., lr}
        i = bisect.bisect_right(starts, a) - 1
        owners = [x for x in b_in.get(a, []) if not (a <= x < a + size)]
        if owners or falls: out.append(a)
    return out

def main(elf_path, out_path):
    f = ELFFile(open(elf_path, "rb"))
    st = f.get_section_by_name(".symtab")
    mods = {}  # module -> {section index}
    for i, s in enumerate(f.iter_sections()):
        m = module_of(s.name)
        if m and (s["sh_flags"] & 4) and s["sh_size"]:
            mods.setdefault(m, []).append(i)
    by_sec = {}
    for s in st.iter_symbols():
        if s["st_info"]["type"] == "STT_FUNC" and isinstance(s["st_shndx"], int):
            by_sec.setdefault(s["st_shndx"], []).append(s)
    out = ["# Function list for Pokemon Mystery Dungeon: Explorers of Sky.",
           "# Facts only: start address, size, instruction set (a = ARM, t = Thumb) and an optional name.",
           "# Imported with tools/import_pmdsky.py from a pmd-sky build; names may be edited by hand.", ""]
    total = 0
    dropped = 0
    for m in sorted(mods, key=lambda x: (x != "main", x != "itcm", x)):
        funcs = {}
        for si in mods[m]:
            syms = by_sec.get(si, [])
            marks = sorted((s["st_value"], s.name[1]) for s in syms if s.name in ("$a", "$t", "$d"))
            addrs = [a for a, _ in marks]
            sec = f.get_section(si)
            end = sec["sh_addr"] + sec["sh_size"]
            named = sorted((s for s in syms if not s.name.startswith("$")), key=lambda s: s["st_value"])
            for k, s in enumerate(named):
                a = s["st_value"]
                j = bisect.bisect_right(addrs, a) - 1
                kind = marks[j][1] if j >= 0 else "a"
                if kind == "d": continue
                nxt = named[k + 1]["st_value"] if k + 1 < len(named) else end
                size = s["st_size"]
                if not 0 < size <= nxt - a + 0x400:  # bogus .size (e.g. sub_02017A00) -> distance to the next symbol
                    size = nxt - a
                funcs[a] = (size, kind, s.name)
        data = set()
        for si in mods[m]:
            syms = by_sec.get(si, [])
            marks = sorted((x["st_value"], x.name[1]) for x in syms if x.name in ("$a", "$t", "$d"))
            sec = f.get_section(si)
            for k, (ma, mk) in enumerate(marks):
                if mk == "d":
                    me = marks[k + 1][0] if k + 1 < len(marks) else sec["sh_addr"] + sec["sh_size"]
                    data.update(range(ma, me, 4))
        drop = fragments(f, mods[m], funcs, data)
        for a in drop: del funcs[a]
        dropped += len(drop)
        out.append("[%s]" % m)
        for a in sorted(funcs):
            size, kind, name = funcs[a]
            out.append("%08x %x %s %s" % (a, size, kind, name))
        total += len(funcs)
    open(out_path, "w").write("\n".join(out) + "\n")
    print("modules:", len(mods), "functions:", total, "(dropped %d mid-function fragments)" % dropped)

main(*sys.argv[1:3])
