"""Optional finite-set switch analysis and context-sensitive internal calls.

Static table values assume PE sections marked non-writable retain their bytes.
No disk IAT slot or writable global is interpreted as a runtime target.
"""
from dataclasses import dataclass
import json

import resolver as r

MAX_VALUES = 256


@dataclass(frozen=True)
class Frame:
    call_rva: int
    callee_rva: int
    return_rva: int


def values(value):
    if isinstance(value, int):
        return frozenset([value])
    return value if isinstance(value, frozenset) else None


def compact(items):
    items = frozenset(items)
    if not items or len(items) > MAX_VALUES:
        return None
    return next(iter(items)) if len(items) == 1 else items


class State(r.State):
    def __init__(self, image, tables, evidence):
        super().__init__()
        self.image = image
        self.tables = tables
        self.evidence = evidence
        self.frames = ()
        self.comparison = None
        self.guards = frozenset()
        self.current_rva = None

    def clone(self):
        result = State(self.image, self.tables, self.evidence)
        result.regs = self.regs.copy()
        result.stack = self.stack.copy()
        result.frames = self.frames
        result.comparison = self.comparison
        result.guards = self.guards
        result.current_rva = self.current_rva
        return result

    def key(self):
        return super().key(), self.frames, self.comparison

    def location(self, operand):
        if operand.type == r.cs.CS_OP_REG and operand.size == 4:
            name = r.REGS.get(operand.reg)
            return ("register", name) if name else None
        if operand.type == r.cs.CS_OP_MEM and operand.size == 4:
            address = super().address(operand)
            if isinstance(address, r.StackAddress):
                return ("stack", address.offset)
        return None

    def table_addresses(self, operand):
        mem = operand.mem
        if mem.segment:
            return None
        base = values(self.regs.get(r.REGS.get(mem.base))) if mem.base else frozenset([0])
        index = values(self.regs.get(r.REGS.get(mem.index))) if mem.index else frozenset([0])
        if base is None or index is None or len(base) * len(index) > MAX_VALUES:
            return None
        return sorted({(b + i * mem.scale + mem.disp) & r.MASK for b in base for i in index})

    def value(self, operand, image):
        ordinary = super().value(operand, image)
        if ordinary is not None or operand.type != r.cs.CS_OP_MEM or not self.tables:
            return ordinary
        if operand.size not in (1, 2, 4):
            return None
        addresses = self.table_addresses(operand)
        if not addresses:
            return None
        loaded = []
        # Reject the WHOLE read if any cell is writable, unmapped, IAT or truncated.
        for va in addresses:
            address = va - image.base
            section = image.section(address)
            if section is None or section.Characteristics & 0x80000000:
                return None
            if hasattr(image, "pe"):
                directory = image.pe.OPTIONAL_HEADER.DATA_DIRECTORY[12]  # IAT
                if directory.VirtualAddress < address + operand.size and address < directory.VirtualAddress + directory.Size:
                    return None
            try:
                loaded.append(int.from_bytes(image.read(address, operand.size), "little"))
            except ValueError:
                return None
        self.evidence.append(dict(instruction_rva=self.current_rva, cell_rvas=[va-image.base for va in addresses],
                                  cell_size=operand.size, values=loaded, guard_rvas=sorted(self.guards),
                                  assumption="non-writable image table remains unchanged at runtime"))
        return compact(loaded)

    def advance(self, ins, image):
        self.current_rva = ins.address - image.base
        self.comparison = None
        ops = ins.operands
        if ins.mnemonic == "cmp" and len(ops) == 2 and ops[1].type == r.cs.CS_OP_IMM:
            loc = self.location(ops[0])
            if loc:
                self.comparison = (loc, ops[1].imm & r.MASK, self.current_rva)
            return
        if ins.mnemonic == "movzx" and len(ops) == 2 and ops[0].size == 4:
            self.store(ops[0], self.value(ops[1], image))
            return
        if ins.mnemonic == "xor" and len(ops) == 2 and ops[0].type == r.cs.CS_OP_REG and ops[0].size == 4 and ops[1].type == r.cs.CS_OP_REG and ops[0].reg == ops[1].reg:
            self.store(ops[0], 0)
            return
        if ins.mnemonic == "leave":
            sp = self.regs["ebp"]
            self.regs["esp"] = self.add(sp, 4)
            self.regs["ebp"] = self.stack.get(sp.offset) if isinstance(sp, r.StackAddress) else None
            return
        super().advance(ins, image)

    def branch_states(self, ins):
        """Constrain a directly preceding CMP's unchanged storage location."""
        taken, fallthrough = self.clone(), self.clone()
        comparison = self.comparison
        if comparison and self.tables:
            loc, bound, compare_rva = comparison
            old = self.regs.get(loc[1]) if loc[0] == "register" else self.stack.get(loc[1])
            domain = values(old)
            op = ins.mnemonic
            predicates = {
                "ja": lambda x: x > bound, "jbe": lambda x: x <= bound,
                "jae": lambda x: x >= bound, "jb": lambda x: x < bound,
                "je": lambda x: x == bound, "jne": lambda x: x != bound,
            }
            predicate = predicates.get(op)
            for truth, state in [(True, taken), (False, fallthrough)]:
                candidates = None
                if predicate and domain is not None:
                    candidates = frozenset(x for x in domain if predicate(x) == truth)
                elif op in ("ja", "jbe") and truth == (op == "jbe") and bound < MAX_VALUES:
                    candidates = frozenset(range(bound + 1))
                elif op in ("jae", "jb") and truth == (op == "jb") and bound <= MAX_VALUES:
                    candidates = frozenset(range(bound))
                elif op in ("je", "jne") and truth == (op == "je"):
                    candidates = frozenset([bound])
                if candidates is not None:
                    if not candidates:
                        if truth:
                            taken = None
                        else:
                            fallthrough = None
                        continue
                    result = compact(candidates)
                    if loc[0] == "register":
                        state.regs[loc[1]] = result
                    else:
                        state.stack[loc[1]] = result
                    state.guards |= frozenset([compare_rva])
        for state in (taken, fallthrough):
            if state is not None:
                # LOOP modifies ECX. CMP constraints above apply only to listed Jcc.
                state.advance(ins, self.image)
        return taken, fallthrough

    def enter_call(self, source, target, following):
        result = self.clone()
        sp = self.add(result.regs["esp"], -4)
        result.regs["esp"] = sp
        if isinstance(sp, r.StackAddress):
            for pos in list(result.stack):
                if pos < sp.offset + 4 and sp.offset < pos + 4:
                    del result.stack[pos]
            result.stack[sp.offset] = self.image.base + following
        result.frames += (Frame(source, target, following),)
        result.comparison = None
        return result

    def summarize_call(self):
        # No ABI or cleanup is assumed. In particular the callee's return-frame
        # stack cell is lost, so a subsequent RET cannot be claimed to return it.
        result = State(self.image, self.tables, self.evidence)
        result.frames = self.frames
        return result


def walk(image, start, limit=2000, cfg=True, call_depth=0, jump_tables=False):
    from collections import deque
    evidence = []
    queue = deque([(start, State(image, jump_tables, evidence))])
    visited, instructions, edges, stops = set(), {}, [], []
    steps = 0
    while queue and steps < limit:
        address, state = queue.popleft()
        while steps < limit:
            key = (address, state.key())
            if key in visited:
                stops.append(dict(rva=address, reason="visited_state", depth=len(state.frames)))
                break
            visited.add(key)
            ins = image.instruction(address)
            if ins is None:
                stops.append(dict(rva=address, reason="non_executable_or_undecodable", depth=len(state.frames)))
                break
            steps += 1
            instructions.setdefault(address, r.item(image, ins))
            state.current_rva = address
            following = address + ins.size
            if ins.mnemonic == "jmp":
                value = state.value(ins.operands[0], image)
                targets = values(value)
                if targets is None:
                    edges.append(dict(source=address, target=None, kind="unresolved_indirect_jump"))
                    stops.append(dict(rva=address, reason="unknown_jump_target", depth=len(state.frames)))
                    break
                destinations = sorted(x - image.base for x in targets)
                if not all(image.executable(x) for x in destinations):
                    stops.append(dict(rva=address, reason="invalid_or_external_target_set", targets=destinations))
                    break
                kind = "direct_jump" if ins.operands[0].type == r.cs.CS_OP_IMM else "resolved_indirect_jump"
                for target in destinations:
                    edges.append(dict(source=address, target=target, kind=kind, depth=len(state.frames)))
                if len(destinations) == 1:
                    address = destinations[0]
                    continue
                if cfg:
                    queue.extend((target, state.clone()) for target in destinations)
                else:
                    stops.append(dict(rva=address, reason="multiple_possible_targets"))
                break
            if ins.group(r.cs.CS_GRP_RET):
                if ins.mnemonic != "ret":
                    stops.append(dict(rva=address, reason="unsupported_far_return"))
                    break
                sp = state.regs["esp"]
                destinations = values(state.stack.get(sp.offset)) if isinstance(sp, r.StackAddress) else None
                if destinations is None:
                    stops.append(dict(rva=address, reason="unresolved_call_return" if state.frames else "return_to_unknown_caller", depth=len(state.frames)))
                    break
                targets = sorted(x - image.base for x in destinations)
                if not all(image.executable(x) for x in targets):
                    stops.append(dict(rva=address, reason="invalid_stack_return"))
                    break
                extra = ins.operands[0].imm if ins.operands else 0
                for target in targets:
                    next_state = state.clone()
                    next_state.regs["esp"] = state.add(sp, 4 + extra)
                    frame = state.frames[-1] if state.frames else None
                    kind = "resolved_stack_return"
                    if frame and target == frame.return_rva:
                        next_state.frames = state.frames[:-1]
                        kind = "call_return"
                    edges.append(dict(source=address, target=target, kind=kind, depth=len(state.frames), cleanup_bytes=extra))
                    if cfg or len(targets) == 1:
                        queue.append((target, next_state))
                break
            if ins.group(r.cs.CS_GRP_JUMP) or ins.mnemonic.startswith("loop"):
                target = ins.operands[0].imm - image.base if ins.operands[0].type == r.cs.CS_OP_IMM else None
                taken, fall = state.branch_states(ins)
                for target_address, branch_state, kind in [(target, taken, "conditional_taken"), (following, fall, "conditional_fallthrough")]:
                    if branch_state is not None:
                        edges.append(dict(source=address, target=target_address, kind=kind, depth=len(state.frames)))
                        if cfg and target_address is not None:
                            queue.append((target_address, branch_state))
                if not cfg:
                    stops.append(dict(rva=address, reason="conditional_branch"))
                break
            if ins.group(r.cs.CS_GRP_CALL):
                target = state.value(ins.operands[0], image)
                target = target - image.base if isinstance(target, int) else None
                if target is not None and image.executable(target) and len(state.frames) < call_depth:
                    edges.append(dict(source=address, target=target, kind="call_entered", depth=len(state.frames)))
                    state = state.enter_call(address, target, following)
                    address = target
                    continue
                reason = "depth_limit" if target is not None and image.executable(target) else "unknown_or_external_callee"
                edges.append(dict(source=address, target=target, kind="call_not_entered", reason=reason, depth=len(state.frames)))
                edges.append(dict(source=address, target=following, kind="possible_return_after_untraced_call", reason="assumes_call_returns; all_symbolic_facts_discarded"))
                state = state.summarize_call()
            elif ins.mnemonic in ("int", "int3", "ud2", "hlt", "sysenter", "iret", "iretd"):
                stops.append(dict(rva=address, reason="trap_or_privileged_instruction"))
                break
            else:
                state.advance(ins, image)
            address = following
        else:
            stops.append(dict(rva=address, reason="instruction_limit"))
    # Table probes can occur several times across contexts. Preserve unique evidence.
    unique_tables = {json.dumps(row, sort_keys=True): row for row in evidence}
    return dict(entry_rva=start, engine="v2", steps=steps, instruction_count=len(instructions),
                budget_exhausted=steps >= limit, pending_paths=len(queue),
                instructions=list(instructions.values()), edges=edges, stops=stops,
                table_reads=list(unique_tables.values()), call_depth=call_depth, jump_tables=jump_tables)
