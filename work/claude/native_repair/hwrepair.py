"""hwrepair.py (copy of hwcapture2.py) - hwcapture.py plus protection-on-entry. Minimal Win32 debug-API capture tool for 32-bit (WOW64) targets.

Starts a program under DEBUG_ONLY_THIS_PROCESS, waits until the code at each breakpoint RVA matches the expected bytes
(so a self-decoding image is decoded), then arms HARDWARE breakpoints (DR0..DR3; code is never modified). On each hit
it records registers, DR6, the stack, memory at pointer registers, the vtable of ECX, and a return-address chain, then
resumes. A 'poll' list samples memory periodically while the target runs at normal speed (no stepping), for timing.

usage: python hwcapture.py CONFIG.json
CONFIG: {"exe": "...", "args": "...", "cwd": "...", "out": "dir", "module": "name.exe" (default: the exe),
         "timeout_s": 60, "expect_image": "path to analysis PE (optional, for byte checks)",
         "breakpoints": [{"label": "set_fps", "rva": "0x2eab90", "type": "exec"|"write"|"read", "len": 1|2|4,
                          "expect": "hex bytes at rva (optional)", "max_hits": 20,
                          "dump": [{"reg": "ecx", "size": 256}, {"reg": "esp", "size": 1024}]}],
         "poll": [{"label": "step", "rva": "0x1752918", "size": 4, "every_ms": 100}],
         "kill_after_s": 60}
hwcapture2 additions:
  "protect_on_entry": [{"rva": "0x23C5000", "size": "0x10A000", "prot": "0x20"}]
      When the image's entry point is first reached (hardware breakpoint in DR3 armed on the main thread at process
      creation, i.e. after the Windows loader has applied relocations and section protections), each range gets the
      given protection with VirtualProtectEx. Used to let original `.text` -> `.reloc` transfers execute without
      changing any file. User breakpoints are limited to DR0..DR2 when this is used.
  "detach_after_entry": true (hwrepair): detach right after the entry protections / redirect are applied.
  Breakpoints after the two WOW64 loader breakpoints are passed back to the program (protector int 2Dh probes).
  "detach_at_limit": true (hwrepair): in launch mode, detach at kill_after_s instead of killing (protections stay).
  "redirect_entry_rva": "0x..." (optional): after the protections are applied, continue at this RVA instead of the
      stored entry (register change only).
  Every exception is logged with its module-relative address, and for access violations the access type and target
  address (ExceptionInformation[0..1]).
Writes OUT/capture.jsonl (one JSON object per event) and OUT/mem_*.bin. Read-only on the target except debug
registers; the target's files are never touched.
"""
import ctypes as C
import ctypes.wintypes as W
import json, os, struct, sys, time

k32 = C.WinDLL('kernel32', use_last_error=True)
DEBUG_ONLY_THIS_PROCESS = 0x2
CREATE_NEW_CONSOLE = 0x10
DBG_CONTINUE, DBG_EXCEPTION_NOT_HANDLED = 0x00010002, 0x80010001
EXCEPTION_DEBUG_EVENT, CREATE_THREAD_DEBUG_EVENT, CREATE_PROCESS_DEBUG_EVENT = 1, 2, 3
EXIT_THREAD_DEBUG_EVENT, EXIT_PROCESS_DEBUG_EVENT, LOAD_DLL_DEBUG_EVENT = 4, 5, 6
STATUS_BREAKPOINT, STATUS_SINGLE_STEP = 0x80000003, 0x80000004
STATUS_WX86_BREAKPOINT, STATUS_WX86_SINGLE_STEP = 0x4000001F, 0x4000001E
WOW64_CONTEXT_i386 = 0x00010000
WOW64_CONTEXT_FULL = WOW64_CONTEXT_i386 | 0x1 | 0x2 | 0x4   # control, integer, segments
WOW64_CONTEXT_DEBUG = WOW64_CONTEXT_i386 | 0x10
THREAD_ALL = 0x1FFFFF


class STARTUPINFO(C.Structure):
    _fields_ = [('cb', W.DWORD), ('lpReserved', W.LPWSTR), ('lpDesktop', W.LPWSTR), ('lpTitle', W.LPWSTR),
                ('dwX', W.DWORD), ('dwY', W.DWORD), ('dwXSize', W.DWORD), ('dwYSize', W.DWORD),
                ('dwXCountChars', W.DWORD), ('dwYCountChars', W.DWORD), ('dwFillAttribute', W.DWORD),
                ('dwFlags', W.DWORD), ('wShowWindow', W.WORD), ('cbReserved2', W.WORD), ('lpReserved2', C.c_void_p),
                ('hStdInput', W.HANDLE), ('hStdOutput', W.HANDLE), ('hStdError', W.HANDLE)]


class PROCESS_INFORMATION(C.Structure):
    _fields_ = [('hProcess', W.HANDLE), ('hThread', W.HANDLE), ('dwProcessId', W.DWORD), ('dwThreadId', W.DWORD)]


class EXCEPTION_RECORD(C.Structure):
    pass


EXCEPTION_RECORD._fields_ = [('ExceptionCode', W.DWORD), ('ExceptionFlags', W.DWORD),
                             ('ExceptionRecord', C.POINTER(EXCEPTION_RECORD)), ('ExceptionAddress', C.c_void_p),
                             ('NumberParameters', W.DWORD), ('ExceptionInformation', C.c_size_t * 15)]


class EXCEPTION_DEBUG_INFO(C.Structure):
    _fields_ = [('ExceptionRecord', EXCEPTION_RECORD), ('dwFirstChance', W.DWORD)]


class CREATE_PROCESS_DEBUG_INFO(C.Structure):
    _fields_ = [('hFile', W.HANDLE), ('hProcess', W.HANDLE), ('hThread', W.HANDLE), ('lpBaseOfImage', C.c_void_p),
                ('dwDebugInfoFileOffset', W.DWORD), ('nDebugInfoSize', W.DWORD), ('lpThreadLocalBase', C.c_void_p),
                ('lpStartAddress', C.c_void_p), ('lpImageName', C.c_void_p), ('fUnicode', W.WORD)]


class CREATE_THREAD_DEBUG_INFO(C.Structure):
    _fields_ = [('hThread', W.HANDLE), ('lpThreadLocalBase', C.c_void_p), ('lpStartAddress', C.c_void_p)]


class LOAD_DLL_DEBUG_INFO(C.Structure):
    _fields_ = [('hFile', W.HANDLE), ('lpBaseOfDll', C.c_void_p), ('dwDebugInfoFileOffset', W.DWORD),
                ('nDebugInfoSize', W.DWORD), ('lpImageName', C.c_void_p), ('fUnicode', W.WORD)]


class _U(C.Union):
    _fields_ = [('Exception', EXCEPTION_DEBUG_INFO), ('CreateThread', CREATE_THREAD_DEBUG_INFO),
                ('CreateProcessInfo', CREATE_PROCESS_DEBUG_INFO), ('LoadDll', LOAD_DLL_DEBUG_INFO),
                ('_pad', C.c_byte * 160)]


class DEBUG_EVENT(C.Structure):
    _fields_ = [('dwDebugEventCode', W.DWORD), ('dwProcessId', W.DWORD), ('dwThreadId', W.DWORD), ('u', _U)]


class FLOATING_SAVE_AREA(C.Structure):
    _fields_ = [('ControlWord', W.DWORD), ('StatusWord', W.DWORD), ('TagWord', W.DWORD), ('ErrorOffset', W.DWORD),
                ('ErrorSelector', W.DWORD), ('DataOffset', W.DWORD), ('DataSelector', W.DWORD),
                ('RegisterArea', C.c_byte * 80), ('Cr0NpxState', W.DWORD)]


class WOW64_CONTEXT(C.Structure):
    _fields_ = [('ContextFlags', W.DWORD), ('Dr0', W.DWORD), ('Dr1', W.DWORD), ('Dr2', W.DWORD), ('Dr3', W.DWORD),
                ('Dr6', W.DWORD), ('Dr7', W.DWORD), ('FloatSave', FLOATING_SAVE_AREA), ('SegGs', W.DWORD),
                ('SegFs', W.DWORD), ('SegEs', W.DWORD), ('SegDs', W.DWORD), ('Edi', W.DWORD), ('Esi', W.DWORD),
                ('Ebx', W.DWORD), ('Edx', W.DWORD), ('Ecx', W.DWORD), ('Eax', W.DWORD), ('Ebp', W.DWORD),
                ('Eip', W.DWORD), ('SegCs', W.DWORD), ('EFlags', W.DWORD), ('Esp', W.DWORD), ('SegSs', W.DWORD),
                ('ExtendedRegisters', C.c_byte * 512)]


REGS = ('Eax', 'Ebx', 'Ecx', 'Edx', 'Esi', 'Edi', 'Ebp', 'Esp', 'Eip', 'EFlags')
k32.WaitForDebugEvent.argtypes = [C.POINTER(DEBUG_EVENT), W.DWORD]
k32.ContinueDebugEvent.argtypes = [W.DWORD, W.DWORD, W.DWORD]
k32.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
k32.Wow64GetThreadContext.argtypes = [W.HANDLE, C.POINTER(WOW64_CONTEXT)]
k32.Wow64SetThreadContext.argtypes = [W.HANDLE, C.POINTER(WOW64_CONTEXT)]
k32.SuspendThread.argtypes = k32.ResumeThread.argtypes = [W.HANDLE]
k32.GetFinalPathNameByHandleW.argtypes = [W.HANDLE, W.LPWSTR, W.DWORD, W.DWORD]
k32.TerminateProcess.argtypes = [W.HANDLE, W.UINT]
k32.DebugActiveProcess.argtypes = k32.DebugActiveProcessStop.argtypes = [W.DWORD]
k32.DebugSetProcessKillOnExit.argtypes = [W.BOOL]
k32.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
k32.OpenProcess.restype = W.HANDLE
k32.VirtualProtectEx.argtypes = [W.HANDLE, C.c_void_p, C.c_size_t, W.DWORD, C.POINTER(W.DWORD)]


class PROCESSENTRY32W(C.Structure):
    _fields_ = [('dwSize', W.DWORD), ('cntUsage', W.DWORD), ('th32ProcessID', W.DWORD), ('th32DefaultHeapID', C.c_size_t),
                ('th32ModuleID', W.DWORD), ('cntThreads', W.DWORD), ('th32ParentProcessID', W.DWORD),
                ('pcPriClassBase', C.c_long), ('dwFlags', W.DWORD), ('szExeFile', W.WCHAR * 260)]


k32.CreateToolhelp32Snapshot.argtypes = [W.DWORD, W.DWORD]
k32.Process32FirstW.argtypes = k32.Process32NextW.argtypes = [W.HANDLE, C.c_void_p]
k32.CloseHandle.argtypes = [W.HANDLE]


def find_pid(name, wait_s):
    """Wait up to wait_s for a process with this exe name (for attaching after a launcher starts it)."""
    k32.CreateToolhelp32Snapshot.restype = W.HANDLE
    end = time.time() + wait_s
    while time.time() < end:
        snap = k32.CreateToolhelp32Snapshot(0x2, 0)
        e = PROCESSENTRY32W(); e.dwSize = C.sizeof(e)
        ok = k32.Process32FirstW(snap, C.byref(e))
        while ok:
            if e.szExeFile.lower() == name.lower():
                k32.CloseHandle(snap); return e.th32ProcessID
            ok = k32.Process32NextW(snap, C.byref(e))
        k32.CloseHandle(snap); time.sleep(0.02)
    raise SystemExit(f'no process {name} within {wait_s} s')


class Capture:
    def __init__(self, cfg):
        self.cfg = cfg
        self.out = cfg['out']
        os.makedirs(self.out, exist_ok=True)
        self.log = open(os.path.join(self.out, 'capture.jsonl'), 'w', encoding='utf-8')
        self.threads, self.base, self.hproc = {}, None, None
        self.module = (cfg.get('module') or os.path.basename(cfg['exe'])).lower()
        self.protect = cfg.get('protect_on_entry', [])
        bps = cfg.get('breakpoints') or []
        if isinstance(bps, dict): bps = [bps]   # PowerShell's ConvertTo-Json writes a one-item list as an object
        self.bps = bps[:3 if self.protect else 4]
        self.entry = None
        self.entry_done = not self.protect
        for i, b in enumerate(self.bps):
            b['slot'], b['hits'], b['rva_i'] = i, 0, int(b['rva'], 16)
        self.armed = False
        self.polls = [dict(p, rva_i=int(p['rva'], 16), next=0.0) for p in cfg.get('poll', [])]
        self.dumps = 0
        self.loader_bps = {}
        self.detach_pending = False

    def emit(self, **ev):
        ev['t'] = round(time.time() - self.t0, 4)
        self.log.write(json.dumps(ev) + '\n'); self.log.flush()

    def read(self, addr, size):
        buf = C.create_string_buffer(size); got = C.c_size_t()
        ok = k32.ReadProcessMemory(self.hproc, C.c_void_p(addr), buf, size, C.byref(got))
        return buf.raw[:got.value] if ok else b''

    def ctx(self, h, flags):
        c = WOW64_CONTEXT(); c.ContextFlags = flags
        if not k32.Wow64GetThreadContext(h, C.byref(c)):
            return None
        return c

    def code_ready(self):
        for b in self.bps:
            exp = b.get('expect')
            if exp and b['type'] == 'exec':
                want = bytes.fromhex(exp)
                if self.read(self.base + b['rva_i'], len(want)) != want:
                    return False
        return True

    def arm_thread(self, h):
        c = self.ctx(h, WOW64_CONTEXT_DEBUG)
        if c is None:
            return False
        dr7 = 0
        for b in self.bps:
            addr = (self.base + b['rva_i']) if b.get('absolute') is None else int(b['absolute'], 16)
            setattr(c, f"Dr{b['slot']}", addr)
            rw = {'exec': 0, 'write': 1, 'read': 3}[b['type']]
            ln = {1: 0, 2: 1, 4: 3, 8: 2}[b.get('len', 1) if b['type'] != 'exec' else 1]
            dr7 |= 1 << (2 * b['slot'])
            dr7 |= (rw | (ln << 2)) << (16 + 4 * b['slot'])
        if not self.entry_done and self.entry is not None:
            c.Dr3 = self.entry
            dr7 |= 1 << 6          # L3, exec, len 1
        c.Dr7 = dr7; c.ContextFlags = WOW64_CONTEXT_DEBUG
        return bool(k32.Wow64SetThreadContext(h, C.byref(c)))

    def on_entry(self, tid, h):
        """Entry point reached: apply the configured protections, disarm DR3, let the entry instruction run."""
        results = []
        for r in self.protect:
            old = W.DWORD()
            ok = k32.VirtualProtectEx(self.hproc, C.c_void_p(self.base + int(r['rva'], 16)), int(r['size'], 16),
                                      int(r['prot'], 16), C.byref(old))
            results.append(dict(rva=r['rva'], size=r['size'], prot=r['prot'], ok=bool(ok), old=hex(old.value),
                                error=0 if ok else C.get_last_error()))
        self.entry_done = True
        if self.cfg.get('detach_after_entry'):
            self.detach_pending = True   # leave right after the recipe; the program then runs without a debugger
        c = self.ctx(h, WOW64_CONTEXT_FULL | WOW64_CONTEXT_DEBUG)
        self.emit(kind='entry', tid=tid, eip_rva=hex(c.Eip - self.base) if c else None, protect=results)
        if c:
            c.Dr6 = 0
            c.Dr7 &= ~(3 << 6)
            c.EFlags |= 0x10000
            if self.cfg.get('redirect_entry_rva'):   # start somewhere else than the stored entry (memory only)
                c.Eip = self.base + int(self.cfg['redirect_entry_rva'], 16)
                self.emit(kind='redirect', eip_rva=self.cfg['redirect_entry_rva'])
            c.ContextFlags = WOW64_CONTEXT_FULL | WOW64_CONTEXT_DEBUG
            k32.Wow64SetThreadContext(h, C.byref(c))

    def arm_all(self):
        n = 0
        for tid, h in self.threads.items():
            k32.SuspendThread(h)
            n += self.arm_thread(h)
            k32.ResumeThread(h)
        self.armed = True
        self.emit(kind='armed', threads=len(self.threads), ok=n, base=hex(self.base))

    def chain(self, esp):
        """Return-address candidates on the stack that point into the module's code (heuristic, labelled)."""
        raw = b''
        addr = esp
        while len(raw) < 0x800:   # page by page: a read that crosses the stack top would fail as a whole
            chunk = self.read(addr, min(0x1000 - (addr & 0xFFF), 0x800 - len(raw)))
            if not chunk:
                break
            raw += chunk; addr += len(chunk)
        lo, hi = self.base, self.base + self.cfg.get('image_size', 0x4000000)
        out = []
        for i in range(0, len(raw) - 3, 4):
            v = struct.unpack_from('<I', raw, i)[0]
            if lo <= v < hi:
                out.append((hex(esp + i), hex(v - self.base)))
            if len(out) >= 24:
                break
        return out

    def on_hit(self, tid, h):
        c = self.ctx(h, WOW64_CONTEXT_FULL | WOW64_CONTEXT_DEBUG)
        if c is None:
            return
        hit = [b for b in self.bps if c.Dr6 & (1 << b['slot'])]
        regs = {r.lower(): c.__getattribute__(r) for r in REGS}
        for b in hit:
            b['hits'] += 1
            ev = dict(kind='hit', label=b['label'], tid=tid, n=b['hits'], eip_rva=hex(c.Eip - self.base),
                      regs={k: hex(v) for k, v in regs.items()}, dr6=hex(c.Dr6))
            for d in b.get('dump', []):
                addr = regs[d['reg']] + d.get('off', 0)
                data = self.read(addr, d['size'])
                name = f"mem_{b['label']}_{b['hits']}_{d['reg']}.bin"
                open(os.path.join(self.out, name), 'wb').write(data)
                ev.setdefault('dumps', []).append(dict(reg=d['reg'], addr=hex(addr), size=len(data), file=name))
                if d['reg'] == 'ecx' and len(data) >= 4:
                    vt = struct.unpack_from('<I', data)[0]
                    vdata = self.read(vt, 0x40)
                    ev['ecx_vtable'] = hex(vt - self.base) if self.base <= vt < self.base + 0x4000000 else hex(vt)
                    ev['ecx_vtable_slots'] = [hex(x - self.base) for x in struct.unpack(f'<{len(vdata)//4}I', vdata)]
            ev['stack_chain'] = self.chain(c.Esp)
            self.emit(**ev)
        # clear DR6; for exec breakpoints set RF so the instruction runs once; disarm slots past max_hits
        c.Dr6 = 0
        if any(b['type'] == 'exec' for b in hit):
            c.EFlags |= 0x10000
        for b in hit:
            if b['hits'] >= b.get('max_hits', 20):
                c.Dr7 &= ~(3 << (2 * b['slot']))
        c.ContextFlags = WOW64_CONTEXT_FULL | WOW64_CONTEXT_DEBUG
        k32.Wow64SetThreadContext(h, C.byref(c))

    def poll(self):
        now = time.time() - self.t0
        for p in self.polls:
            if now >= p['next']:
                p['next'] = now + p.get('every_ms', 100) / 1000.0
                data = self.read(self.base + p['rva_i'], p.get('size', 4))
                self.emit(kind='poll', label=p['label'], hex=data.hex(),
                          f32=struct.unpack('<f', data[:4])[0] if len(data) >= 4 else None)

    def sample(self):
        """Sampling (cfg sample_at_s): suspend each thread, log EIP and image return addresses on its stack."""
        now = time.time() - self.t0
        while self.samples and now >= self.samples[0]:
            self.samples.pop(0)
            for tid, h in list(self.threads.items()):
                k32.SuspendThread(h)
                c = self.ctx(h, WOW64_CONTEXT_FULL)
                if c is not None:
                    inimg = self.base <= c.Eip < self.base + self.cfg.get('image_size', 0x4000000)
                    self.emit(kind='sample', tid=tid, eip=hex(c.Eip),
                              eip_rva=hex(c.Eip - self.base) if inimg else None, esp=hex(c.Esp),
                              stack_chain=self.chain(c.Esp))
                k32.ResumeThread(h)

    def run(self):
        self.samples = sorted(self.cfg.get('sample_at_s', []))
        if self.cfg.get('attach_name'):   # attach to a process another program (the launcher) started
            pid = find_pid(self.cfg['attach_name'], self.cfg.get('attach_wait_s', 120))
            if not k32.DebugActiveProcess(pid):
                raise OSError(C.get_last_error(), 'DebugActiveProcess')
            k32.DebugSetProcessKillOnExit(False)   # detaching / ending the capture must not kill the game
            self.pid = pid
            self.hproc = k32.OpenProcess(0x1F0FFF, False, pid)
        else:
            si = STARTUPINFO(); si.cb = C.sizeof(si); pi = PROCESS_INFORMATION()
            cmd = f'"{self.cfg["exe"]}" {self.cfg.get("args", "")}'
            if not k32.CreateProcessW(None, C.create_unicode_buffer(cmd), None, None, False,
                                      DEBUG_ONLY_THIS_PROCESS | CREATE_NEW_CONSOLE, None, self.cfg.get('cwd'),
                                      C.byref(si), C.byref(pi)):
                raise OSError(C.get_last_error(), 'CreateProcessW')
            self.hproc, self.pid = pi.hProcess, pi.dwProcessId
            if self.cfg.get('detach_at_limit'):   # the time limit detaches instead of killing (interactive tests)
                k32.DebugSetProcessKillOnExit(False)
        self.t0 = time.time()
        ev = DEBUG_EVENT()
        deadline = self.t0 + self.cfg.get('kill_after_s', 60)
        alive = True
        while alive:
            if time.time() > deadline:
                if self.cfg.get('attach_name') or self.cfg.get('detach_at_limit'):   # detach, leave the game running
                    self.emit(kind='detach', reason='time limit')
                    for h in self.threads.values():   # clear debug registers first
                        c = self.ctx(h, WOW64_CONTEXT_DEBUG)
                        if c: c.Dr7 = 0; c.ContextFlags = WOW64_CONTEXT_DEBUG; k32.Wow64SetThreadContext(h, C.byref(c))
                    k32.DebugActiveProcessStop(self.pid)
                    break
                self.emit(kind='kill', reason='time limit')
                k32.TerminateProcess(self.hproc, 0xDEAD)
                deadline = float('inf')
            if not k32.WaitForDebugEvent(C.byref(ev), 50):
                if self.base and not self.armed and self.code_ready():
                    self.arm_all()
                if self.armed:
                    self.poll()
                if self.base and self.samples:
                    self.sample()
                continue
            status = DBG_CONTINUE
            code = ev.dwDebugEventCode
            if code == CREATE_PROCESS_DEBUG_EVENT:
                info = ev.u.CreateProcessInfo
                self.threads[ev.dwThreadId] = info.hThread
                self.base = info.lpBaseOfImage
                self.entry = info.lpStartAddress
                self.emit(kind='process', base=hex(self.base), tid=ev.dwThreadId,
                          entry_rva=hex(self.entry - self.base) if self.entry else None)
                if not self.entry_done and self.entry:
                    self.arm_thread(info.hThread)
            elif code == CREATE_THREAD_DEBUG_EVENT:
                self.threads[ev.dwThreadId] = ev.u.CreateThread.hThread
                if self.armed:
                    self.arm_thread(ev.u.CreateThread.hThread)
            elif code == EXIT_THREAD_DEBUG_EVENT:
                self.threads.pop(ev.dwThreadId, None)
            elif code == LOAD_DLL_DEBUG_EVENT:
                info = ev.u.LoadDll
                name = C.create_unicode_buffer(520)
                if info.hFile and k32.GetFinalPathNameByHandleW(info.hFile, name, 520, 0):
                    self.emit(kind='dll', base=hex(info.lpBaseOfDll or 0), path=name.value[-120:])
            elif code == EXCEPTION_DEBUG_EVENT:
                rec = ev.u.Exception.ExceptionRecord
                ec = rec.ExceptionCode
                if ec in (STATUS_SINGLE_STEP, STATUS_WX86_SINGLE_STEP) and ev.dwThreadId in self.threads:
                    h = self.threads[ev.dwThreadId]
                    c = self.ctx(h, WOW64_CONTEXT_DEBUG | WOW64_CONTEXT_FULL)
                    if c is not None and not self.entry_done and (c.Dr6 & 8) and c.Eip == self.entry:
                        self.on_entry(ev.dwThreadId, h)
                    else:
                        self.on_hit(ev.dwThreadId, h)
                elif ec in (STATUS_BREAKPOINT, STATUS_WX86_BREAKPOINT) and self.loader_bps.get(ec, 0) < 1:
                    self.loader_bps[ec] = self.loader_bps.get(ec, 0) + 1   # the WOW64 loader breakpoints (one each)
                elif ec in (STATUS_BREAKPOINT, STATUS_WX86_BREAKPOINT):
                    # any later breakpoint belongs to the program (e.g. the protector's `int 2Dh` probe at 2855D58):
                    # hand it back so its own SEH runs as without a debugger. Swallowing it resumes one byte late.
                    status = DBG_EXCEPTION_NOT_HANDLED
                    a = rec.ExceptionAddress or 0
                    self.emit(kind='program_breakpoint', code=hex(ec), addr=hex(a),
                              rva=hex(a - self.base) if self.base and self.base <= a < self.base + 0x4000000 else None,
                              first=ev.u.Exception.dwFirstChance)
                else:
                    status = DBG_EXCEPTION_NOT_HANDLED
                    a = rec.ExceptionAddress or 0
                    info = [hex(rec.ExceptionInformation[i]) for i in range(min(rec.NumberParameters, 2))]
                    extra = {}
                    h = self.threads.get(ev.dwThreadId)
                    if h is not None and ev.u.Exception.dwFirstChance:
                        c = self.ctx(h, WOW64_CONTEXT_FULL)
                        if c is not None:
                            extra = dict(regs={r.lower(): hex(getattr(c, r)) for r in REGS}, stack_chain=self.chain(c.Esp))
                    self.emit(kind='exception', code=hex(ec), addr=hex(a),
                              rva=hex(a - self.base) if self.base and self.base <= a < self.base + 0x4000000 else None,
                              info=info, first=ev.u.Exception.dwFirstChance, **extra)
                if self.base and not self.armed and self.code_ready():
                    self.arm_all()
            elif code == EXIT_PROCESS_DEBUG_EVENT:
                self.emit(kind='exit', tid=ev.dwThreadId, code=hex(C.cast(C.byref(ev.u), C.POINTER(W.DWORD)).contents.value))
                alive = False
            k32.ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, status)
            if self.detach_pending:
                self.emit(kind='detach', reason='after entry')
                for h in self.threads.values():   # clear debug registers first
                    c = self.ctx(h, WOW64_CONTEXT_DEBUG)
                    if c: c.Dr7 = 0; c.ContextFlags = WOW64_CONTEXT_DEBUG; k32.Wow64SetThreadContext(h, C.byref(c))
                k32.DebugSetProcessKillOnExit(False)
                k32.DebugActiveProcessStop(self.pid)
                break
        if self.detach_pending and self.cfg.get('wait_after_detach_s'):   # validation: exit code of the detached program
            k32.WaitForSingleObject(self.hproc, int(self.cfg['wait_after_detach_s'] * 1000))
            code = W.DWORD(); k32.GetExitCodeProcess(self.hproc, C.byref(code))
            self.emit(kind='detached_exit', code=hex(code.value))
        self.log.close()
        return {b['label']: b['hits'] for b in self.bps}


if __name__ == '__main__':
    cfg = json.load(open(sys.argv[1], encoding='utf-8'))
    print(json.dumps(Capture(cfg).run()))
