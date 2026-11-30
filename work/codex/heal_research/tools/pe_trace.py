"""Read-only, address-preserving x86 evidence from the recovered Happy Wars image.

Byte-search candidates are leads. Instruction alignment and object identity need
manual verification from a function entry before treating a field use as evidence.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "work/codex/unpack/deps"))
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32, CS_OP_MEM

IMAGE = ROOT / "work/codex/unpack/HappyWars.analysis.pe"
blob = IMAGE.read_bytes()
pe = pefile.PE(data=blob, fast_load=True)
BASE = pe.OPTIONAL_HEADER.ImageBase
md = Cs(CS_ARCH_X86, CS_MODE_32)
md.detail = True


def off(rva):
    for s in pe.sections:
        if s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData:
            return s.PointerToRawData + rva - s.VirtualAddress
    return None


def rva(offset):
    for s in pe.sections:
        if s.PointerToRawData <= offset < s.PointerToRawData + s.SizeOfRawData:
            return s.VirtualAddress + offset - s.PointerToRawData
    return None


def exec_ranges():
    for s in pe.sections:
        if s.Characteristics & 0x20000000:
            yield s.PointerToRawData, s.PointerToRawData + s.SizeOfRawData


def refs(va, executable=True):
    needle = struct.pack("<I", va)
    ranges = exec_ranges() if executable else [(0, len(blob))]
    for lo, hi in ranges:
        p = blob.find(needle, lo, hi)
        while p >= 0:
            yield rva(p)
            p = blob.find(needle, p + 1, hi)


def constant(va):
    p = off(va - BASE)
    if p is None or p + 4 > len(blob):
        return ""
    f = struct.unpack_from("<f", blob, p)[0]
    raw = blob[p:p + 80].split(b"\0")[0]
    txt = raw.decode("ascii", "replace") if len(raw) >= 3 and all(32 <= x < 127 for x in raw) else ""
    return f" [f32={f:g}" + (f", text={txt!r}" if txt else "") + "]"


def dis(address, size=256):
    if address >= BASE:
        address -= BASE
    p = off(address)
    if p is None:
        return [f"unmapped RVA {address:#x}"]
    out = []
    for ins in md.disasm(blob[p:p + size], BASE + address):
        note = ""
        for op in ins.operands:
            if op.type == CS_OP_MEM and not op.mem.base and not op.mem.index:
                note += constant(op.mem.disp)
        if ins.mnemonic == "push" and ins.op_str.startswith("0x"):
            note += constant(int(ins.op_str, 16))
        out.append(f"{ins.address - BASE:08x}: {ins.bytes.hex():<30} {ins.mnemonic:8} {ins.op_str}{note}")
    return out


def fields(disp):
    seen = set()
    needle = struct.pack("<i", disp)
    for lo, hi in exec_ranges():
        p = blob.find(needle, lo, hi)
        while p >= 0:
            for start in range(max(lo, p - 8), p):
                ins = next(md.disasm(blob[start:p + 8], BASE + rva(start), count=1), None)
                if ins and start + ins.size >= p + 4 and any(op.type == CS_OP_MEM and op.mem.base and op.mem.disp == disp for op in ins.operands):
                    key = (ins.address, ins.size)
                    if key not in seen:
                        seen.add(key)
                        yield ins.address - BASE, ins.mnemonic, ins.op_str
            p = blob.find(needle, p + 1, hi)


def callers(target):
    if target >= BASE:
        target -= BASE
    for lo, hi in exec_ranges():
        p = blob.find(b"\xe8", lo, hi - 4)
        while p >= 0:
            src = rva(p)
            rel = struct.unpack_from("<i", blob, p + 1)[0]
            if src + 5 + rel == target:
                yield src
            p = blob.find(b"\xe8", p + 1, hi - 4)


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("mode", choices=["dis", "fields", "strings", "callers", "prolog"])
    parser.add_argument("values", nargs="+")
    parser.add_argument("--size", type=int, default=256)
    parser.add_argument("--out", type=Path)
    a = parser.parse_args()
    lines = [f"Image: {IMAGE}", f"SHA256: {hashlib.sha256(blob).hexdigest()}", f"Base: {BASE:#x}"]
    for value in a.values:
        lines.append(f"\n## {a.mode} {value}")
        if a.mode == "dis":
            lines.extend(dis(int(value, 0), a.size))
        elif a.mode == "fields":
            for address, mn, operands in fields(int(value, 0)):
                lines.append(f"RVA {address:#x}: {mn} {operands}")
        elif a.mode == "callers":
            for address in callers(int(value, 0)):
                lines.extend(dis(address, a.size))
        elif a.mode == "prolog":
            address = int(value, 0)
            if address >= BASE:
                address -= BASE
            p = off(address)
            start = blob.rfind(b"\x55\x8b\xec", max(0, p - 8192), p + 1)
            lines.append(f"Nearest prolog candidate: {rva(start):#x}")
            lines.extend(dis(rva(start), a.size))
        else:
            for match in re.finditer(rb"[\x20-\x7e]{3,}", blob):
                text = match.group().decode("ascii")
                if value.lower() in text.lower():
                    addr = rva(match.start())
                    if addr is not None:
                        lines.append(f"RVA {addr:#x} {text!r}: pointer candidates {[hex(x) for x in refs(BASE + addr)]}")
    result = "\n".join(lines) + "\n"
    if a.out:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        a.out.write_text(result, "utf-8")
        print(f"Saved {len(lines)} lines to {a.out}")
    else:
        print(result)


if __name__ == "__main__":
    main()
