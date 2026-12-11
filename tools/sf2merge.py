# Merge presets from several SoundFont 2 files into one .sf2.
# Rules (JSON): base font gives every preset not taken by a rule;
# "programs": {prog: font} moves all melodic banks of that GM program to that font;
# "drums": font gives every bank-128 preset.
# Usage: python sf2merge.py rules.json out.sf2
import json, mmap, struct, sys

GEN_INSTRUMENT, GEN_SAMPLE = 41, 53


def chunks(buf, start, end):
    p = start
    while p + 8 <= end:
        cid = bytes(buf[p:p + 4]); size = struct.unpack_from("<I", buf, p + 4)[0]
        yield cid, p + 8, size
        p += 8 + size + (size & 1)


class SF2:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        self.m = mmap.mmap(self.f.fileno(), 0, access=mmap.ACCESS_READ)
        m = self.m
        assert m[0:4] == b"RIFF" and m[8:12] == b"sfbk", path
        self.smpl = None; self.sm24 = None; pd = {}
        for cid, off, size in chunks(m, 12, len(m)):
            if cid != b"LIST":
                continue
            kind = m[off:off + 4]
            for sid, so, ss in chunks(m, off + 4, off + size):
                if kind == b"sdta" and sid == b"smpl":
                    self.smpl = (so, ss)
                elif kind == b"sdta" and sid == b"sm24":
                    self.sm24 = (so, ss)
                elif kind == b"pdta":
                    pd[sid.decode()] = bytes(m[so:so + ss])
        rec = lambda name, n: [pd[name][i:i + n] for i in range(0, len(pd[name]), n)]
        self.phdr = rec("phdr", 38); self.pbag = rec("pbag", 4); self.pmod = rec("pmod", 10)
        self.pgen = rec("pgen", 4); self.inst = rec("inst", 22); self.ibag = rec("ibag", 4)
        self.imod = rec("imod", 10); self.igen = rec("igen", 4); self.shdr = rec("shdr", 46)

    def presets(self):
        out = []
        for i in range(len(self.phdr) - 1):
            name, prog, bank, bag = struct.unpack_from("<20sHHH", self.phdr[i])
            out.append((i, bank, prog))
        return out

    def zones(self, bags, gens, mods, first, last):
        """[(gens, mods)] for bag indices first..last-1"""
        z = []
        for b in range(first, last):
            g0, m0 = struct.unpack("<HH", bags[b]); g1, m1 = struct.unpack("<HH", bags[b + 1])
            z.append(([struct.unpack("<HH", gens[k]) for k in range(g0, g1)], mods[m0:m1]))
        return z

    def preset_zones(self, i):
        b0 = struct.unpack_from("<H", self.phdr[i], 24)[0]; b1 = struct.unpack_from("<H", self.phdr[i + 1], 24)[0]
        return self.zones(self.pbag, self.pgen, self.pmod, b0, b1)

    def inst_zones(self, i):
        b0 = struct.unpack_from("<H", self.inst[i], 20)[0]; b1 = struct.unpack_from("<H", self.inst[i + 1], 20)[0]
        return self.zones(self.ibag, self.igen, self.imod, b0, b1)


def main():
    rules = json.load(open(sys.argv[1], encoding="utf-8")); out_path = sys.argv[2]
    fonts = {k: SF2(v) for k, v in rules["fonts"].items()}
    progs = {int(k): v for k, v in rules["programs"].items()}
    base, drums = rules["base"], rules["drums"]

    chosen = []  # (font key, preset index)
    for key, sf in fonts.items():
        for i, bank, prog in sf.presets():
            if bank == 128:
                owner = drums
            else:
                owner = progs.get(prog, base)
                # keep the base font's sound if the chosen font lacks this program
                if owner != base and not any(b != 128 and p == prog for _, b, p in fonts[owner].presets()):
                    owner = base
            if owner == key:
                chosen.append((key, i))

    # collect instruments and samples
    inst_map, samp_map = {}, {}
    new_inst, new_shdr = [], []
    smpl_out = bytearray()
    pad = b"\0" * (46 * 2)

    def add_sample(key, s):
        if (key, s) in samp_map:
            return samp_map[(key, s)]
        sf = fonts[key]
        name, start, end, ls, le, rate, pitch, corr, link, stype = struct.unpack("<20sIIIIIBbHH", sf.shdr[s])
        idx = len(new_shdr); samp_map[(key, s)] = idx
        new_shdr.append(None)
        if stype & 0x8000:  # ROM sample: not supported, keep empty
            new_shdr[idx] = struct.pack("<20sIIIIIBbHH", name, 0, 0, 0, 0, rate, pitch, corr, 0, 1)
            return idx
        so = sf.smpl[0]
        data = sf.m[so + start * 2: so + end * 2]
        ns = len(smpl_out) // 2
        smpl_out.extend(data); smpl_out.extend(pad)
        d = ns - start
        new_link = 0
        if stype in (2, 4, 8) and link < len(sf.shdr) - 1:
            new_link = add_sample(key, link)
        new_shdr[idx] = struct.pack("<20sIIIIIBbHH", name, start + d, end + d, ls + d, le + d, rate, pitch, corr,
                                    new_link, stype if new_link or stype == 1 else 1)
        return idx

    ibag, igen, imod = [], [], []

    def add_inst(key, i):
        if (key, i) in inst_map:
            return inst_map[(key, i)]
        sf = fonts[key]
        zs = sf.inst_zones(i)
        fixed = []
        for gens, mods in zs:
            g2 = [(op, add_sample(key, amt) if op == GEN_SAMPLE else amt) for op, amt in gens]
            fixed.append((g2, mods))
        idx = len(new_inst); inst_map[(key, i)] = idx
        new_inst.append(struct.pack("<20sH", sf.inst[i][:20], len(ibag)))
        for g2, mods in fixed:
            ibag.append(struct.pack("<HH", len(igen), len(imod)))
            igen.extend(struct.pack("<HH", op, amt) for op, amt in g2); imod.extend(mods)
        return idx

    phdr, pbag, pgen, pmod = [], [], [], []
    chosen.sort(key=lambda c: (struct.unpack_from("<H", fonts[c[0]].phdr[c[1]], 22)[0],
                               struct.unpack_from("<H", fonts[c[0]].phdr[c[1]], 20)[0]))
    seen = set()
    for key, i in chosen:
        sf = fonts[key]
        name, prog, bank, _, lib, genre, morph = struct.unpack("<20sHHHIII", sf.phdr[i])
        if (bank, prog) in seen:
            continue
        seen.add((bank, prog))
        zs = sf.preset_zones(i)
        fixed = []
        for gens, mods in zs:
            fixed.append(([(op, add_inst(key, amt) if op == GEN_INSTRUMENT else amt) for op, amt in gens], mods))
        phdr.append(struct.pack("<20sHHHIII", name, prog, bank, len(pbag), lib, genre, morph))
        for g2, mods in fixed:
            pbag.append(struct.pack("<HH", len(pgen), len(pmod)))
            pgen.extend(struct.pack("<HH", op, amt) for op, amt in g2); pmod.extend(mods)

    # terminal records
    phdr.append(struct.pack("<20sHHHIII", b"EOP", 0, 0, len(pbag), 0, 0, 0))
    pbag.append(struct.pack("<HH", len(pgen), len(pmod))); pgen.append(b"\0" * 4); pmod.append(b"\0" * 10)
    new_inst.append(struct.pack("<20sH", b"EOI", len(ibag)))
    ibag.append(struct.pack("<HH", len(igen), len(imod))); igen.append(b"\0" * 4); imod.append(b"\0" * 10)
    new_shdr.append(struct.pack("<20sIIIIIBbHH", b"EOS", 0, 0, 0, 0, 0, 0, 0, 0, 0))

    def ck(cid, data):
        b = cid + struct.pack("<I", len(data)) + data
        return b + (b"\0" if len(data) & 1 else b"")

    def lst(kind, body):
        return b"LIST" + struct.pack("<I", len(body) + 4) + kind + body

    name = rules.get("name", "PTHK merged").encode("utf-8")[:255]
    info = lst(b"INFO", ck(b"ifil", struct.pack("<HH", 2, 1)) + ck(b"isng", b"EMU8000\0") +
               ck(b"INAM", name + b"\0" + (b"\0" if (len(name) + 1) & 1 else b"")) +
               ck(b"ICMT", b"Private merge for this machine only. Not for redistribution.\0\0"))
    pdta = lst(b"pdta", ck(b"phdr", b"".join(phdr)) + ck(b"pbag", b"".join(pbag)) + ck(b"pmod", b"".join(pmod)) +
               ck(b"pgen", b"".join(pgen)) + ck(b"inst", b"".join(new_inst)) + ck(b"ibag", b"".join(ibag)) +
               ck(b"imod", b"".join(imod)) + ck(b"igen", b"".join(igen)) + ck(b"shdr", b"".join(new_shdr)))
    sdta_hdr_len = 4 + 8 + len(smpl_out)
    with open(out_path, "wb") as o:
        total = 4 + len(info) + 8 + sdta_hdr_len + len(pdta)
        o.write(b"RIFF" + struct.pack("<I", total) + b"sfbk")
        o.write(info)
        o.write(b"LIST" + struct.pack("<I", sdta_hdr_len) + b"sdta" + b"smpl" + struct.pack("<I", len(smpl_out)))
        o.write(smpl_out)
        o.write(pdta)
    print("presets %d, instruments %d, samples %d, sample data %.1f MB" %
          (len(phdr) - 1, len(new_inst) - 1, len(new_shdr) - 1, len(smpl_out) / 1e6))
    by = {}
    for key, i in chosen:
        by[key] = by.get(key, 0) + 1
    print("presets per font:", by)


if __name__ == "__main__":
    main()
