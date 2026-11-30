"""Address-preserving static resolver for the Happy Wars PC 1.70 analysis PE.

Never executes the client. Unknown indirect transfers remain unresolved.
The scan command returns byte-search CANDIDATES, not established function entries.
"""
from __future__ import annotations

import argparse
from collections import Counter, deque
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "work/codex/unpack/deps"))
import capstone as cs
from capstone import x86_const as x86
import pefile

CANONICAL = ROOT / "work/codex/unpack/HappyWars.analysis.pe"
SHA256 = "67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa"
MASK = 0xffffffff


class Image:
    def __init__(self, path=CANONICAL):
        self.path = Path(path).resolve()
        self.data = self.path.read_bytes()
        self.sha256 = hashlib.sha256(self.data).hexdigest()
        if self.sha256 != SHA256:
            raise ValueError(f"Not the canonical recovered PC 1.70 image: {self.sha256}")
        self.pe = pefile.PE(data=self.data, fast_load=True)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        if self.base != 0x10000000 or self.pe.FILE_HEADER.Machine != 0x14c:
            raise ValueError("Expected fixed-base PE32 x86 analysis image")
        self.sections = self.pe.sections
        self.code = [s for s in self.sections if s.Characteristics & 0x20000000]
        if len(self.code) != 2:
            raise ValueError("Expected two executable sections")
        self.md = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
        self.md.detail = True
        self.cache = {}

    def rva(self, address):
        return address - self.base if address >= self.base else address

    def section(self, rva):
        return next((s for s in self.sections if s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData), None)

    def executable(self, rva):
        s = self.section(rva)
        return bool(s and s.Characteristics & 0x20000000)

    def protector(self, rva):
        s = self.code[1]
        return s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData

    def offset(self, rva):
        s = self.section(rva)
        if s is None:
            raise ValueError(f"RVA has no raw bytes: {rva:#x}")
        return s.PointerToRawData + rva - s.VirtualAddress

    def read(self, rva, size):
        s = self.section(rva)
        if not s or rva + size > s.VirtualAddress + s.SizeOfRawData:
            raise ValueError(f"Read crosses raw section boundary: {rva:#x}, {size}")
        p = self.offset(rva)
        return self.data[p:p + size]

    def instruction(self, rva):
        if rva not in self.cache:
            if len(self.cache) > 20000:
                self.cache.clear()
            if not self.executable(rva):
                return None
            s = self.section(rva)
            n = min(15, s.VirtualAddress + s.SizeOfRawData - rva)
            self.cache[rva] = next(self.md.disasm(self.read(rva, n), self.base + rva, count=1), None)
        return self.cache[rva]


@dataclass(frozen=True)
class StackAddress:
    offset: int


REGS = {x86.X86_REG_EAX: "eax", x86.X86_REG_EBX: "ebx", x86.X86_REG_ECX: "ecx",
        x86.X86_REG_EDX: "edx", x86.X86_REG_ESI: "esi", x86.X86_REG_EDI: "edi",
        x86.X86_REG_EBP: "ebp", x86.X86_REG_ESP: "esp"}
ALIASES = {}
for full, names in {"eax": ["al", "ah", "ax"], "ebx": ["bl", "bh", "bx"],
                    "ecx": ["cl", "ch", "cx"], "edx": ["dl", "dh", "dx"],
                    "esp": ["sp"], "ebp": ["bp"], "esi": ["si"], "edi": ["di"]}.items():
    ALIASES.update({name: full for name in names})
ALIAS_IDS = {getattr(x86, "X86_REG_" + alias.upper()): full for alias, full in ALIASES.items()}


class State:
    """Constants and written stack cells only; unknown values are never guessed."""
    def __init__(self):
        self.regs = {name: None for name in REGS.values()}
        self.regs["esp"] = StackAddress(0)
        self.stack = {}

    def clone(self):
        result = State()
        result.regs = self.regs.copy()
        result.stack = self.stack.copy()
        return result

    def key(self):
        return tuple(self.regs.items()), tuple(sorted(self.stack.items()))

    @staticmethod
    def add(value, amount):
        if isinstance(value, frozenset):
            return frozenset((x + amount) & MASK for x in value)
        if isinstance(value, StackAddress):
            return StackAddress(value.offset + amount)
        return (value + amount) & MASK if isinstance(value, int) else None

    def address(self, operand):
        mem = operand.mem
        if mem.segment:
            return None
        base = self.regs.get(REGS.get(mem.base)) if mem.base else 0
        index = self.regs.get(REGS.get(mem.index)) if mem.index else 0
        if not isinstance(index, int):
            return None
        return self.add(base, index * mem.scale + mem.disp)

    def value(self, operand, image):
        if operand.type == cs.CS_OP_IMM:
            return operand.imm & MASK
        if operand.type == cs.CS_OP_REG:
            return self.regs.get(REGS.get(operand.reg)) if operand.size == 4 else None
        if operand.type == cs.CS_OP_MEM and operand.size == 4:
            address = self.address(operand)
            if isinstance(address, StackAddress):
                return self.stack.get(address.offset)
            # Disk IATs and runtime-filled globals are not concrete runtime values.
        return None

    def store(self, operand, value):
        if operand.type == cs.CS_OP_REG:
            name = REGS.get(operand.reg)
            if name:
                self.regs[name] = value if operand.size == 4 else None
            else:
                full = ALIAS_IDS.get(operand.reg)
                if full:
                    self.regs[full] = None
        elif operand.type == cs.CS_OP_MEM:
            address = self.address(operand)
            if isinstance(address, StackAddress):
                # Invalidate every overlapping full cell, including partial writes.
                for pos in list(self.stack):
                    if pos < address.offset + operand.size and address.offset < pos + 4:
                        del self.stack[pos]
                if operand.size == 4:
                    self.stack[address.offset] = value
            else:
                # Unknown stores can alias our stack. Discard, never assume no alias.
                self.stack.clear()

    def advance(self, ins, image):
        ops = ins.operands
        if ins.mnemonic == "push" and len(ops) == 1 and ops[0].size == 4:
            value = self.value(ops[0], image)
            sp = self.add(self.regs["esp"], -4)
            self.regs["esp"] = sp
            if isinstance(sp, StackAddress):
                for pos in list(self.stack):
                    if pos < sp.offset + 4 and sp.offset < pos + 4:
                        del self.stack[pos]
                self.stack[sp.offset] = value
            return
        if ins.mnemonic == "pop" and len(ops) == 1 and ops[0].size == 4:
            sp = self.regs["esp"]
            value = self.stack.get(sp.offset) if isinstance(sp, StackAddress) else None
            self.regs["esp"] = self.add(sp, 4)
            self.store(ops[0], value)
            return
        if ins.mnemonic == "mov" and len(ops) == 2:
            self.store(ops[0], self.value(ops[1], image))
            # Partial GPR writes must invalidate the containing register.
            if ops[0].type == cs.CS_OP_REG and ops[0].size != 4:
                full = ALIASES.get(ins.reg_name(ops[0].reg))
                if full:
                    self.regs[full] = None
            return
        if ins.mnemonic == "lea" and len(ops) == 2:
            self.store(ops[0], self.address(ops[1]))
            return
        if ins.mnemonic in ("add", "sub") and len(ops) == 2 and ops[0].type == cs.CS_OP_REG and ops[0].size == 4 and ops[1].type == cs.CS_OP_IMM:
            amount = ops[1].imm * (-1 if ins.mnemonic == "sub" else 1)
            self.store(ops[0], self.add(self.value(ops[0], image), amount))
            return
        if ins.mnemonic.startswith("cmov") and len(ops) == 2:
            old, new = self.value(ops[0], image), self.value(ops[1], image)
            values = set()
            for value in (old, new):
                if isinstance(value, int):
                    values.add(value)
                elif isinstance(value, frozenset):
                    values.update(value)
                else:
                    self.store(ops[0], None)
                    return
            self.store(ops[0], frozenset(values) if len(values) <= 8 else None)
            return
        # Retain the instruction in output, but forget any symbolic values it writes.
        try:
            _, writes = ins.regs_access()
            for reg in writes:
                name = REGS.get(reg) or ALIASES.get(ins.reg_name(reg))
                if name:
                    self.regs[name] = None
        except cs.CsError:
            self.regs = {name: None for name in self.regs}
        if any(op.type == cs.CS_OP_MEM and op.access & cs.CS_AC_WRITE for op in ops):
            self.stack.clear()


def item(image, ins):
    rva = ins.address - image.base
    note = ""
    for op in ins.operands:
        if op.type == cs.CS_OP_IMM:
            va = op.imm & MASK
        elif op.type == cs.CS_OP_MEM and not op.mem.base and not op.mem.index and not op.mem.segment:
            va = op.mem.disp & MASK
        else:
            continue
        try:
            pos = image.offset(va - image.base)
            raw = image.data[pos:pos + 96].split(b"\0")[0]
            if len(raw) >= 4 and all(32 <= x < 127 for x in raw):
                note = raw.decode("ascii")
        except ValueError:
            pass
    return dict(rva=rva, va=ins.address, bytes=ins.bytes.hex(), mnemonic=ins.mnemonic,
                operands=ins.op_str, protector=image.protector(rva), annotation=note)


def walk(image, start, limit=2000, cfg=False, stop_at_game=False):
    """Walk reachable instruction paths; calls are recorded but not entered.

    Calls invalidate symbolic state, including ESP, because ret N is unknown.
    Conditional branches fork in cfg mode; trace mode reports both destinations.
    """
    queue = deque([(start, State())])
    visited = set()
    instructions = {}
    edges = []
    stops = []
    steps = 0
    entered_protector = image.protector(start)
    while queue and steps < limit:
        address, state = queue.popleft()
        while steps < limit:
            if stop_at_game and entered_protector and not image.protector(address):
                stops.append(dict(rva=address, reason="returned_to_game"))
                break
            key = (address, state.key())
            if key in visited:
                stops.append(dict(rva=address, reason="visited_state"))
                break
            visited.add(key)
            ins = image.instruction(address)
            if ins is None:
                stops.append(dict(rva=address, reason="non_executable_or_undecodable"))
                break
            steps += 1
            instructions.setdefault(address, item(image, ins))
            entered_protector |= image.protector(address)
            following = address + ins.size
            if ins.mnemonic == "jmp":
                value = state.value(ins.operands[0], image)
                if isinstance(value, frozenset):
                    targets = sorted(x - image.base for x in value)
                    for target in targets:
                        edges.append(dict(source=address, target=target, kind="possible_indirect_jump"))
                        if cfg and image.executable(target):
                            queue.append((target, state.clone()))
                    stops.append(dict(rva=address, reason="conditional_indirect_transfer"))
                    break
                target = value - image.base if isinstance(value, int) else None
                edge = dict(source=address, target=target,
                            kind="direct_jump" if ins.operands[0].type == cs.CS_OP_IMM else "resolved_indirect_jump")
                if target is None:
                    edge["kind"] = "unresolved_indirect_jump"
                edges.append(edge)
                if target is None or not image.executable(target):
                    stops.append(dict(rva=address, reason="unknown_or_external_jump"))
                    break
                address = target
                continue
            if ins.group(cs.CS_GRP_RET):
                if ins.mnemonic != "ret":
                    stops.append(dict(rva=address, reason="unsupported_far_return"))
                    break
                # Stack thunks sometimes use ret as an indirect jump. Only follow
                # a return address written on this path, never an initial caller return.
                sp = state.regs["esp"]
                value = state.stack.get(sp.offset) if isinstance(sp, StackAddress) else None
                if isinstance(value, frozenset):
                    extra = ins.operands[0].imm if ins.operands else 0
                    state.regs["esp"] = state.add(sp, 4 + extra)
                    for target in sorted(x - image.base for x in value):
                        edges.append(dict(source=address, target=target, kind="possible_stack_return"))
                        if cfg and image.executable(target):
                            queue.append((target, state.clone()))
                    stops.append(dict(rva=address, reason="conditional_stack_transfer"))
                    break
                target = value - image.base if isinstance(value, int) else None
                if target is not None and image.executable(target):
                    extra = ins.operands[0].imm if ins.operands else 0
                    state.regs["esp"] = state.add(sp, 4 + extra)
                    edges.append(dict(source=address, target=target, kind="resolved_stack_return"))
                    address = target
                    continue
                reason = "unresolved_stack_return" if isinstance(sp, StackAddress) and sp.offset in state.stack else "return_to_unknown_caller"
                stops.append(dict(rva=address, reason=reason))
                break
            if ins.group(cs.CS_GRP_JUMP) or ins.mnemonic.startswith("loop"):
                op = ins.operands[0]
                target = op.imm - image.base if op.type == cs.CS_OP_IMM else None
                edges.extend([dict(source=address, target=target, kind="conditional_taken"),
                              dict(source=address, target=following, kind="conditional_fallthrough")])
                if cfg:
                    # LOOP/JCXZ families can change ECX; no constant proof follows.
                    state.advance(ins, image)
                    if target is not None:
                        queue.append((target, state.clone()))
                    address = following
                    continue
                stops.append(dict(rva=address, reason="conditional_branch"))
                break
            if ins.group(cs.CS_GRP_CALL):
                value = state.value(ins.operands[0], image)
                edges.append(dict(source=address, target=value - image.base if isinstance(value, int) else None,
                                  kind="call_not_entered"))
                if stop_at_game:
                    stops.append(dict(rva=address, reason="call_boundary"))
                    break
                state = State()
                # Fresh unknown stack origin after a call. No pre-call stack cell,
                # register constant or cleanup convention is carried across it.
            elif ins.mnemonic in ("int", "int3", "ud2", "hlt", "sysenter", "iret", "iretd"):
                stops.append(dict(rva=address, reason="trap_or_privileged_instruction"))
                break
            else:
                state.advance(ins, image)
            address = following
        else:
            stops.append(dict(rva=address, reason="instruction_limit"))
    return dict(entry_rva=start, steps=steps, instruction_count=len(instructions),
                budget_exhausted=steps >= limit, pending_paths=len(queue),
                instructions=list(instructions.values()), edges=edges, stops=stops)


def scan(image, limit=256):
    """Enumerate E9 rel32 game-to-protector candidates, including possible data."""
    first = image.code[0]
    lo, hi = first.PointerToRawData, first.PointerToRawData + first.SizeOfRawData
    output = []
    at = image.data.find(b"\xe9", lo, hi - 4)
    while at >= 0:
        src = first.VirtualAddress + at - lo
        dest = src + 5 + struct.unpack_from("<i", image.data, at + 1)[0]
        if image.protector(dest):
            trace = walk(image, dest, limit=limit, stop_at_game=True)
            output.append(dict(candidate_source_rva=src, stub_entry_rva=dest,
                               steps=trace["steps"], budget_exhausted=trace["budget_exhausted"],
                               path_rvas=[i["rva"] for i in trace["instructions"]],
                               resolved_indirect_edges=[e for e in trace["edges"] if e["kind"] != "direct_jump"],
                               stops=trace["stops"]))
            if len(output) % 20000 == 0:
                print(f"Examined {len(output)} raw candidates", flush=True)
        at = image.data.find(b"\xe9", at + 1, hi - 4)
    return output


def stack_jump_patch(image, rva):
    """Exact 13-byte transfer; preserve its write below ESP and all flags/GPRs."""
    try:
        raw = image.read(rva, 13)
    except ValueError:
        return None
    if raw[:1] != b"\x68" or raw[5:] != bytes.fromhex("8d642404ff6424fc"):
        return None
    target_va = struct.unpack_from("<I", raw, 1)[0]
    target = target_va - image.base
    if not image.executable(target) or rva < target < rva + 13:
        return None
    # mov dword ptr [esp-4], target; jmp target (same 13 bytes).
    replacement = bytes.fromhex("c74424fc") + struct.pack("<I", target_va)
    replacement += b"\xe9" + struct.pack("<i", target_va - (image.base + rva + 13))
    return dict(rva=rva, target_rva=target, original=raw.hex(), replacement=replacement.hex(),
                rule="preserve_stack_write_then_direct_jump")


def patch_candidate(image, rva):
    transfer = stack_jump_patch(image, rva)
    if transfer:
        return transfer
    try:
        raw = image.read(rva, 8)
    except ValueError:
        return None
    # mov [esp-4], r32; lea esp,[esp-4] -> push r32; padding.
    if raw[0] == 0x89 and raw[1] & 0xc7 == 0x44 and raw[2:4] == b"\x24\xfc" and raw[4:] == bytes.fromhex("8d6424fc"):
        reg = (raw[1] >> 3) & 7
        replacement = bytes([0x50 + reg]) + b"\x90" * 7
        return dict(rva=rva, original=raw.hex(), replacement=replacement.hex(), rule="store_then_decrement_is_push")
    # lea esp,[esp-4]; mov [esp],r32. Exclude ESP: this order stores
    # decremented ESP whereas PUSH ESP stores the pre-decrement value.
    if raw[:4] == bytes.fromhex("8d6424fc") and raw[4] == 0x89 and raw[5] & 0xc7 == 0x04 and raw[6] == 0x24:
        reg = (raw[5] >> 3) & 7
        if reg != 4:
            replacement = bytes([0x50 + reg]) + b"\x90" * 6
            return dict(rva=rva, original=raw[:7].hex(), replacement=replacement.hex(), rule="decrement_then_store_is_push")
    return None


def output_path(path):
    path = Path(path).resolve()
    # All exports stay in this tool's own directory, protecting references and peers.
    generated = HERE / "output"
    if not path.is_relative_to(generated) or path == generated:
        raise ValueError(f"Output must be a file below {generated}")
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def render(report):
    lines = [f"Image SHA256: {report['image_sha256']}", "All addresses below are RVAs; base 0x10000000.",
             "Instructions retain original addresses and bytes; order follows reachable paths."]
    for trace in report.get("traces", []):
        lines.append(f"\nENTRY {trace['entry_rva']:#x}")
        by_source = {}
        for edge in trace["edges"]:
            by_source.setdefault(edge["source"], []).append(edge)
        for ins in trace["instructions"]:
            lines.append(f"{ins['rva']:08x}: {ins['bytes']:<30} {ins['mnemonic']:8} {ins['operands']}"
                         + (f" ; {ins['annotation']}" if ins["annotation"] else ""))
            for edge in by_source.get(ins["rva"], []):
                dest = f"{edge['target']:#x}" if edge["target"] is not None else "UNKNOWN"
                lines.append(f"    -> {dest} ({edge['kind']})")
        lines.append("STOPS: " + json.dumps(trace["stops"]))
        if trace["budget_exhausted"]:
            lines.append("INCOMPLETE: instruction budget exhausted")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("command", choices=["trace", "cfg", "scan", "patch"])
    parser.add_argument("--entry", action="append", type=lambda s: int(s, 0), default=[])
    parser.add_argument("--image", type=Path, default=CANONICAL)
    parser.add_argument("--out", type=Path, required=True, help="JSON report in a tool-local output subdirectory")
    parser.add_argument("--limit", type=int, help="instruction budget per entry/candidate (default: 2000, scan 256)")
    parser.add_argument("--patched-image", type=Path)
    parser.add_argument("--jump-tables", action="store_true", help="v2: guarded finite-set table analysis")
    parser.add_argument("--follow-calls", type=int, default=0, metavar="DEPTH", help="v2: enter concrete internal calls to bounded depth (0..8)")
    args = parser.parse_args()
    args.limit = args.limit if args.limit is not None else (256 if args.command == "scan" else 2000)
    if args.limit < 1 or args.limit > 100000:
        parser.error("--limit must be in 1..100000")
    if args.command != "scan" and not args.entry:
        parser.error("Explicit --entry RVA/VA required")
    if not 0 <= args.follow_calls <= 8:
        parser.error("--follow-calls must be in 0..8")
    enhanced = args.jump_tables or args.follow_calls > 0
    if enhanced and args.command not in ("trace", "cfg"):
        parser.error("v2 options are supported for trace/cfg only; scan/patch retain their v1 behavior")
    image = Image(args.image)
    out = output_path(args.out)
    if out.suffix.lower() != ".json":
        parser.error("--out must end in .json")
    entries = [image.rva(x) for x in args.entry]
    if any(not image.executable(x) for x in entries):
        parser.error("Every entry must have raw bytes in an executable section")
    report = dict(format="happywars-stub-resolver-v1", image=str(image.path), image_sha256=image.sha256,
                  image_base=image.base, command=args.command,
                  tool_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                  instruction_budget=args.limit,
                  limitations=["A reachable instruction path is not a recovered C++ function or behavior proof.",
                               "Unknown indirect branches, callers' initial stack values and writable globals are not guessed.",
                               "Calls are not entered; conditional branches fork only in cfg/patch mode."])
    if enhanced:
        report["format"] = "happywars-stub-resolver-v2"
        report["engine_sha256"] = hashlib.sha256((HERE / "advanced.py").read_bytes()).hexdigest()
        report["options"] = dict(jump_tables=args.jump_tables, call_depth=args.follow_calls)
        report["limitations"] = [
            "Reachable paths/targets are not original C++ or a gameplay behavior proof.",
            "Table reads require finite addresses and non-writable image storage, excluding IAT; runtime code/table rewriting is not modeled.",
            "Guards derive finite unsigned CMP/Jcc domains up to 256 values; signed/unbounded indices remain unresolved.",
            "Entered calls carry actual symbolic stack return addresses and bounded contexts; calls not entered have only an explicitly assumed return with all symbolic facts discarded.",
            "Conditional branches are an overapproximation; instruction/depth limits and unknown paths remain explicit.",
        ]
    if args.command == "scan":
        report["candidate_warning"] = "Raw E9 search includes possible embedded data and misalignment; not a patch list."
        candidates = scan(image, args.limit)
        report["candidates"] = candidates
        report["candidate_count"] = len(candidates)
        report["stop_counts"] = dict(Counter(stop["reason"] for c in candidates for stop in c["stops"]))
        print(f"Scanned {len(candidates)} raw candidates (not confirmed entries)")
    else:
        if enhanced:
            import advanced
            report["traces"] = [advanced.walk(image, x, args.limit, cfg=args.command == "cfg", call_depth=args.follow_calls, jump_tables=args.jump_tables) for x in entries]
        else:
            report["traces"] = [walk(image, x, args.limit, cfg=args.command in ("cfg", "patch")) for x in entries]
        if args.command == "patch":
            if not args.patched_image:
                parser.error("patch requires --patched-image")
            dest = output_path(args.patched_image)
            if dest.suffix.lower() != ".pe" or dest == out:
                parser.error("--patched-image must be a separate .pe file")
            if dest.exists():
                raise ValueError("Refusing to overwrite an existing analysis image")
            ins = {i["rva"] for t in report["traces"] for i in t["instructions"]}
            ingress = {e["target"] for t in report["traces"] for e in t["edges"]} | set(entries)
            patches = []
            for address in sorted(ins):
                patch = patch_candidate(image, address)
                size = len(bytes.fromhex(patch["original"])) if patch else 0
                if patch and not any(address < x < address + size for x in ingress if x is not None):
                    if not patches or address >= patches[-1]["rva"] + len(bytes.fromhex(patches[-1]["original"])):
                        patches.append(patch)
            output = bytearray(image.data)
            for patch in patches:
                pos = image.offset(patch["rva"])
                replacement = bytes.fromhex(patch["replacement"])
                output[pos:pos + len(replacement)] = replacement
            with dest.open("xb") as handle:
                handle.write(output)
            report["patches"] = patches
            report["patched_image"] = str(dest)
            report["patched_sha256"] = hashlib.sha256(output).hexdigest()
            report["limitations"].append("Patched PE is analysis-only. Equivalence assumes entry at a complete matched pattern; unknown alternate interior entries are not proved absent.")
            print(f"Wrote analysis copy with {len(patches)} exact stack-transfer patches")
    out.write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    if "traces" in report:
        out.with_suffix(".asm").write_text(render(report), "utf-8")
        print("; ".join(f"{t['entry_rva']:#x}: {t['instruction_count']} instructions, {len(t['edges'])} edges" for t in report["traces"]))
    print(out)


if __name__ == "__main__":
    main()
