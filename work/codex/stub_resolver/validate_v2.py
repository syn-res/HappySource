"""Focused regression, bounded ORIGINAL-x86 checks and input integrity for v2."""
from contextlib import redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import unittest

import advanced
import compare_v2
import resolver as r
from validate import digest

HERE = Path(__file__).resolve().parent
OUT = HERE / "output/v2"


def native_checks(image):
    sys.path.insert(0, str(r.ROOT / "work/codex/unpack/static/deps"))
    from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
    from unicorn import x86_const as ux
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(image.base, (image.pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095)
    uc.mem_write(image.base, image.pe.get_memory_mapped_image())
    region = 0x50000000
    uc.mem_map(region,0x10000)
    stack, record, stop = region+0xf000, region+0x2000, region+0x100
    cases = {int.from_bytes(image.read(0x7A936C+4*i,4),"little")-image.base for i in range(17)}
    allowed_cases = cases | {0x7A9366}
    state = dict(mode="switch", hit=None, instructions=0, call_returns=[])

    def hook(machine,address,size,user):
        state["instructions"] += 1
        offset=address-image.base
        if state["mode"]=="switch":
            if offset in allowed_cases:
                state["hit"]=offset
                machine.emu_stop()
                return
            if not 0x7A9160 <= offset <= 0x7A9187:
                raise RuntimeError(f"Unexpected factory control transfer {address:#x}")
        else:
            if address==stop:
                state["hit"]="returned"
                machine.emu_stop()
                return
            if offset in (0x5F4D5C,0x5F4D6B):
                state["call_returns"].append(offset)
            if not any(lo<=offset<=hi for lo,hi in [(0x5F4D40,0x5F4D8B),(0x5F4AC0,0x5F4AFB),(0x5F4B00,0x5F4B27)]):
                raise RuntimeError(f"Unexpected helper control transfer {address:#x}")
    uc.hook_add(UC_HOOK_CODE,hook)
    results=[]
    for index in range(18):
        state.update(mode="switch",hit=None,instructions=0)
        uc.mem_write(stack,struct.pack("<IIII",stop,record,0,0))
        uc.mem_write(record,struct.pack("<II",0,index))
        uc.reg_write(ux.UC_X86_REG_ESP,stack)
        uc.reg_write(ux.UC_X86_REG_EBP,0)
        uc.reg_write(ux.UC_X86_REG_EFLAGS,2)
        uc.emu_start(image.base+0x7A9160,0,count=100)
        expected=int.from_bytes(image.read(0x7A936C+4*index,4),"little")-image.base if index<17 else 0x7A9366
        assert state["hit"]==expected,(index,state,expected)
        results.append(dict(kind="original_effect_switch",input_type=index,target_rva=hex(expected),instructions=state["instructions"],passed=True))
    state.update(mode="helper",hit=None,instructions=0,call_returns=[])
    uc.mem_write(stack,struct.pack("<II",stop,0))
    uc.reg_write(ux.UC_X86_REG_ESP,stack)
    uc.reg_write(ux.UC_X86_REG_EBP,0)
    uc.reg_write(ux.UC_X86_REG_EFLAGS,2)
    uc.emu_start(image.base+0x5F4D40,0,count=200)
    assert state["hit"]=="returned" and state["call_returns"]==[0x5F4D5C,0x5F4D6B],state
    results.append(dict(kind="original_helper_null_argument",call_return_rvas=[hex(x) for x in state["call_returns"]],
                        instructions=state["instructions"],passed=True))
    return dict(method="Unicorn 2.1.4, original recovered x86 instructions, no helper stubs",passed=len(results),cases=results,
                limitations=["Only factory dispatch up to each case entry and one null-argument helper path execute.",
                             "No original startup, DLL, effects renderer, UI or match loop executes.",
                             "Unexpected control transfers raise; per-case instruction caps are 100/200."])


def main():
    OUT.mkdir(parents=True,exist_ok=True)
    image=r.Image()
    stream=io.StringIO()
    suite=unittest.defaultTestLoader.discover(str(HERE),pattern="test_*.py")
    result=unittest.TextTestRunner(stream=stream,verbosity=2).run(suite)
    (OUT/"tests.log").write_text(stream.getvalue(),"utf-8")
    native=native_checks(image)
    (OUT/"native_execution.json").write_text(json.dumps(native,indent=2)+"\n","utf-8")
    with (OUT/"comparison_run.log").open("w",encoding="utf-8") as log,redirect_stdout(log):
        compare_v2.main()
    audit=json.loads((r.ROOT/"docs/EDITABILITY_AUDIT.json").read_text("utf-8"))
    failures=[]
    for row in audit["data_source_manifest"]:
        if digest(r.ROOT/row["path"])!=row["source_sha256"]:failures.append(row["path"])
    for row in audit["binary_reference"]:
        if digest(r.ROOT/row["path"])!=row["sha256"]:failures.append(row["path"])
    report=dict(image_sha256=image.sha256,resolver_sha256=digest(Path(r.__file__)),advanced_sha256=digest(Path(advanced.__file__)),
                tests=result.testsRun,failures=len(result.failures),errors=len(result.errors),native_execution_cases=native["passed"],
                data_files_checked=len(audit["data_source_manifest"]),reference_binaries_checked=len(audit["binary_reference"]),
                original_hash_failures=failures,passed=result.wasSuccessful() and not failures)
    (OUT/"validation.json").write_text(json.dumps(report,indent=2)+"\n","utf-8")
    print(json.dumps(report,indent=2))
    raise SystemExit(0 if report["passed"] else 1)


if __name__=="__main__":
    main()
