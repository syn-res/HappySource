"""Non-debugger thread sampler for a running 32-bit (WOW64) process: suspend a thread, read its WOW64 context and
stack, resume. Prints EIP (module+offset) and image return-address candidates per sample.
  python -B thread_sample.py <pid> [samples=5] [interval_s=1.0] [all|main]
The image module is the process's main module; offsets are RVAs."""
import ctypes as C, ctypes.wintypes as W, struct, sys, time

k32 = C.WinDLL('kernel32', use_last_error=True)
psapi = C.WinDLL('psapi')
k32.OpenProcess.restype = W.HANDLE
k32.OpenThread.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
TH32CS_SNAPTHREAD, TH32CS_SNAPMODULE, TH32CS_SNAPMODULE32 = 0x4, 0x8, 0x10


class THREADENTRY32(C.Structure):
    _fields_ = [('dwSize', W.DWORD), ('cntUsage', W.DWORD), ('th32ThreadID', W.DWORD), ('th32OwnerProcessID', W.DWORD),
                ('tpBasePri', C.c_long), ('tpDeltaPri', C.c_long), ('dwFlags', W.DWORD)]


class MODULEENTRY32W(C.Structure):
    _fields_ = [('dwSize', W.DWORD), ('th32ModuleID', W.DWORD), ('th32ProcessID', W.DWORD), ('GlblcntUsage', W.DWORD),
                ('ProccntUsage', W.DWORD), ('modBaseAddr', C.c_void_p), ('modBaseSize', W.DWORD), ('hModule', W.HMODULE),
                ('szModule', C.c_wchar * 256), ('szExePath', C.c_wchar * 260)]


class FSA(C.Structure):
    _fields_ = [('a', C.c_byte * 112)]


class WOW64_CONTEXT(C.Structure):
    _fields_ = [('ContextFlags', W.DWORD), ('Dr', W.DWORD * 5), ('Dr7', W.DWORD), ('Float', FSA)] + \
               [(r, W.DWORD) for r in ('SegGs', 'SegFs', 'SegEs', 'SegDs', 'Edi', 'Esi', 'Ebx', 'Edx', 'Ecx', 'Eax',
                                       'Ebp', 'Eip', 'SegCs', 'EFlags', 'Esp', 'SegSs')] + [('Ext', C.c_byte * 512)]


pid = int(sys.argv[1]); n = int(sys.argv[2]) if len(sys.argv) > 2 else 5
gap = float(sys.argv[3]) if len(sys.argv) > 3 else 1.0; which = sys.argv[4] if len(sys.argv) > 4 else 'main'
hp = k32.OpenProcess(0x0410, False, pid)
snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
mods = []; me = MODULEENTRY32W(); me.dwSize = C.sizeof(me)
ok = k32.Module32FirstW(snap, C.byref(me))
while ok:
    mods.append((me.modBaseAddr or 0, me.modBaseSize, me.szModule)); ok = k32.Module32NextW(snap, C.byref(me))
k32.CloseHandle(snap)
img = mods[0]


def where(a):
    for b, s, nm in mods:
        if b <= a < b + s:
            return f'{nm}+{a - b:x}'
    return hex(a)


def read(a, size):
    buf = C.create_string_buffer(size); got = C.c_size_t()
    k32.ReadProcessMemory(hp, C.c_void_p(a), buf, size, C.byref(got)); return buf.raw[:got.value]


snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
te = THREADENTRY32(); te.dwSize = C.sizeof(te); tids = []
ok = k32.Thread32First(snap, C.byref(te))
while ok:
    if te.th32OwnerProcessID == pid: tids.append(te.th32ThreadID)
    ok = k32.Thread32Next(snap, C.byref(te))
k32.CloseHandle(snap)
if which == 'main': tids = tids[:1]
print(f'pid={pid} image={img[2]} base={img[0]:#x} threads={len(tids)}')
for i in range(n):
    for tid in tids:
        ht = k32.OpenThread(0x0002 | 0x0008 | 0x0040, False, tid)   # SUSPEND_RESUME | GET_CONTEXT | QUERY_INFORMATION
        if not ht: continue
        k32.Wow64SuspendThread(ht); c = WOW64_CONTEXT(); c.ContextFlags = 0x10007
        got = k32.Wow64GetThreadContext(ht, C.byref(c))
        stack = read(c.Esp, 0x2000) if got else b''
        k32.ResumeThread(ht); k32.CloseHandle(ht)
        if not got: continue
        rets = [v - img[0] for (v,) in struct.iter_unpack('<I', stack[:len(stack) // 4 * 4]) if img[0] <= v < img[0] + img[1]]
        print(f'[{i}] tid={tid} eip={where(c.Eip)} esp={c.Esp:#x} img_rets={[hex(r) for r in rets[:14]]}')
    time.sleep(gap)
