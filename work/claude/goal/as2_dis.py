"""Minimal ActionScript 2 disassembler for .sgfx movies (research; read-only).
Usage: python as2_dis.py MOVIE.sgfx FUNCTION_NAME [...]   prints the named function bodies (DefineFunction/2)
       python as2_dis.py MOVIE.sgfx --list                lists every defined function name per action block"""
import struct
import sys
import zlib
from pathlib import Path

OPS = {0x04: "nextFrame", 0x05: "prevFrame", 0x06: "play", 0x07: "stop", 0x0A: "add", 0x0B: "subtract",
       0x0C: "multiply", 0x0D: "divide", 0x0E: "equals", 0x0F: "less", 0x10: "and", 0x11: "or", 0x12: "not",
       0x13: "stringEquals", 0x14: "stringLength", 0x15: "stringExtract", 0x17: "pop", 0x18: "toInteger",
       0x1C: "getVariable", 0x1D: "setVariable", 0x20: "setTarget2", 0x21: "stringAdd", 0x22: "getProperty",
       0x23: "setProperty", 0x26: "trace", 0x2A: "throw", 0x2B: "castOp", 0x30: "random", 0x34: "getTime",
       0x3A: "delete", 0x3B: "delete2", 0x3C: "defineLocal", 0x3D: "callFunction", 0x3E: "return",
       0x3F: "modulo", 0x40: "newObject", 0x41: "defineLocal2", 0x42: "initArray", 0x43: "initObject",
       0x44: "typeOf", 0x46: "enumerate", 0x47: "add2", 0x48: "less2", 0x49: "equals2", 0x4A: "toNumber",
       0x4B: "toString", 0x4C: "dup", 0x4D: "swap", 0x4E: "getMember", 0x4F: "setMember", 0x50: "increment",
       0x51: "decrement", 0x52: "callMethod", 0x53: "newMethod", 0x54: "instanceOf", 0x55: "enumerate2",
       0x60: "bitAnd", 0x61: "bitOr", 0x62: "bitXor", 0x63: "lshift", 0x64: "rshift", 0x65: "urshift",
       0x66: "strictEquals", 0x67: "greater", 0x69: "extends", 0x81: "gotoFrame", 0x87: "storeRegister",
       0x88: "constantPool", 0x8B: "setTarget", 0x8C: "gotoLabel", 0x8E: "defineFunction2", 0x8F: "try",
       0x94: "with", 0x96: "push", 0x99: "jump", 0x9A: "getURL2", 0x9B: "defineFunction", 0x9D: "if",
       0x9F: "gotoFrame2"}


def movie(path):
    d = Path(path).read_bytes()
    return d[:8] + zlib.decompress(d[8:]) if d[:3] in (b"CFX", b"CWS") else d


def action_blocks(d):
    nb = d[8] >> 3
    pos = 8 + (5 + 4 * nb + 7) // 8 + 4
    out = []

    def walk(pos, end):
        while pos < end:
            cl = struct.unpack_from("<H", d, pos)[0]
            code, ln = cl >> 6, cl & 63
            pos += 2
            if ln == 63:
                ln = struct.unpack_from("<I", d, pos)[0]
                pos += 4
            if code == 12:
                out.append(d[pos:pos + ln])
            elif code == 59:
                out.append(d[pos + 2:pos + ln])
            elif code == 39:
                walk(pos + 4, pos + ln)
            pos += ln
            if code == 0:
                return
    walk(pos, len(d))
    return out


def cstr(b, at):
    e = b.index(0, at)
    return b[at:e].decode("latin1"), e + 1


def disasm(b, start, end, pool, indent, out, wanted=None):
    pc = start
    while pc < end:
        op = b[pc]
        ln, data = 0, pc + 1
        if op >= 0x80:
            ln = struct.unpack_from("<H", b, pc + 1)[0]
            data = pc + 3
        nxt = data + ln
        name = OPS.get(op, hex(op))
        arg = ""
        if op == 0x88:
            n = struct.unpack_from("<H", b, data)[0]
            at = data + 2
            pool.clear()
            for _ in range(n):
                s, at = cstr(b, at)
                pool.append(s)
            arg = f"[{n} strings]"
        elif op == 0x96:
            at, items = data, []
            while at < nxt:
                t = b[at]
                at += 1
                if t == 0:
                    s, at = cstr(b, at)
                    items.append(repr(s))
                elif t == 1:
                    items.append(str(struct.unpack_from("<f", b, at)[0])); at += 4
                elif t == 2: items.append("null")
                elif t == 3: items.append("undefined")
                elif t == 4: items.append(f"r{b[at]}"); at += 1
                elif t == 5: items.append(str(bool(b[at]))); at += 1
                elif t == 6:
                    items.append(str(struct.unpack("<d", b[at + 4:at + 8] + b[at:at + 4])[0])); at += 8
                elif t == 7: items.append(str(struct.unpack_from("<i", b, at)[0])); at += 4
                elif t == 8: items.append(repr(pool[b[at]]) if b[at] < len(pool) else "?"); at += 1
                elif t == 9:
                    i = struct.unpack_from("<H", b, at)[0]
                    items.append(repr(pool[i]) if i < len(pool) else "?"); at += 2
                else:
                    break
            arg = ", ".join(items)
        elif op in (0x8E, 0x9B):
            fname, at = cstr(b, data)
            npar = struct.unpack_from("<H", b, at)[0]
            at += 2
            params = []
            if op == 0x8E:
                at += 3
                for _ in range(npar):
                    reg = b[at]
                    p, at = cstr(b, at + 1)
                    params.append(f"{p}@r{reg}" if reg else p)
            else:
                for _ in range(npar):
                    p, at = cstr(b, at)
                    params.append(p)
            size = struct.unpack_from("<H", b, at)[0]
            show = wanted is None or fname in wanted
            if show:
                out.append(f"{indent}function {fname or '(anon)'}({', '.join(params)})  [{size} bytes]")
            if wanted is None or show or not fname:
                disasm(b, nxt, nxt + size, list(pool), indent + "    ", out if show else [], wanted)
            elif fname not in wanted:
                disasm(b, nxt, nxt + size, list(pool), indent, out, wanted)
            nxt += size
            pc = nxt
            continue
        elif op in (0x99, 0x9D):
            arg = str(struct.unpack_from("<h", b, data)[0])
        elif op == 0x87:
            arg = f"r{b[data]}"
        elif op in (0x8B, 0x8C):
            arg = repr(cstr(b, data)[0])
        if wanted is None or indent:
            out.append(f"{indent}{pc - start:5d} {name} {arg}")
        pc = nxt


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    d = movie(sys.argv[1])
    wanted = set(sys.argv[2:])
    for i, b in enumerate(action_blocks(d)):
        out = []
        if "--list" in wanted:
            names = []
            pool = []
            pc = 0
            # quick scan for function names in this block
            disasm(b, 0, len(b), pool, "", out, None)
            fns = [l.strip() for l in out if l.strip().startswith("function ")]
            if fns:
                print(f"block {i}: " + "; ".join(f.split("(")[0][9:] for f in fns))
            continue
        disasm(b, 0, len(b), [], "", out, wanted)
        if out:
            print(f"== block {i}")
            print("\n".join(out))


if __name__ == "__main__":
    main()
