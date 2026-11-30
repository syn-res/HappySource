"""Find strings and their code references in Codex's analysis image, and disassemble around them. Read-only.

Usage: python xref.py STRING [--before N] [--after N]     (ASCII; also tries UTF-16LE)
       python xref.py --dis RVA [--count N]
"""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "deps"))
import capstone  # noqa: E402
import pefile  # noqa: E402

IMAGE = HERE.parents[2] / "work/codex/unpack/HappyWars.analysis.pe"
pe = pefile.PE(str(IMAGE), fast_load=True)
BASE = pe.OPTIONAL_HEADER.ImageBase
data = IMAGE.read_bytes()
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)


def rva_to_off(rva):
    for s in pe.sections:
        if s.VirtualAddress <= rva < s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData):
            return s.PointerToRawData + rva - s.VirtualAddress
    return None


def off_to_rva(off):
    for s in pe.sections:
        if s.PointerToRawData <= off < s.PointerToRawData + s.SizeOfRawData:
            return s.VirtualAddress + off - s.PointerToRawData
    return None


def exec_ranges():
    for s in pe.sections:
        if s.Characteristics & 0x20000000:
            yield s.PointerToRawData, s.PointerToRawData + s.SizeOfRawData


def dis(rva, count=40, before=0):
    off = rva_to_off(rva - before)
    code = data[off:off + count * 8]
    out = []
    for ins in md.disasm(code, BASE + rva - before):
        out.append(f"  {ins.address:08x} (RVA {ins.address - BASE:07x})  {ins.mnemonic:6s} {ins.op_str}")
        if len(out) >= count:
            break
    return "\n".join(out)


def xrefs(va):
    needle = struct.pack("<I", va)
    for lo, hi in exec_ranges():
        pos = data.find(needle, lo, hi)
        while pos >= 0:
            yield off_to_rva(pos)
            pos = data.find(needle, pos + 1, hi)


def main():
    args = sys.argv[1:]
    if args[0] == "--dis":
        rva = int(args[1], 16)
        count = int(args[args.index("--count") + 1]) if "--count" in args else 40
        print(dis(rva, count))
        return
    text = args[0]
    before = int(args[args.index("--before") + 1]) if "--before" in args else 24
    after = int(args[args.index("--after") + 1]) if "--after" in args else 40
    for enc in ("ascii", "utf-16le"):
        needle = text.encode(enc)
        pos = data.find(needle)
        while pos >= 0:
            rva = off_to_rva(pos)
            if rva is not None:
                va = BASE + rva
                refs = list(xrefs(va))
                print(f"{enc} string at RVA {rva:#x} (VA {va:#x}): {len(refs)} code refs")
                for r in refs[:6]:
                    print(f" ref at RVA {r:#x}")
                    print(dis(r - 1, after, before=before))
            pos = data.find(needle, pos + 1)


if __name__ == "__main__":
    main()
