"""Extract the embedded D3D9 shader blobs (version tokens FFFE0300 / FFFF0300) that use gMatrixTextureAnim and
disassemble them with the system d3dcompiler_47 (D3DDisassemble). Output: output/shaders/*.bin, *.asm. Run from root."""
import sys, struct, re, ctypes, hashlib
from pathlib import Path
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
out = Path(__file__).parent / 'output' / 'shaders'; out.mkdir(parents=True, exist_ok=True)
d3d = ctypes.WinDLL('d3dcompiler_47.dll')
class Blob(ctypes.Structure): pass
def disasm(code):
    pb = ctypes.c_void_p()
    hr = d3d.D3DDisassemble(code, len(code), 0, None, ctypes.byref(pb))
    if hr != 0: return f'D3DDisassemble failed {hr & 0xffffffff:#x}'
    vt = ctypes.cast(ctypes.cast(pb, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    ptr = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(vt[3])(pb)
    size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(vt[4])(pb)
    return ctypes.string_at(ptr, size).decode('ascii', 'replace')
for s in pe.sections:
    if s.Name.rstrip(b'\0') != b'.rdata': continue
    d = s.get_data()
    for m in re.finditer(rb'\x00\x03[\xfe\xff]\xff', d):
        start = m.start()
        # blob ends at the END token 0x0000FFFF
        end = d.find(b'\xff\xff\x00\x00', start)
        while end >= 0 and (end - start) % 4: end = d.find(b'\xff\xff\x00\x00', end + 1)
        if end < 0 or end - start > 0x20000: continue
        code = d[start:end + 4]
        if b'gMatrixTextureAnim' not in code: continue
        rva = s.VirtualAddress + start
        name = f'{rva:07x}'
        (out / (name + '.bin')).write_bytes(code)
        text = disasm(code)
        (out / (name + '.asm')).write_text(text, 'utf-8')
        print(name, len(code), hashlib.sha256(code).hexdigest()[:16], 'gMatrixTextureAnim2' in text)
