"""Guest-side: copy the launcher handoff payload out of the live parent process (read only).
  python -B read_handoff.py <parent_pid> <address_hex> <size_hex> <out.bin>
Prints the parent's image name, the byte count and SHA-256 of the payload, and a redacted structure summary
(the payload carries the user's session ticket; it is written only to <out.bin>, never printed)."""
import ctypes as C, hashlib, sys
from ctypes import wintypes as W

k32 = C.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.QueryFullProcessImageNameW.argtypes = [W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD)]
pid, addr, size, out = int(sys.argv[1]), int(sys.argv[2], 16), int(sys.argv[3], 16), sys.argv[4]
h = k32.OpenProcess(0x0010 | 0x1000, False, pid)   # PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION
if not h:
    sys.exit(f'OpenProcess failed {C.get_last_error()}')
name = C.create_unicode_buffer(520); n = W.DWORD(520)
k32.QueryFullProcessImageNameW(h, 0, name, C.byref(n))
buf = C.create_string_buffer(size); got = C.c_size_t()
ok = k32.ReadProcessMemory(h, addr, buf, size, C.byref(got))
data = buf.raw[:got.value]
print(f'parent={name.value} ok={ok} read={got.value} sha256={hashlib.sha256(data).hexdigest()}')
open(out, 'wb').write(data)
print('head4=', data[:4], 'printable_ratio=%.2f' % (sum(32 <= c < 127 for c in data) / max(1, len(data))))
