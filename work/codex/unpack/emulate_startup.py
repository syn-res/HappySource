"""Emulate only HappyWars startup decoding in Unicorn, never run the game.

The original file is read-only. Windows API calls are limited to documented
GetSystemInfo/VirtualProtect services for decoding; unknown APIs stop execution.
The resulting PE is an analysis copy, not a promise of a runnable executable.
"""
from pathlib import Path
import sys
import struct
import json
import time
import hashlib
from collections import deque, Counter

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE / "deps"))
sys.path.insert(0, str(HERE / "static" / "deps"))
import pefile
from unicorn import Uc, UcError, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UC_HOOK_BLOCK
from unicorn.x86_const import UC_X86_REG_ESP, UC_X86_REG_EIP, UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBP, UC_X86_REG_EFLAGS


def cipher_rounds(v0, v1, total, key, delta, count):
    mask = 0xffffffff
    for _ in range(count):
        v0 = (v0 + (((((v1 << 4) & mask) ^ (v1 >> 5)) + v1) ^ ((total + key[total & 3]) & mask))) & mask
        total = (total + delta) & mask
        v1 = (v1 + (((((v0 << 4) & mask) ^ (v0 >> 5)) + v0) ^ ((total + key[(total >> 11) & 3]) & mask))) & mask
    return v0, v1, total


def main():
    original = (ROOT / "HappyWars.exe").read_bytes()
    pe = pefile.PE(data=original)
    base = pe.OPTIONAL_HEADER.ImageBase
    size = (pe.OPTIONAL_HEADER.SizeOfImage + 0xfff) & ~0xfff
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(base, size)
    uc.mem_write(base, pe.get_memory_mapped_image())
    stack = 0x70000000
    uc.mem_map(stack-0x100000, 0x100000)
    uc.reg_write(UC_X86_REG_ESP, stack-0x100)
    uc.reg_write(UC_X86_REG_EFLAGS, 0x202)
    stubs = 0x60000000
    uc.mem_map(stubs, 0x10000)
    imports = {}
    originals = {}
    index = 0
    for module in pe.DIRECTORY_ENTRY_IMPORT:
        for imp in module.imports:
            addr = stubs + index*16
            index += 1
            name = imp.name.decode() if imp.name else f"ordinal:{imp.ordinal}"
            imports[addr] = (module.dll.decode(), name)
            originals[imp.address] = bytes(uc.mem_read(imp.address, 4))
            uc.mem_write(imp.address, struct.pack("<I", addr))
            uc.mem_write(addr, b"\xcc")
    report = dict(original_sha256=hashlib.sha256(original).hexdigest(), image_base=base,
                  method="Unicorn offline startup emulation; no original process launched",
                  api_calls={}, reached_target=False, status="running")
    recent = deque(maxlen=24)
    api_counts = Counter()
    touched_pages = set()
    write_count = 0
    copy_calls = 0
    copied_bytes = 0
    cipher_calls = 0
    cipher_contexts = []

    def read32(addr):
        return struct.unpack("<I", uc.mem_read(addr, 4))[0]

    def stdcall_return(nargs, value=0):
        esp = uc.reg_read(UC_X86_REG_ESP)
        ret = read32(esp)
        uc.reg_write(UC_X86_REG_EAX, value)
        uc.reg_write(UC_X86_REG_ESP, esp+4*(nargs+1))
        uc.reg_write(UC_X86_REG_EIP, ret)

    def api_hook(machine, address, length, user):
        module, name = imports.get(address, ("?", "?"))
        api_counts[f"{module}!{name}"] += 1
        esp = uc.reg_read(UC_X86_REG_ESP)
        if name == "GetSystemInfo":
            dest = read32(esp+4)
            # SYSTEM_INFO for a 32-bit process: x86, 4K pages, 64K allocation granularity.
            info = struct.pack("<HHIIIIIIIHH", 0, 0, 4096, 0x10000, 0x7ffeffff,
                               1, 1, 586, 65536, 6, 0x3a09)
            uc.mem_write(dest, info)
            stdcall_return(1)
        elif name == "VirtualProtect":
            old = read32(esp+16)
            if old:
                uc.mem_write(old, struct.pack("<I", 0x20))
            stdcall_return(4, 1)
        elif name == "VirtualQuery":
            query, dest, capacity = read32(esp+4), read32(esp+8), read32(esp+12)
            if capacity < 28:
                stdcall_return(3, 0)
                return
            if base <= query < base+size:
                region_start, region_end = base, base+0x1000
                protection = 0x02
                for section in pe.sections:
                    start = base+section.VirtualAddress
                    end = start+((max(section.Misc_VirtualSize, section.SizeOfRawData)+0xfff)&~0xfff)
                    if start <= query < end:
                        region_start, region_end = start, end
                        protection = 0x40 if section.Characteristics & 0x20000000 else 0x04
                        break
                info = struct.pack("<IIIIIII", region_start, base, protection,
                                   region_end-region_start, 0x1000, protection, 0x1000000)
            else:
                start = query & ~0xfff
                end = base if query < base else 0x7fff0000
                info = struct.pack("<IIIIIII", start, 0, 0, max(4096,end-start),
                                   0x10000, 0x01, 0)
            uc.mem_write(dest, info)
            stdcall_return(3, 28)
        else:
            report["status"] = "unsupported_api"
            report["unsupported_api"] = f"{module}!{name}"
            report["unsupported_api_return"] = hex(read32(esp))
            machine.emu_stop()

    target = base + 0xe9aa92

    def target_hook(machine, address, length, user):
        report["reached_target"] = True
        report["target_bytes"] = bytes(machine.mem_read(target, 64)).hex()
        report["status"] = "decoded_startup_target"
        machine.emu_stop()

    def write_hook(machine, access, address, size_write, value, user):
        nonlocal write_count
        write_count += 1
        touched_pages.add(address & ~0xfff)

    def copy_hook(machine, address, length, user):
        # The complete helper was disassembled: a forward byte-copy loop with
        # cdecl arguments (destination, source, count), no calls or side effects.
        nonlocal copy_calls, copied_bytes
        esp = machine.reg_read(UC_X86_REG_ESP)
        ret, dest, src, count = struct.unpack("<IIII", machine.mem_read(esp,16))
        if count > size:
            report["status"] = "copy_length_out_of_bounds"
            report["copy_length"] = count
            machine.emu_stop()
            return
        if count:
            if src < dest < src+count:
                stride = dest-src
                prefix = bytes(machine.mem_read(src, stride))
                data = (prefix*((count+stride-1)//stride))[:count]
            else:
                data = bytes(machine.mem_read(src,count))
            machine.mem_write(dest,data)
            touched_pages.update(range(dest&~0xfff, ((dest+count-1)&~0xfff)+1, 4096))
            machine.reg_write(UC_X86_REG_EAX,(src+count)&0xffffffff)
            machine.reg_write(UC_X86_REG_ECX,(dest+count)&0xffffffff)
        else:
            machine.reg_write(UC_X86_REG_EAX,src)
            machine.reg_write(UC_X86_REG_ECX,src)
        machine.reg_write(UC_X86_REG_EDX,count)
        machine.reg_write(UC_X86_REG_EFLAGS,0x246)
        machine.reg_write(UC_X86_REG_ESP,esp+4)
        machine.reg_write(UC_X86_REG_EIP,ret)
        copy_calls += 1
        copied_bytes += count

    def cipher_hook(machine, address, length, user):
        nonlocal cipher_calls
        ebp = machine.reg_read(UC_X86_REG_EBP)
        current, limit = read32(ebp-0x14), read32(ebp-0x1c)
        if current > limit or limit-current > 4096:
            report["status"] = "unexpected_cipher_round_count"
            machine.emu_stop()
            return
        key = struct.unpack("<IIII", machine.mem_read(read32(ebp-0x18),16))
        delta = read32(ebp-0x20)
        v0,v1,total = read32(ebp-8),read32(ebp-0xc),read32(ebp-4)
        if len(cipher_contexts)<2:
            cipher_contexts.append(dict(key=[hex(x) for x in key],delta=hex(delta),rounds=limit-current))
            print("cipher context:",cipher_contexts[-1],flush=True)
        v0,v1,total = cipher_rounds(v0,v1,total,key,delta,limit-current)
        machine.mem_write(ebp-8,struct.pack("<I",v0))
        machine.mem_write(ebp-0xc,struct.pack("<I",v1))
        machine.mem_write(ebp-4,struct.pack("<I",total))
        machine.mem_write(ebp-0x14,struct.pack("<I",limit))
        machine.reg_write(UC_X86_REG_EIP,0x2dfeda9)
        cipher_calls += 1

    def block_hook(machine, address, length, user):
        recent.append((address, length))

    def invalid_hook(machine, access, address, length, value, user):
        report["invalid_memory"] = dict(access=access, address=hex(address),
                                        length=length, eip=hex(machine.reg_read(UC_X86_REG_EIP)))
        return False

    uc.hook_add(UC_HOOK_CODE, api_hook, begin=stubs, end=stubs+0xffff)
    uc.hook_add(UC_HOOK_CODE, target_hook, begin=target, end=target)
    uc.hook_add(UC_HOOK_CODE, copy_hook, begin=0x11f5cb1, end=0x11f5cb1)
    uc.hook_add(UC_HOOK_CODE, cipher_hook, begin=0x2c92927, end=0x2c92927)
    uc.hook_add(UC_HOOK_MEM_WRITE, write_hook, begin=base, end=base+size-1)
    uc.hook_add(UC_HOOK_BLOCK, block_hook)
    uc.hook_add(UC_HOOK_MEM_INVALID, invalid_hook)
    started = time.monotonic()
    try:
        pc = base+pe.OPTIONAL_HEADER.AddressOfEntryPoint
        for chunk in range(12):
            uc.emu_start(pc, 0, timeout=45_000_000, count=100_000_000)
            pc = uc.reg_read(UC_X86_REG_EIP)
            print(f"emulation chunk {chunk+1}: eip={pc:08x}, image writes={write_count}, "
                  f"elapsed={time.monotonic()-started:.1f}s", flush=True)
            if report["status"] != "running":
                break
    except UcError as error:
        report["status"] = "emulation_error"
        report["error"] = str(error)
    if report["status"] == "running":
        report["status"] = "emulation_budget_reached"
    report["seconds"] = round(time.monotonic()-started, 3)
    report["end_eip"] = hex(uc.reg_read(UC_X86_REG_EIP))
    report["api_calls"] = dict(api_counts)
    report["write_count"] = write_count
    report["copy_calls"] = copy_calls
    report["copied_bytes"] = copied_bytes
    report["cipher_calls"] = cipher_calls
    report["cipher_contexts"] = cipher_contexts
    report["touched_pages"] = len(touched_pages)
    report["recent_blocks"] = [(hex(a), n) for a,n in recent]
    # Undo emulator-only IAT addresses so the analysis file retains original imports.
    for addr, value in originals.items():
        uc.mem_write(addr, value)
    patched = bytearray(original)
    changed = []
    for section in pe.sections:
        raw, n = section.PointerToRawData, section.SizeOfRawData
        data = bytes(uc.mem_read(base+section.VirtualAddress, n))
        previous = original[raw:raw+n]
        differences = sum(a!=b for a,b in zip(data, previous))
        changed.append(dict(name=section.Name.rstrip(b"\0").decode(), rva=section.VirtualAddress,
                            changed_bytes=differences, bytes=n))
        patched[raw:raw+n] = data
    report["sections"] = changed
    out = HERE / "offline"
    out.mkdir(exist_ok=True)
    path = out / "HappyWars.startup-analysis.exe"
    path.write_bytes(patched)
    (out / "HappyWars.mapped-analysis.bin").write_bytes(bytes(uc.mem_read(base,size)))
    report["analysis_copy"] = str(path.relative_to(ROOT))
    report["analysis_sha256"] = hashlib.sha256(patched).hexdigest()
    (out / "emulation_report.json").write_text(json.dumps(report,indent=2)+"\n","utf-8")
    print(json.dumps(report,indent=2), flush=True)


if __name__ == "__main__":
    main()
