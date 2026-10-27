#!/usr/bin/env python3
"""Write game/config/<code>/functions.txt for Explorers of Sky from a linked pmd-sky main.elf.

Developer-only step (needs your own pmd-sky build). Only addresses, sizes, ARM/Thumb mode and names are written.

  python tools/import_pmdsky.py ../pmd-sky/build/pmdsky.eu/main.elf game/config/eosEU/functions.txt
"""
import re, sys, bisect
from elftools.elf.elffile import ELFFile

def module_of(name):
    if name == "main": return "main"
    if name == "ITCM": return "itcm"
    m = re.fullmatch(r"OVY_(\d+)", name)
    return "ov%03d" % int(m.group(1)) if m else None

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
        out.append("[%s]" % m)
        for a in sorted(funcs):
            size, kind, name = funcs[a]
            out.append("%08x %x %s %s" % (a, size, kind, name))
        total += len(funcs)
    open(out_path, "w").write("\n".join(out) + "\n")
    print("modules:", len(mods), "functions:", total)

main(*sys.argv[1:3])
