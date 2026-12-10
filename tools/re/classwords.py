#!/usr/bin/env python3
"""classwords.py CLASS...: the AppInput / Input button words (string literals passed to GetButton*/GetButtonDown/Up and
GetAxis) that a class's methods use, from the dump + the generated C. Register-tracking scan of each method's body."""
import os, re, sys, struct, json, glob
# (paths: TWEWY_DUMP = your Il2CppDumper output folder (dump.cs, stringliteral.json) made from your own game files;
#  TWEWY_MAIN_BIN = main's decompressed image; the generated C from this repo's generated/main)
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DUMPDIR = os.environ.get("TWEWY_DUMP", os.path.join(REPO, "dump"))
DUMP = os.path.join(DUMPDIR, "dump.cs")
img = open(os.environ.get("TWEWY_MAIN_BIN", "/tmp/twewy_main.bin"), "rb").read()
lits = {int(e["address"], 16): e["value"] for e in json.load(open(os.path.join(DUMPDIR, "stringliteral.json")))}
lines = open(DUMP).read().split("\n")
# RVA -> method name for the button getters
getters = {}
cls = None
methods = {}
for i, l in enumerate(lines):
    m = re.match(r"^(?:public|internal|private)?\s*(?:sealed |static |abstract )*(?:class|struct) (\S+)", l)
    if m: cls = m.group(1)
    m = re.search(r"// RVA: 0x([0-9A-F]+) ", l)
    if m and i + 1 < len(lines):
        sig = lines[i + 1].strip()
        rva = int(m.group(1), 16)
        methods.setdefault(cls, []).append((rva, sig))
        if cls in ("AppInput", "Input", "AppInputBehaviour", "NPadController") and re.search(r"Get(Button|Axis)", sig):
            getters["%x" % (0x7000000000 + rva)] = cls + "." + sig.split("(")[0].split()[-1]
files = {}
def body(addr):
    name = "void f_%x(Cpu *c) {" % addr
    for f in glob.glob(os.path.join(REPO, "generated", "main", "main_*.c")):
        if f not in files: files[f] = open(f).read()
        s = files[f]
        i = s.find(name)
        if i >= 0:
            j = s.find("\nvoid f_", i + 10)
            return s[i:j]
    return ""
for want in sys.argv[1:]:
    words = {}
    for rva, sig in methods.get(want, []):
        b = body(0x7000000000 + rva)
        if not b: continue
        regs = {}
        last_lit = None
        for l in b.split("\n"):
            m = re.search(r"c->x\[(\d+)\] = \(uint64_t\)\((0x7002[0-9a-f]+)ull\);", l)
            if m: regs[m.group(1)] = int(m.group(2), 16)
            m = re.search(r"ea = c->x\[(\d+)\] \+ (0x[0-9a-f]+)ull; uint64_t v = LD64", l)
            if m and m.group(1) in regs:
                slot = regs[m.group(1)] + int(m.group(2), 16) - 0x7000000000
                if 0 < slot < len(img) - 8:
                    v = struct.unpack_from("<Q", img, slot)[0]
                    if v in lits: last_lit = lits[v]
            m = re.search(r"f_([0-9a-f]+)\(c\)", l)
            if m and m.group(1) in getters and last_lit:
                words.setdefault(last_lit, set()).add(sig.split("(")[0].split()[-1])
    print("== %s: %s" % (want, ", ".join("%s (%s)" % (w, "/".join(sorted(ms))) for w, ms in sorted(words.items())) or "no button words"))
