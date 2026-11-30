"""Reproducible asset authoring: export -> edit -> import -> run with an overlay (priority 6).

Usage:
  python src/tools/asset_pipeline.py export REL WORKDIR      Data/REL -> WORKDIR (editable files + source.json)
  python src/tools/asset_pipeline.py import WORKDIR OVERLAY  WORKDIR -> OVERLAY/REL (repacked, BFBR re-encoded)
  python src/tools/asset_pipeline.py verify OVERLAY          every overlay file decodes strictly and matches its
                                                             recorded payload hash
  then: hwrt ... --data-overlay OVERLAY                      the runtime reads OVERLAY/REL instead of Data/REL

REL is relative to Data (e.g. json/player/PlayerSkillParam.json, langbres/Dict_en.bres, stage/mini/sligB.bres).
A BRES container exports as one file per FILE entry plus manifest.json (work/claude/bres_tool.py: unchanged entries
pack back byte-identically; an edited entry gets a new size and fresh padding). Any other resource exports as its
decoded payload (payload.bin, or payload.json for JSON). Import packs, then BFBR-encodes when the original was BFBR:
ZRES + zlib (78 9c, Adler-32), SHA-256 of the body, zero padding to 8 bytes, Blowfish ECB with the word swaps the
decoder undoes (bfbr_decode.py). The original Data is never written. Every family is carried as payload bytes; the
editor for a payload is the user's (text / JSON / DDS / model tools), the pipeline guarantees the container round
trip and the runtime check.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import shutil
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "work" / "claude")]
from bfbr_decode import KEY, Blowfish, Cipher, decode_bfbr, modes, swap_words  # noqa: E402  (same cipher setup)
import bres_tool  # noqa: E402
import rrm  # noqa: E402  (work/claude/rrm.py: the .rrm layout, docs/RRM_FORMAT.md)

DATA = ROOT / "Data"
SOURCE = "source.json"


def encode_bfbr(payload: bytes, compress: bool = True) -> bytes:
    """The inverse of decode_bfbr: decode_bfbr(encode_bfbr(x)) == x under strict checking."""
    body = payload
    if compress:
        z = zlib.compressobj(6, zlib.DEFLATED, 15)  # zlib framing: 78 9c header, Adler-32 trailer
        stream = z.compress(payload) + z.flush()
        assert stream[:2] == b"\x78\x9c"
        body = b"ZRES" + struct.pack("<I", len(payload)) + stream
    plain = struct.pack("<I", len(body)) + hashlib.sha256(body).digest() + body
    plain += b"\0" * (-len(plain) % 8)
    encryptor = Cipher(Blowfish(KEY), modes.ECB()).encryptor()
    return b"BFBR" + swap_words(encryptor.update(swap_words(plain)) + encryptor.finalize())


def is_bres(data: bytes) -> bool:
    return data[:4] == b"BRES"


def export(rel: str, work: Path) -> dict:
    src = DATA / rel
    raw = src.read_bytes()
    bfbr = raw[:4] == b"BFBR"
    payload = decode_bfbr(raw, recover_adler=True) if bfbr else raw
    compressed = bfbr and decode_bfbr(raw, recover_adler=True, return_metadata=True) is not None and \
        _is_zres(raw)
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    movies, models, collisions, clips, effects, navmeshes, paths, uv_anims, surfaces = [], [], [], [], [], [], [], [], []
    route_graphs = []
    if is_bres(payload):
        kind = "bres"
        bres_tool.extract(payload, work / "files")
        movies = expand_movies(work)
        models = export_models(work)
        collisions = export_collisions(work)
        clips = export_clips(work)
        effects = export_effects(work)
        navmeshes = export_navmeshes(work)
        paths = export_paths(work)
        uv_anims = export_uv_anims(work)
        surfaces = export_surfaces(work)
        route_graphs = export_route_graphs(work)
    else:
        kind = "json" if rel.lower().endswith(".json") else "raw"
        (work / ("payload.json" if kind == "json" else "payload.bin")).write_bytes(payload)
    waves = export_waves(work, payload) if payload[:4] == b"WBND" else []
    info = {"rel": rel, "kind": kind, "bfbr": bfbr, "zres": compressed,
            "original_sha256": hashlib.sha256(raw).hexdigest(),
            "payload_sha256": hashlib.sha256(payload).hexdigest(), "expanded_movies": movies,
            "models": models, "collisions": collisions, "waves": waves,
            "clips": clips, "effects": effects, "navmeshes": navmeshes, "paths": paths, "uv_anims": uv_anims,
            "surfaces": surfaces, "route_graphs": route_graphs}
    (work / SOURCE).write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def _is_zres(raw: bytes) -> bool:
    """Whether a BFBR file's body is ZRES-compressed (visible only after decryption)."""
    decryptor = Cipher(Blowfish(KEY), modes.ECB()).decryptor()
    plain = swap_words(decryptor.update(swap_words(raw[4:])) + decryptor.finalize())
    return plain[36:40] == b"ZRES"


def expand_movies(work: Path) -> list[dict]:
    """CFX movies (zlib-compressed GFx, like SWF CWS: 'CFX', version, uncompressed length, zlib stream) are written
    uncompressed ('GFX') for editing; the originals are kept so an unedited movie packs back byte-identically."""
    out = []
    keep = work / "original_movies"
    for f in sorted((work / "files").glob("*")):
        d = f.read_bytes()
        if d[:3] != b"CFX":
            continue
        body = zlib.decompress(d[8:])
        expanded = b"GFX" + d[3:4] + struct.pack("<I", 8 + len(body)) + body
        keep.mkdir(exist_ok=True)
        (keep / f.name).write_bytes(d)
        f.write_bytes(expanded)
        out.append({"name": f.name, "expanded_sha256": hashlib.sha256(expanded).hexdigest()})
    return out


STREAM_NORMAL, STREAM_UV0 = 2, 5  # .rrm vertex stream slots (weights, bones, normal, tangent, color, uv0, uv1, ...)


def rrm_meshes(d: bytes) -> list[dict]:
    """Every chained mesh block of an .rrm (as src/runtime/rrm.cpp ParseRrm walks them): count u32@0x90, the first
    block at u32@0x8C, each block's size at +0xD4. Offsets are absolute; positions are the file's local values
    (a block's node transform, +0xD8, is applied by the runtime, not baked here)."""
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    if u(0) != rrm.MAGIC or u(0x94) != len(d):
        raise SystemExit("not an .rrm (magic / size field)")
    meshes, mb = [], u(0x8C)
    for _ in range(u(0x90)):
        rel = lambda f: mb + u(mb + f)
        vcount, icount = u(mb + 0xA4), u(mb + 0x9C)
        nrm, uv = u(mb + 0xA8 + 4 * STREAM_NORMAL), u(mb + 0xA8 + 4 * STREAM_UV0)
        meshes.append({"vcount": vcount, "pos": rel(0xA0), "idx": rel(0x98), "icount": icount,
                       "normal": mb + nrm if nrm else 0, "uv": mb + uv if uv else 0})
        mb += u(mb + 0xD4)
    return meshes


def model_to_obj(d: bytes) -> str:
    lines, base = ["# .rrm exported by asset_pipeline.py: one object per mesh block, local coordinates"], 1
    for i, m in enumerate(rrm_meshes(d)):
        n = m["vcount"]
        pos = struct.unpack_from(f"<{3 * n}f", d, m["pos"])
        lines.append(f"o mesh{i}")
        lines += [f"v {pos[3 * k]:.9g} {pos[3 * k + 1]:.9g} {pos[3 * k + 2]:.9g}" for k in range(n)]
        if m["uv"]:
            uv = struct.unpack_from(f"<{2 * n}f", d, m["uv"])
            lines += [f"vt {uv[2 * k]:.9g} {1 - uv[2 * k + 1]:.9g}" for k in range(n)]
        if m["normal"]:
            nr = struct.unpack_from(f"<{3 * n}f", d, m["normal"])
            lines += [f"vn {nr[3 * k]:.9g} {nr[3 * k + 1]:.9g} {nr[3 * k + 2]:.9g}" for k in range(n)]
        ix = struct.unpack_from(f"<{m['icount']}I", d, m["idx"])
        for k in range(0, len(ix) - 2, 3):
            a, b, c = (base + ix[k], base + ix[k + 1], base + ix[k + 2])
            lines.append(f"f {a} {b} {c}")
        base += n
    return "\n".join(lines) + "\n"


def export_models(work: Path) -> list[dict]:
    """Each .rrm also as models/<name>.obj (all mesh blocks; v / vt / vn in the file's vertex order). Edited
    positions, UVs or normals are written back in place on import; the topology (vertex counts, faces) must stay
    the same - submesh / bone-palette / bounds tables are not rewritten."""
    out = []
    for f in sorted((work / "files").glob("*.rrm")):
        obj = model_to_obj(f.read_bytes())
        target = work / "models" / (f.name + ".obj")
        target.parent.mkdir(exist_ok=True)
        target.write_text(obj, encoding="utf-8")
        out.append({"name": f.name, "obj_sha256": hashlib.sha256(obj.encode("utf-8")).hexdigest()})
    return out


def apply_models(work: Path, info: dict) -> None:
    for m in info.get("models", []):
        text = (work / "models" / (m["name"] + ".obj")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["obj_sha256"]:
            continue  # unedited
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        meshes = rrm_meshes(bytes(d))
        groups, cur = [], None
        for line in text.splitlines():
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "o":
                cur = {"v": [], "vt": [], "vn": [], "f": []}
                groups.append(cur)
            elif cur is not None and parts[0] in ("v", "vt", "vn"):
                cur[parts[0]].append([float(x) for x in parts[1:4 if parts[0] != "vt" else 3]])
            elif cur is not None and parts[0] == "f":
                cur["f"].extend(int(p.split("/")[0]) for p in parts[1:4])
        if len(groups) != len(meshes):
            raise SystemExit(f"{m['name']}.obj: {len(groups)} objects, the model has {len(meshes)} mesh blocks")
        base = 1
        for g, mesh in zip(groups, meshes):
            n = mesh["vcount"]
            ix = [base + i for i in struct.unpack_from(f"<{mesh['icount']}I", bytes(d), mesh["idx"])]
            if len(g["v"]) != n or g["f"] != ix[:len(g["f"])] or len(g["f"]) != len(ix) // 3 * 3:
                raise SystemExit(f"{m['name']}.obj: vertex count or faces changed; only positions / UVs / normals "
                                 "can be edited")
            struct.pack_into(f"<{3 * n}f", d, mesh["pos"], *[c for p in g["v"] for c in p])
            if mesh["uv"] and len(g["vt"]) == n:
                struct.pack_into(f"<{2 * n}f", d, mesh["uv"], *[c for u_, v_ in g["vt"] for c in (u_, 1 - v_)])
            if mesh["normal"] and len(g["vn"]) == n:
                struct.pack_into(f"<{3 * n}f", d, mesh["normal"], *[c for p in g["vn"] for c in p])
            base += n
        f.write_bytes(bytes(d))


def ccp_pieces(d: bytes) -> list[dict]:
    """Collision pieces of a .ccp (docs/COLLISION_FORMAT.md, work/claude/ccp.py): CCH (counts), CCB (bounding
    volumes), CCV (vertices), CCI (u16 triangles). Offsets are absolute."""
    if d[:4] != b"CCP\0":
        raise SystemExit("not a .ccp")
    out, off = [], struct.unpack_from("<I", d, 4)[0]
    while off < len(d):
        piece = struct.unpack_from("<I", d, off + 16)[0]
        vcount, _, icount, _ = struct.unpack_from("<4H", d, off + 24)
        rec, p = {"vcount": vcount, "icount": icount}, off + struct.unpack_from("<I", d, off + 4)[0]
        while p < off + piece:
            tag, size = d[p:p + 4], struct.unpack_from("<I", d, p + 4)[0]
            if tag == b"CCB\0":
                rec["ccb"] = p + 8
            elif tag == b"CCV\0":
                rec["ccv"] = p + 12
            elif tag == b"CCI\0":
                rec["cci"] = p + 8
            p += size
        out.append(rec)
        off += piece
    return out


def collision_to_obj(d: bytes) -> str:
    lines, base = ["# .ccp exported by asset_pipeline.py: one object per collision piece"], 1
    for i, c in enumerate(ccp_pieces(d)):
        n = c["vcount"]
        v = struct.unpack_from(f"<{3 * n}f", d, c["ccv"])
        lines.append(f"o piece{i}")
        lines += [f"v {v[3 * k]:.9g} {v[3 * k + 1]:.9g} {v[3 * k + 2]:.9g}" for k in range(n)]
        ix = struct.unpack_from(f"<{c['icount']}H", d, c["cci"])
        lines += [f"f {base + ix[k]} {base + ix[k + 1]} {base + ix[k + 2]}" for k in range(0, len(ix) - 2, 3)]
        base += n
    return "\n".join(lines) + "\n"


def export_collisions(work: Path) -> list[dict]:
    """Each .ccp also as models/<name>.obj. Edited vertex positions go back into CCV; the CCB axis-aligned box
    (floats 25..27 min, 34..36 max: verified on all 6,982 sligB pieces) is recomputed. The CCB's other volumes
    (centre / radius, oriented axes, direction projections) are left as they were - unknown layout; our runtime
    does not read them, the original's broad phase might."""
    out = []
    for f in sorted((work / "files").glob("*.ccp")):
        obj = collision_to_obj(f.read_bytes())
        target = work / "models" / (f.name + ".obj")
        target.parent.mkdir(exist_ok=True)
        target.write_text(obj, encoding="utf-8")
        out.append({"name": f.name, "obj_sha256": hashlib.sha256(obj.encode("utf-8")).hexdigest()})
    return out


def apply_collisions(work: Path, info: dict) -> None:
    for m in info.get("collisions", []):
        text = (work / "models" / (m["name"] + ".obj")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["obj_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        pieces = ccp_pieces(bytes(d))
        groups = []
        for line in text.splitlines():
            parts = line.split()
            if parts and parts[0] == "o":
                groups.append([])
            elif parts and parts[0] == "v" and groups:
                groups[-1].append([float(x) for x in parts[1:4]])
        if len(groups) != len(pieces) or any(len(g) != c["vcount"] for g, c in zip(groups, pieces)):
            raise SystemExit(f"{m['name']}.obj: piece or vertex counts changed; only positions can be edited")
        for g, c in zip(groups, pieces):
            struct.pack_into(f"<{3 * len(g)}f", d, c["ccv"], *[x for p in g for x in p])
            lo = [min(p[k] for p in g) for k in range(3)]
            hi = [max(p[k] for p in g) for k in range(3)]
            struct.pack_into("<3f", d, c["ccb"] + 4 * 25, *lo)
            struct.pack_into("<3f", d, c["ccb"] + 4 * 34, *hi)
        f.write_bytes(bytes(d))


def wavebank(d: bytes) -> dict:
    """XACT3 wave bank (docs/AUDIO_FORMAT.md): 'WBND', version, header version, five (offset, length) regions
    (bank data, entry metadata, seek tables, names, wave data); bank data: flags, entry count, name[64], metadata
    element size, name size, alignment; 24-byte entries: flagsAndDuration, MiniWaveFormat, play offset / length
    (relative to the wave data), loop start / length."""
    if d[:4] != b"WBND":
        raise SystemExit("not an XACT wave bank")
    regions = [struct.unpack_from("<2I", d, 12 + 8 * i) for i in range(5)]
    bank_off = regions[0][0]
    count = struct.unpack_from("<I", d, bank_off + 4)[0]
    elem = struct.unpack_from("<I", d, bank_off + 8 + 64)[0]
    align = struct.unpack_from("<I", d, bank_off + 8 + 64 + 8)[0]
    entries = []
    for i in range(count):
        base = regions[1][0] + elem * i
        fad, fmt, off, length, ls, ll = struct.unpack_from("<6I", d, base)
        entries.append({"meta": base, "format": fmt, "codec": fmt & 3, "channels": (fmt >> 2) & 7,
                        "rate": (fmt >> 5) & 0x3FFFF, "bits16": bool(fmt >> 31), "offset": off, "length": length})
    return {"regions": regions, "entries": entries, "align": max(1, align)}


ADPCM_COEF = ((256, 0), (512, -256), (0, 0), (192, 64), (240, 0), (460, -208), (392, -232))
ADPCM_ADAPT = (230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230)


def adpcm_block_align(e: dict) -> int:
    return (((e["format"] >> 23) & 0xFF) + 22) * e["channels"]  # docs/AUDIO_FORMAT.md


def adpcm_decode(src: bytes, ch: int, align: int, max_samples: int) -> list[int]:
    """MS-ADPCM, as src/runtime/audio.cpp DecodeAdpcm (interleaved int16 out)."""
    per_block = (align - 7 * ch) * 2 // ch + 2
    out = []
    for b in range(0, len(src) - align + 1, align):
        if len(out) >= max_samples * ch:
            break
        p = src[b:b + align]
        pred = [min(p[c], 6) for c in range(ch)]
        q = ch
        delta = [struct.unpack_from("<h", p, q + 2 * c)[0] for c in range(ch)]
        q += 2 * ch
        s1 = [struct.unpack_from("<h", p, q + 2 * c)[0] for c in range(ch)]
        q += 2 * ch
        s2 = [struct.unpack_from("<h", p, q + 2 * c)[0] for c in range(ch)]
        q += 2 * ch
        out += s2 + s1
        c = 0
        for n in range((per_block - 2) * ch):
            byte = p[q + n // 2]
            nib = (byte & 0xF) if n & 1 else (byte >> 4)
            sn = nib - 16 if nib >= 8 else nib
            k0, k1 = ADPCM_COEF[pred[c]]
            v = max(-32768, min(32767, int((s1[c] * k0 + s2[c] * k1) / 256) + sn * delta[c]))
            s2[c], s1[c] = s1[c], v
            out.append(v)
            delta[c] = max(16, delta[c] * ADPCM_ADAPT[nib] // 256)
            c = (c + 1) % ch
    return out[:max_samples * ch]


def adpcm_encode(pcm: list[int], ch: int, align: int) -> bytes:
    """MS-ADPCM encoder for the runtime's decoder (audio.cpp DecodeAdpcm). Blocks are independent, so every block is
    encoded at once (numpy, one step per sample position). Each block and channel tries all 7 predictors with
    several initial deltas and keeps the lowest decoded error; quantisation tracks the decoder's state exactly
    (integer division truncating toward zero, delta floor 16)."""
    import numpy as np
    per_block = (align - 7 * ch) * 2 // ch + 2
    x = np.asarray(pcm, dtype=np.int64).reshape(-1, ch)
    nb = -(-len(x) // per_block)
    x = np.concatenate([x, np.zeros((nb * per_block - len(x), ch), np.int64)]).reshape(nb, per_block, ch)
    coef = np.array(ADPCM_COEF, np.int64)
    adapt = np.array(ADPCM_ADAPT, np.int64)
    trunc_div = lambda a: np.where(a >= 0, a // 256, -((-a) // 256))  # C integer division by 256

    def run(pred, delta):
        k0, k1 = coef[pred, 0], coef[pred, 1]
        s1, s2, d = x[:, 1].copy(), x[:, 0].copy(), delta.copy()
        nibbles = np.zeros((nb, per_block - 2, ch), np.int64)
        err = np.zeros((nb, ch))
        for i in range(2, per_block):
            predicted = trunc_div(s1 * k0 + s2 * k1)
            q = np.clip(np.rint((x[:, i] - predicted) / d), -8, 7).astype(np.int64)
            v = np.clip(predicted + q * d, -32768, 32767)
            err += (v - x[:, i]).astype(np.float64) ** 2
            s2, s1 = s1, v
            nib = q & 0xF
            nibbles[:, i - 2] = nib
            d = np.maximum(16, d * adapt[nib] // 256)
        return nibbles, err

    best_err = np.full((nb, ch), np.inf)
    best_pred = np.zeros((nb, ch), np.int64)
    best_delta = np.full((nb, ch), 16, np.int64)
    best_nib = np.zeros((nb, per_block - 2, ch), np.int64)
    for k, (c0, c1) in enumerate(ADPCM_COEF):
        res = np.abs(x[:, 2:] - trunc_div(x[:, 1:-1] * c0 + x[:, :-2] * c1))
        first = np.maximum(np.abs(x[:, 2] - trunc_div(x[:, 1] * c0 + x[:, 0] * c1)), 1)
        for delta in (res.mean(axis=1) / 2, res.mean(axis=1) / 4, first / 4, first / 8):
            delta = np.clip(delta.astype(np.int64), 16, 32767)
            pred = np.full((nb, ch), k, np.int64)
            nib, err = run(pred, delta)
            better = err < best_err
            best_err = np.where(better, err, best_err)
            best_pred = np.where(better, pred, best_pred)
            best_delta = np.where(better, delta, best_delta)
            best_nib = np.where(better[:, None, :], nib, best_nib)
    flat = best_nib.reshape(nb, -1)                          # (sample, channel) interleaved per block
    body = ((flat[:, 0::2] << 4) | flat[:, 1::2]).astype(np.uint8)
    head = np.concatenate([best_pred.astype(np.uint8),
                           best_delta.astype("<i2").view(np.uint8).reshape(nb, -1),
                           x[:, 1].astype("<i2").view(np.uint8).reshape(nb, -1),
                           x[:, 0].astype("<i2").view(np.uint8).reshape(nb, -1)], axis=1)
    blocks = np.concatenate([head, body], axis=1)
    pad = align - blocks.shape[1]
    if pad > 0:
        blocks = np.concatenate([blocks, np.zeros((nb, pad), np.uint8)], axis=1)
    return blocks.tobytes()


def export_waves(work: Path, payload: bytes) -> list[dict]:
    """PCM entries as waves/NNNN.wav (16-bit PCM WAV). MS-ADPCM entries are listed but not exported (decoding is
    in the runtime; re-encoding ADPCM is not implemented)."""
    wb, out = wavebank(payload), []
    folder = work / "waves"
    folder.mkdir(parents=True, exist_ok=True)
    data0 = wb["regions"][4][0]
    for i, e in enumerate(wb["entries"]):
        raw = payload[data0 + e["offset"]:data0 + e["offset"] + e["length"]]
        if e["codec"] == 0 and e["bits16"]:
            pcm = raw
        elif e["codec"] == 2:  # MS-ADPCM: exported decoded; re-encoded on import (same block size)
            samples = struct.unpack_from("<I", payload, e["meta"])[0] >> 4
            values = adpcm_decode(raw, e["channels"], adpcm_block_align(e), samples)
            pcm = struct.pack(f"<{len(values)}h", *values)
        else:
            continue
        ch, rate = e["channels"], e["rate"]
        wav = (b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " +
               struct.pack("<IHHIIHH", 16, 1, ch, rate, rate * ch * 2, ch * 2, 16) + b"data" +
               struct.pack("<I", len(pcm)) + pcm)
        name = f"{i:04d}.wav"
        (folder / name).write_bytes(wav)
        out.append({"index": i, "name": name, "wav_sha256": hashlib.sha256(wav).hexdigest(),
                    "codec": "adpcm" if e["codec"] == 2 else "pcm"})
    return out


def apply_waves(work: Path, info: dict, payload: bytes) -> bytes:
    edits = {}
    for w in info.get("waves", []):
        wav = (work / "waves" / w["name"]).read_bytes()
        if hashlib.sha256(wav).hexdigest() == w["wav_sha256"]:
            continue
        if wav[:4] != b"RIFF" or wav[8:12] != b"WAVE":
            raise SystemExit(f"{w['name']}: not a WAV file")
        p, fmt, data = 12, None, None
        while p + 8 <= len(wav):
            tag, size = wav[p:p + 4], struct.unpack_from("<I", wav, p + 4)[0]
            if tag == b"fmt ":
                fmt = struct.unpack_from("<HHIIHH", wav, p + 8)
            elif tag == b"data":
                data = wav[p + 8:p + 8 + size]
            p += 8 + size + (size & 1)
        edits[w["index"]] = (fmt, data)
    if not edits:
        return payload
    d = bytearray(payload)
    wb = wavebank(payload)
    data0, data_len = wb["regions"][4]
    if data0 + data_len != len(d):
        raise SystemExit("wave data is not the bank's last region: resizing is not supported")
    frames = {}
    for i, (fmt, data) in list(edits.items()):
        e = wb["entries"][i]
        if fmt is None or data is None or fmt[0] != 1 or fmt[1] != e["channels"] or fmt[2] != e["rate"] or fmt[5] != 16:
            raise SystemExit(f"wave {i}: the WAV must stay 16-bit PCM, {e['channels']} channel(s), {e['rate']} Hz")
        frames[i] = len(data) // (2 * e["channels"])
        if e["codec"] == 2:  # back to MS-ADPCM with the entry's block size
            values = list(struct.unpack(f"<{len(data) // 2}h", data[:len(data) // 2 * 2]))
            edits[i] = (fmt, adpcm_encode(values, e["channels"], adpcm_block_align(e)))
    # rebuild the wave data: every entry in order of its original offset, aligned, edits substituted
    blob, placed = bytearray(), {}
    for i, e in sorted(enumerate(wb["entries"]), key=lambda t: t[1]["offset"]):
        chunk = edits[i][1] if i in edits else bytes(d[data0 + e["offset"]:data0 + e["offset"] + e["length"]])
        blob += b"\0" * (-len(blob) % wb["align"])
        placed[i] = (len(blob), len(chunk))
        blob += chunk
    for i, e in enumerate(wb["entries"]):
        off, length = placed[i]
        struct.pack_into("<2I", d, e["meta"] + 8, off, length)
        if i in edits:  # duration (samples per channel, << 4 in flagsAndDuration) follows the new length
            fad = struct.unpack_from("<I", d, e["meta"])[0]
            samples = frames[i]
            struct.pack_into("<I", d, e["meta"], (fad & 0xF) | (samples << 4))
            struct.pack_into("<2I", d, e["meta"] + 16, 0, 0) if struct.unpack_from("<I", d, e["meta"] + 20)[0] > samples else None
    struct.pack_into("<I", d, 12 + 8 * 4 + 4, len(blob))
    return bytes(d[:data0]) + bytes(blob)


CLIP_MAGIC = 0x013290DD
CHANNELS = ("translation", "rotation", "scale")


def clip_layout(d: bytes) -> dict:
    """.rra / .rrl clip (docs/ANIMATION_FORMAT.md): magic 0x013290DD; at 0xA0 the track table offset, track count,
    key offset, track count, frame count, end offset (relative to 0x20); 160-byte tracks (joint name[128], then
    (first key, key count) for translation / rotation / scale); 20-byte keys (frame u32, x, y, z, w)."""
    if struct.unpack_from("<I", d, 0)[0] != CLIP_MAGIC:
        raise SystemExit("not an .rra / .rrl clip")
    toff, tcount, koff, _, frames, _ = struct.unpack_from("<6I", d, 0xA0)
    tracks = []
    for i in range(tcount):
        b = 0x20 + toff + 160 * i
        name = d[b:b + 128].split(b"\0", 1)[0].decode("ascii", "replace")
        ch = struct.unpack_from("<6I", d, b + 128)
        tracks.append({"joint": name, "channels": [(ch[2 * c], ch[2 * c + 1]) for c in range(3)]})
    return {"keys": 0x20 + koff, "frames": frames, "tracks": tracks}


def clip_to_json(d: bytes) -> str:
    lay = clip_layout(d)
    out = {"frames": lay["frames"], "tracks": []}
    for t in lay["tracks"]:
        rec = {"joint": t["joint"]}
        for name, (first, count) in zip(CHANNELS, t["channels"]):
            keys = []
            for k in range(first, first + count):
                frame, x, y, z, w = struct.unpack_from("<I4f", d, lay["keys"] + 20 * k)
                keys.append([frame, x, y, z, w])
            rec[name] = keys
        out["tracks"].append(rec)
    return json.dumps(out, indent=1) + "\n"


def export_clips(work: Path) -> list[dict]:
    """Each .rra / .rrl also as anims/<name>.json: per joint track, [frame, x, y, z, w] keys for translation,
    rotation (quaternion) and scale. Values and frames can be edited; the number of keys per channel must stay
    (the key table is not re-laid out). .rrt (texture animation) is not decoded yet: bytes only."""
    out = []
    for f in sorted([*(work / "files").glob("*.rra"), *(work / "files").glob("*.rrl")]):
        text = clip_to_json(f.read_bytes())
        target = work / "anims" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_clips(work: Path, info: dict) -> None:
    for c in info.get("clips", []):
        text = (work / "anims" / (c["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == c["json_sha256"]:
            continue
        f = work / "files" / c["name"]
        d = bytearray(f.read_bytes())
        lay = clip_layout(bytes(d))
        edited = json.loads(text)
        if len(edited["tracks"]) != len(lay["tracks"]):
            raise SystemExit(f"{c['name']}.json: track count changed")
        for t, e in zip(lay["tracks"], edited["tracks"]):
            for name, (first, count) in zip(CHANNELS, t["channels"]):
                keys = e[name]
                if len(keys) != count:
                    raise SystemExit(f"{c['name']}.json: {e['joint']} {name}: key count changed ({count} -> {len(keys)})")
                for k, key in enumerate(keys):
                    struct.pack_into("<I4f", d, lay["keys"] + 20 * (first + k), int(key[0]), *map(float, key[1:5]))
        f.write_bytes(bytes(d))


def gfx_records(d: bytes) -> list[tuple[int, int, int]]:
    """Effect .gfx records (docs/GFX_FORMAT.md): from 0x28 to header[9], {u32 size, u32 type, u32 address, payload}.
    Returns (offset, size, type)."""
    if len(d) < 0x28 or struct.unpack_from("<I", d, 4)[0] != 20090327:
        raise SystemExit("not an effect .gfx")
    end = min(struct.unpack_from("<I", d, 36)[0], len(d))
    out, off = [], 0x28
    while off + 12 <= end:
        size, kind = struct.unpack_from("<2I", d, off)
        if size < 12:
            break
        out.append((off, min(size, end - off), kind))
        off += size
    return out


def gfx_string(d: bytes, off: int, size: int):
    """A type-1 record holding NUL-terminated printable UTF-16LE text (texture paths, REPEAT). Type 1 is also a
    composite node class, so strings are recognised by content, not by record size."""
    # payload: u32 byte length, then the UTF-16LE text (record ef_Cdus02c @460: 104, "W:\Gemini\...\ef_kumoW.dds")
    raw = d[off + 16:off + size]
    for k in range(0, len(raw) - 1, 2):
        if raw[k:k + 2] == b"\0\0":
            text = raw[:k].decode("utf-16-le", "replace")
            return text if len(text) >= 2 and all(32 <= ord(c) < 127 for c in text) else None
    return None


def gfx_to_json(d: bytes) -> str:
    """Editable leaves: type 2 integers, type 3 floats, type 0 3-vectors, odd-sized type-1 UTF-16 strings
    (texture paths, REPEAT). Field meanings are open (docs/GFX_FORMAT.md), so leaves are listed by record offset."""
    leaves = []
    for off, size, kind in gfx_records(d):
        if kind == 2 and size == 16:
            leaves.append({"at": off, "int": struct.unpack_from("<i", d, off + 12)[0]})
        elif kind == 3 and size == 16:
            leaves.append({"at": off, "float": struct.unpack_from("<f", d, off + 12)[0]})
        elif kind == 0 and size == 24:
            leaves.append({"at": off, "vec3": list(struct.unpack_from("<3f", d, off + 12))})
        elif kind == 1 and (text := gfx_string(d, off, size)) is not None:
            leaves.append({"at": off, "string": text})
    return json.dumps({"leaves": leaves}, indent=1, ensure_ascii=False) + "\n"


def export_effects(work: Path) -> list[dict]:
    """Each effect .gfx (header date stamp 20090327) also as effects/<name>.json. Values can be edited; a string
    keeps its length (the record size is fixed). The composite node structure is not editable here."""
    out = []
    for f in sorted((work / "files").glob("*.gfx")):
        d = f.read_bytes()
        if len(d) < 8 or struct.unpack_from("<I", d, 4)[0] != 20090327:
            continue
        text = gfx_to_json(d)
        target = work / "effects" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_effects(work: Path, info: dict) -> None:
    for e in info.get("effects", []):
        text = (work / "effects" / (e["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == e["json_sha256"]:
            continue
        f = work / "files" / e["name"]
        d = bytearray(f.read_bytes())
        sizes = {off: size for off, size, _ in gfx_records(bytes(d))}
        for leaf in json.loads(text)["leaves"]:
            at = leaf["at"]
            if at not in sizes:
                raise SystemExit(f"{e['name']}.json: no record at {at}")
            if "int" in leaf:
                struct.pack_into("<i", d, at + 12, int(leaf["int"]))
            elif "float" in leaf:
                struct.pack_into("<f", d, at + 12, float(leaf["float"]))
            elif "vec3" in leaf:
                struct.pack_into("<3f", d, at + 12, *map(float, leaf["vec3"]))
            elif "string" in leaf:
                old = gfx_string(bytes(d), at, sizes[at])
                new = leaf["string"].encode("utf-16-le")
                if old is None or len(leaf["string"]) != len(old):
                    raise SystemExit(f"{e['name']}.json: string at {at} must keep its length")
                d[at + 16:at + 16 + len(new)] = new  # after the u32 byte length; same length keeps it valid
        f.write_bytes(bytes(d))


def navmesh_tris(d: bytes) -> list[int]:
    """navi000.spd 'navm' (src/runtime/navmesh.cpp): version 1, triangle count, offset table; each record is 32 bytes
    (zero in the shipped data), three float3 vertices at +32, a neighbour count at +68 and the neighbour indices.
    Returns the record offsets."""
    if d[:4] != b"navm" or struct.unpack_from("<I", d, 4)[0] != 1:
        raise SystemExit("not a navm navigation mesh")
    n = struct.unpack_from("<I", d, 8)[0]
    return [struct.unpack_from("<I", d, 12 + 4 * i)[0] for i in range(n)]


def export_navmeshes(work: Path) -> list[dict]:
    """Each navm .spd as models/<name>.obj: one triangle per record (3 own vertices, in record order). Vertex
    positions can be edited; the triangle count and the neighbour links stay (they are not rebuilt)."""
    out = []
    for f in sorted((work / "files").glob("*.spd")):
        d = f.read_bytes()
        if d[:4] != b"navm":
            continue
        lines = ["# navm exported by asset_pipeline.py: one triangle per record"]
        for k, off in enumerate(navmesh_tris(d)):
            for j in range(3):
                x, y, z = struct.unpack_from("<3f", d, off + 32 + 12 * j)
                lines.append(f"v {x:.9g} {y:.9g} {z:.9g}")
            lines.append(f"f {3 * k + 1} {3 * k + 2} {3 * k + 3}")
        text = "\n".join(lines) + "\n"
        target = work / "models" / (f.name + ".obj")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "obj_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_navmeshes(work: Path, info: dict) -> None:
    for m in info.get("navmeshes", []):
        text = (work / "models" / (m["name"] + ".obj")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["obj_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        tris = navmesh_tris(bytes(d))
        verts = [[float(x) for x in line.split()[1:4]] for line in text.splitlines() if line.startswith("v ")]
        if len(verts) != 3 * len(tris):
            raise SystemExit(f"{m['name']}.obj: {len(verts)} vertices, the mesh needs {3 * len(tris)}")
        for k, off in enumerate(tris):
            for j in range(3):
                struct.pack_into("<3f", d, off + 32 + 12 * j, *verts[3 * k + j])
        f.write_bytes(bytes(d))


def gpt_paths(d: bytes) -> list[dict]:
    """Stage .gpt (docs/STAGE_FORMAT.md, read by Game::ParseGpt): u32 count, count x 52-byte records {char name[20];
    u8 opaque[12]; u32 points; u32 loop; u32 offset; f32 spacing; f32 lastSegment}, then each record's float3 points."""
    n = struct.unpack_from("<I", d, 0)[0]
    if n > 4096 or 4 + 52 * n > len(d):
        raise SystemExit("not a .gpt path file")
    out = []
    for i in range(n):
        r = 4 + 52 * i
        cnt, loop, off, spacing, last = struct.unpack_from("<IIIff", d, r + 32)
        out.append({"name": d[r:r + 20].split(b"\0")[0].decode("ascii"), "loop": bool(loop), "spacing": spacing,
                    "lastSegment": last, "points": [list(struct.unpack_from("<3f", d, off + 12 * k)) for k in range(cnt)]})
    return out


def export_paths(work: Path) -> list[dict]:
    """Each .gpt as paths/<name>.json: name, loop flag and the point list per path (points can be moved, added or
    removed: the file is rebuilt, lastSegment recomputed). Unedited files are packed byte-for-byte."""
    out = []
    for f in sorted((work / "files").glob("*.gpt")):
        text = json.dumps({"paths": gpt_paths(f.read_bytes())}, indent=1) + "\n"
        target = work / "paths" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_paths(work: Path, info: dict) -> None:
    import math
    for m in info.get("paths", []):
        text = (work / "paths" / (m["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["json_sha256"]:
            continue
        f = work / "files" / m["name"]
        old = f.read_bytes()
        paths = json.loads(text)["paths"]
        head, body = bytearray(), bytearray()
        base = 4 + 52 * len(paths)
        for i, p in enumerate(paths):
            pts = p["points"]
            if len(pts) < 2:
                raise SystemExit(f"{m['name']}: path {p['name']} needs at least two points")
            name = p["name"].encode("ascii")
            if len(name) > 19:
                raise SystemExit(f"{m['name']}: path name {p['name']} longer than 19 characters")
            r = 4 + 52 * i
            # name padding and the 12 opaque bytes kept from the record at the same index (zeros for new ones)
            rec = bytearray(old[r:r + 52]) if r + 52 <= 4 + 52 * struct.unpack_from("<I", old, 0)[0] else bytearray(52)
            rec[0:20] = name + rec[len(name):20] if rec[len(name)] == 0 else name + b"\0" * (20 - len(name))
            # lastSegment: the shipped value (its rounding differs from a float distance) while the path still ends
            # on the same two points; recomputed when the ending was edited
            prev = next((q for q in gpt_paths(old) if q["name"] == p["name"]), None)
            same_end = prev and [list(map(float, q)) for q in pts[-2:]] == prev["points"][-2:]
            last = p.get("lastSegment", 0.0) if same_end else math.dist(pts[-2], pts[-1])
            struct.pack_into("<IIIff", rec, 32, len(pts), 1 if p.get("loop") else 0, base + len(body),
                             float(p.get("spacing", 100.0)), last)
            head += rec
            for q in pts:
                body += struct.pack("<3f", *map(float, q))
        f.write_bytes(struct.pack("<I", len(paths)) + bytes(head) + bytes(body))


def rrt_tracks(d: bytes) -> list[dict]:
    """Stage .rrt UV animation (docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md; read by the runtime's BindUvAnimations):
    five u32 at 0xA0 (track offset, count, key offset, count, frames; offsets from 0x20), 160-byte tracks (name[128],
    three (firstKey, keyCount) channels, 8 bytes), 20-byte keys (u32 frame, float4). Returns each track with the
    absolute offset of every key, per channel."""
    if struct.unpack_from("<I", d, 0)[0] != 0x013290DD or struct.unpack_from("<I", d, 0xC)[0] != len(d):
        raise SystemExit("not an .rrt UV animation")
    to, tc, ko = struct.unpack_from("<3I", d, 0xA0)
    out = []
    for i in range(tc):
        t = 0x20 + to + 160 * i
        ch = struct.unpack_from("<6I", d, t + 128)
        out.append({"name": d[t:t + 128].split(b"\0")[0].decode("ascii"),
                    "channels": [[0x20 + ko + 20 * (ch[2 * c] + k) for k in range(ch[2 * c + 1])] for c in range(3)]})
    return out


def route_graph(d: bytes) -> dict:
    """Bot route graph 'spd_' (path000.spd; work/claude/extract_20261110/FINDINGS.md section 14a): version 1, node /
    edge / group counts at +0x08 / +0x0C / +0x10, then their u32 absolute-offset arrays from +0x14. Node: float3
    position, float at +0x0C (INFERRED clearance radius), incident count +0x34, list offset +0x38, edge ids from +0x3C.
    Edge (48 bytes): node ids +0x00 / +0x04, kind +0x08 (1 = never a nearest start / goal edge, 439E00; INFERRED drop),
    value +0x0C = direction (RECOVERED 43AF8A: 0 two-way, 1 first->second only, 2 second->first only), override +0x14
    (-1 = use +0x0C), team tag +0x10 (437AA0: -1 closed, -2 closed to team 0, -3 closed to team 1)."""
    if d[:4] != b"spd_" or struct.unpack_from("<I", d, 4)[0] != 1:
        raise SystemExit("not a version-1 spd_ route graph")
    nn, ne, ng = struct.unpack_from("<3I", d, 8)
    no = struct.unpack_from(f"<{nn}I", d, 0x14)
    eo = struct.unpack_from(f"<{ne}I", d, 0x14 + 4 * nn)
    return {"nodes": list(no), "edges": list(eo), "groups": ng}


def export_route_graphs(work: Path) -> list[dict]:
    """Each spd_ graph as graphs/<name>.json: node positions and radius, edge kind / value / override. Values can be
    edited; counts, node ids, incidence lists and groups stay (patched in place). The rebuild's bots do not read this
    graph yet (they route on the navm mesh), so edits are verified by the import round trip only."""
    out = []
    for f in sorted((work / "files").glob("*.spd")):
        d = f.read_bytes()
        if d[:4] != b"spd_":
            continue
        g = route_graph(d)
        nodes = [{"pos": list(struct.unpack_from("<3f", d, o)), "radius": struct.unpack_from("<f", d, o + 12)[0],
                  "tag": struct.unpack_from("<i", d, o + 0x14)[0]} for o in g["nodes"]]
        edges = [dict(zip(("a", "b", "kind", "value"), struct.unpack_from("<4I", d, o)),
                      tag=struct.unpack_from("<i", d, o + 0x10)[0], override=struct.unpack_from("<i", d, o + 0x14)[0])
                 for o in g["edges"]]
        text = json.dumps({"nodes": nodes, "edges": edges}, indent=0) + "\n"
        target = work / "graphs" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_route_graphs(work: Path, info: dict) -> None:
    for m in info.get("route_graphs", []):
        text = (work / "graphs" / (m["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["json_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        g = route_graph(bytes(d))
        edited = json.loads(text)
        if len(edited["nodes"]) != len(g["nodes"]) or len(edited["edges"]) != len(g["edges"]):
            raise SystemExit(f"{m['name']}: node / edge counts must stay {len(g['nodes'])} / {len(g['edges'])}")
        for n, o in zip(edited["nodes"], g["nodes"]):
            struct.pack_into("<4f", d, o, *map(float, n["pos"]), float(n["radius"]))
            struct.pack_into("<i", d, o + 0x14, int(n["tag"]))
        for e, o in zip(edited["edges"], g["edges"]):
            if struct.unpack_from("<2I", d, o) != (e["a"], e["b"]):
                raise SystemExit(f"{m['name']}: edge node ids cannot change (incidence lists are not rebuilt)")
            struct.pack_into("<2I", d, o + 8, int(e["kind"]), int(e["value"]))
            struct.pack_into("<2i", d, o + 0x10, int(e["tag"]), int(e["override"]))
        f.write_bytes(bytes(d))


def export_uv_anims(work: Path) -> list[dict]:
    """Each .rrt as anims/<name>.json: per track and channel, the keys [frame, x, y, z, w] (x / y: the U / V texture
    offset the runtime applies). Values can be edited; the key and track counts stay (the file is patched in place)."""
    out = []
    for f in sorted((work / "files").glob("*.rrt")):
        d = f.read_bytes()
        tracks = [{"name": t["name"], "channels": [[[struct.unpack_from("<I", d, o)[0], *struct.unpack_from("<4f", d, o + 4)]
                                                     for o in ch] for ch in t["channels"]]} for t in rrt_tracks(d)]
        text = json.dumps({"frames": struct.unpack_from("<I", d, 0xB0)[0], "tracks": tracks}, indent=1) + "\n"
        target = work / "anims" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_uv_anims(work: Path, info: dict) -> None:
    for m in info.get("uv_anims", []):
        text = (work / "anims" / (m["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["json_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        edited = json.loads(text)
        layout = rrt_tracks(bytes(d))
        if len(edited["tracks"]) != len(layout):
            raise SystemExit(f"{m['name']}: {len(edited['tracks'])} tracks, the file has {len(layout)}")
        struct.pack_into("<I", d, 0xB0, int(edited["frames"]))
        for t, lay in zip(edited["tracks"], layout):
            for c, (keys, offs) in enumerate(zip(t["channels"], lay["channels"])):
                if len(keys) != len(offs):
                    raise SystemExit(f"{m['name']} {lay['name']} channel {c}: {len(keys)} keys, the file has {len(offs)}")
                for k, o in zip(keys, offs):
                    struct.pack_into("<I4f", d, o, int(k[0]), *map(float, k[1:5]))
        f.write_bytes(bytes(d))


MTF_CONTAINERS = {b"MFT0", b"SCL0", b"SCT0", b"GEL0", b"GET0", b"CLT0", b"PLT0", b"VSL0", b"SPT0", b"CLL0", b"PLL0",
                  b"CSL0"}


def mtf_layout(d: bytes) -> dict:
    """Stage .mtf (docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md, "MTF geometry and attribute groups"): chunks of
    tag[4], u32 total size (header included), kind[4]; RIFF/LIST containers. ARR0: six u32 at +0x0C (type name
    offset/length, semantic name offset/length, scalar count, data offset). The coordinate SCT0 holds float3 vertices;
    each PLT0 has a PLH0 (its second string pair names the attribute, e.g. AT_000) and a u16 triangle-index ARR0.
    Returns the vertex data offset / count and the groups (attribute name, index data offset / count)."""
    if d[:4] != b"RIFF" or d[8:12] != b"MFT0":
        raise SystemExit("not an MFT0 .mtf")
    chunks = []

    def walk(off, end, parents):
        while off + 12 <= end:
            tag, size, kind = d[off:off + 4], struct.unpack_from("<I", d, off + 4)[0], d[off + 8:off + 12]
            if size < 12 or off + size > end:
                raise SystemExit(f".mtf: bad chunk at {off}")
            chunks.append((off, tag, kind, parents))
            if tag == b"LIST" or kind in MTF_CONTAINERS:
                walk(off + 12, off + size, parents + [kind])
            off += size
    walk(0, len(d), [])
    pool = next(off for off, _, kind, par in chunks if kind == b"ARR0" and par and par[-1] == b"SPT0")
    pool_data = pool + struct.unpack_from("<I", d, pool + 0x20)[0]
    text = lambda o, n: d[pool_data + o:pool_data + o + n].decode("ascii", "replace")
    coords = [off for off, _, kind, par in chunks if kind == b"ARR0" and par and par[-1] == b"SCT0"]
    if len(coords) != 1:
        raise SystemExit(f".mtf: {len(coords)} coordinate arrays (one expected)")
    c = coords[0]
    out = {"vertex_offset": c + struct.unpack_from("<I", d, c + 0x20)[0],
           "vertex_count": struct.unpack_from("<I", d, c + 0x1C)[0] // 3, "groups": []}
    for off, _, kind, par in chunks:
        if kind != b"PLT0":
            continue
        head = next(o for o, _, k, p in chunks if k == b"PLH0" and o > off)
        arr = next(o for o, _, k, p in chunks if k == b"ARR0" and o > off)
        so, sn = struct.unpack_from("<2I", d, head + 0x14)
        out["groups"].append({"name": text(so, sn), "offset": arr + struct.unpack_from("<I", d, arr + 0x20)[0],
                              "count": struct.unpack_from("<I", d, arr + 0x1C)[0]})
    return out


def export_surfaces(work: Path) -> list[dict]:
    """Each .mtf as models/<name>.obj: the coordinate array as v lines, one g <attribute> group per PLT0 with its
    triangles. Vertex positions can be edited (counts, groups and indices stay; the file is patched in place). No
    runtime consumer reads .mtf yet (the native loader / surface rules are not recovered): edits are verified by the
    import round trip only."""
    out = []
    for f in sorted((work / "files").glob("*.mtf")):
        d = f.read_bytes()
        lay = mtf_layout(d)
        lines = [f"# {f.name} exported by asset_pipeline.py: vertices, then one group per attribute"]
        for i in range(lay["vertex_count"]):
            x, y, z = struct.unpack_from("<3f", d, lay["vertex_offset"] + 12 * i)
            lines.append(f"v {x:.9g} {y:.9g} {z:.9g}")
        for g in lay["groups"]:
            lines.append(f"g {g['name']}")
            idx = struct.unpack_from(f"<{g['count']}H", d, g["offset"])
            for k in range(0, g["count"] - 2, 3):
                lines.append(f"f {idx[k] + 1} {idx[k + 1] + 1} {idx[k + 2] + 1}")
        text = "\n".join(lines) + "\n"
        target = work / "models" / (f.name + ".obj")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "obj_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_surfaces(work: Path, info: dict) -> None:
    for m in info.get("surfaces", []):
        text = (work / "models" / (m["name"] + ".obj")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["obj_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        lay = mtf_layout(bytes(d))
        verts = [[float(x) for x in line.split()[1:4]] for line in text.splitlines() if line.startswith("v ")]
        if len(verts) != lay["vertex_count"]:
            raise SystemExit(f"{m['name']}.obj: {len(verts)} vertices, the file needs {lay['vertex_count']}")
        for i, v in enumerate(verts):
            struct.pack_into("<3f", d, lay["vertex_offset"] + 12 * i, *v)
        f.write_bytes(bytes(d))


def compress_movies(work: Path, info: dict) -> None:
    for m in info.get("expanded_movies", []):
        f = work / "files" / m["name"]
        d = f.read_bytes()
        if hashlib.sha256(d).hexdigest() == m["expanded_sha256"]:
            f.write_bytes((work / "original_movies" / m["name"]).read_bytes())  # unedited: original bytes
        elif d[:3] == b"GFX":
            f.write_bytes(b"CFX" + d[3:4] + struct.pack("<I", len(d)) + zlib.compress(d[8:], 9))


def payload_of(work: Path, info: dict) -> bytes:
    if info["kind"] == "bres":
        apply_models(work, info)
        apply_collisions(work, info)
        apply_clips(work, info)
        apply_effects(work, info)
        apply_navmeshes(work, info)
        apply_paths(work, info)
        apply_uv_anims(work, info)
        apply_surfaces(work, info)
        apply_route_graphs(work, info)
        compress_movies(work, info)
        payload = bres_tool.pack(work / "files")
        for m in info.get("expanded_movies", []):  # leave the work tree editable (expanded) again
            f = work / "files" / m["name"]
            d = f.read_bytes()
            if d[:3] == b"CFX":
                body = zlib.decompress(d[8:])
                f.write_bytes(b"GFX" + d[3:4] + struct.pack("<I", 8 + len(body)) + body)
        return payload
    payload = (work / ("payload.json" if info["kind"] == "json" else "payload.bin")).read_bytes()
    return apply_waves(work, info, payload) if info.get("waves") else payload


def import_(work: Path, overlay: Path) -> dict:
    info = json.loads((work / SOURCE).read_text(encoding="utf-8"))
    payload = payload_of(work, info)
    out = encode_bfbr(payload, compress=info["zres"]) if info["bfbr"] else payload
    dst = overlay / info["rel"]
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(out)
    record = {"rel": info["rel"], "payload_sha256": hashlib.sha256(payload).hexdigest(),
              "changed": hashlib.sha256(payload).hexdigest() != info["payload_sha256"], "bfbr": info["bfbr"]}
    manifest = overlay / "overlay.json"
    entries = json.loads(manifest.read_text(encoding="utf-8")) if manifest.exists() else {}
    entries[info["rel"]] = record
    manifest.write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")
    return record


def verify(overlay: Path) -> list[str]:
    problems = []
    entries = json.loads((overlay / "overlay.json").read_text(encoding="utf-8"))
    for rel, rec in entries.items():
        raw = (overlay / rel).read_bytes()
        try:
            payload = decode_bfbr(raw) if rec["bfbr"] else raw  # strict: no Adler exception for our own output
        except Exception as e:  # noqa: BLE001 - report every file
            problems.append(f"{rel}: {e}")
            continue
        if hashlib.sha256(payload).hexdigest() != rec["payload_sha256"]:
            problems.append(f"{rel}: payload hash differs from the import record")
        if is_bres(payload):
            try:
                bres_tool.extract(payload, overlay / ".verify" / rel)
            except Exception as e:  # noqa: BLE001
                problems.append(f"{rel}: BRES does not parse: {e}")
    shutil.rmtree(overlay / ".verify", ignore_errors=True)
    return problems


def main(argv: list[str]) -> int:
    if len(argv) >= 3 and argv[0] == "export":
        info = export(argv[1], Path(argv[2]))
        print(f"exported {info['rel']} ({info['kind']}, bfbr {info['bfbr']}, zres {info['zres']}) -> {argv[2]}")
        return 0
    if len(argv) >= 3 and argv[0] == "import":
        rec = import_(Path(argv[1]), Path(argv[2]))
        print(f"imported {rec['rel']} -> {argv[2]} (changed {rec['changed']}, payload {rec['payload_sha256'][:16]})")
        return 0
    if len(argv) >= 2 and argv[0] == "verify":
        problems = verify(Path(argv[1]))
        for p in problems:
            print("FAIL", p)
        print(f"verify: {len(problems)} problem(s)")
        return 1 if problems else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
