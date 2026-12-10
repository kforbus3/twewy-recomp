#!/usr/bin/env python3
"""dictwords.py RVA...: the (word, NpadButton bits) pairs a SetButtonDict* method adds (AddDictionary 0x7000859d04:
x1 = the word, x2 = the button mask), by tracking registers through the lifted body."""
import os, re, sys, struct, json, glob
# (paths: TWEWY_DUMP = your Il2CppDumper output folder (dump.cs, stringliteral.json) made from your own game files;
#  TWEWY_MAIN_BIN = main's decompressed image; the generated C from this repo's generated/main)
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DUMPDIR = os.environ.get("TWEWY_DUMP", os.path.join(REPO, "dump"))
img = open(os.environ.get("TWEWY_MAIN_BIN", "/tmp/twewy_main.bin"), "rb").read()
lits = {int(e["address"], 16): e["value"] for e in json.load(open(os.path.join(DUMPDIR, "stringliteral.json")))}
NAMES = {0: "A", 1: "B", 2: "X", 3: "Y", 4: "LStick", 5: "RStick", 6: "L", 7: "R", 8: "ZL", 9: "ZR", 10: "Plus", 11: "Minus",
         12: "Left", 13: "Up", 14: "Right", 15: "Down", 16: "LSLeft", 17: "LSUp", 18: "LSRight", 19: "LSDown", 20: "RSLeft",
         21: "RSUp", 22: "RSRight", 23: "RSDown", 24: "LeftSL", 25: "LeftSR", 26: "RightSL", 27: "RightSR"}
def bits(m): return "+".join(NAMES.get(i, str(i)) for i in range(32) if m >> i & 1) or hex(m)
src = {}
for f in glob.glob(os.path.join(REPO, "generated", "main", "main_*.c")):
    src[f] = open(f).read()
for r in sys.argv[1:]:
    name = "void f_70%08x(Cpu *c) {" % int(r, 16)
    b = ""
    for s in src.values():
        i = s.find(name)
        if i >= 0: b = s[i:s.find("\nvoid f_", i + 10)]; break
    regs = {}   # reg -> ("lit", str) | ("imm", int) | ("page", addr)
    out = []
    for l in b.split("\n"):
        m = re.search(r"c->x\[(\d+)\] = \(uint64_t\)\((0x7002[0-9a-f]+)ull\);", l)
        if m: regs[m.group(1)] = ("page", int(m.group(2), 16)); continue
        m = re.search(r"ea = c->x\[(\d+)\] \+ (0x[0-9a-f]+)ull; uint64_t v = LD64\(ea\); c->x\[(\d+)\]", l)
        if m:
            src_r, off, dst = m.group(1), int(m.group(2), 16), m.group(3)
            v = regs.get(src_r)
            if v and v[0] == "page":
                slot = v[1] + off - 0x7000000000
                val = struct.unpack_from("<Q", img, slot)[0] if 0 < slot < len(img) - 8 else 0
                regs[dst] = ("lit", lits[val]) if val in lits else ("ptr", val)
            elif v and v[0] == "lit": regs[dst] = v  # (the literal's slot -> the string: same word)
            continue
        m = re.search(r"c->x\[(\d+)\] = \(uint32_t\)\(0u \| (0x[0-9a-f]+)ull\);", l) or re.search(r"c->x\[(\d+)\] = \(uint64_t\)\(0ull \| (0x[0-9a-f]+)ull\);", l)
        if m: regs[m.group(1)] = ("imm", int(m.group(2), 16)); continue
        if "f_7000859d04(c)" in l:
            w = regs.get("1"); k = regs.get("2")
            out.append("%s=%s" % (w[1] if w and w[0] == "lit" else "?", bits(k[1]) if k and k[0] == "imm" else "?"))
    print("== %s: %s" % (r, ", ".join(out)))
