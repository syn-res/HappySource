"""Regression checks for the XACT audio module (src/runtime/audio.*).

Expected values come from independent sources: raw wave-bank bytes read here in Python, and ffmpeg's MS-ADPCM
decoder for the BGM bank. Usage: python src/tests/run_audio_tests.py   (HWRT_EXE overrides the binary)
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = Path(os.environ.get("HWRT_EXE", ROOT / "build/runtime/Release/hwrt.exe"))
AUDIO = ROOT / "Data/audio"
FFMPEG = shutil.which("ffmpeg")


def run(*args):
    return subprocess.run([str(EXE), *map(str, args)], capture_output=True, text=True, timeout=600)


def xwb_entry(bank, index):
    """(format dict, raw wave bytes) straight from the .xwb (v46 layout, 24-byte metadata)."""
    d = (AUDIO / f"{bank}.xwb").read_bytes()
    regions = [struct.unpack_from("<II", d, 12 + 8 * i) for i in range(5)]
    meta = regions[1][0] + 24 * index
    dur, fmt, off, length, loop_start, loop_len = struct.unpack_from("<6I", d, meta)
    f = dict(codec=fmt & 3, ch=(fmt >> 2) & 7, rate=(fmt >> 5) & 0x3FFFF, block=(fmt >> 23) & 0xFF,
             samples=dur >> 4, loop=(loop_start, loop_len))
    start = regions[4][0] + off
    return f, d[start:start + length]


def wav_samples(path):
    d = Path(path).read_bytes()
    i = d.index(b"data")
    n = struct.unpack_from("<I", d, i + 4)[0]
    return d[i + 8:i + 8 + n]


def adpcm_wav(f, raw):
    ch, rate = f["ch"], f["rate"]
    align = (f["block"] + 22) * ch
    per_block = (align - 7 * ch) * 2 // ch + 2
    coefs = [(256, 0), (512, -256), (0, 0), (192, 64), (240, 0), (460, -208), (392, -232)]
    ext = struct.pack("<HH", per_block, 7) + b"".join(struct.pack("<hh", *c) for c in coefs)
    fmt = struct.pack("<HHIIHHH", 2, ch, rate, rate * align // per_block, align, 4, len(ext)) + ext
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(raw)) + raw
    return b"RIFF" + struct.pack("<I", len(body)) + body


def test_banks_and_cues_resolve():
    r = run("--audio-check")
    out = r.stdout
    assert "soundbank BGM: cues=41 resolved=41 unresolved=0" in out, out
    assert "soundbank Voice: cues=30 resolved=30 unresolved=0" in out, out
    assert "soundbank Se: cues=615 resolved=607 unresolved=8" in out, out
    unresolved = sorted(re.findall(r"^unresolved (\S+):", out, re.M))
    assert unresolved == ["Se/JIN10021", "Se/SE061001", "Se/SE061003", "Se/SE070200", "Se/SE070210", "Se/SE081200",
                          "Se/SE120130", "Se/SE140350"], unresolved
    for line in ["wavebank BGM: entries=27 pcm=0 adpcm=27", "wavebank Se: entries=1142 pcm=1142 adpcm=0",
                 "wavebank Se2: entries=39 pcm=39", "wavebank Voice: entries=349 pcm=349", "wavebank BGM2: entries=2"]:
        assert line in out, (line, out)
    assert r.returncode == 1  # incomplete coverage is reported through the exit code


def test_pcm_export_is_bank_bytes():
    f, raw = xwb_entry("Se", 0)
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "se0.wav"
        r = run("--export-wave", "Se:0", out)
        assert r.returncode == 0, r.stdout + r.stderr
        assert wav_samples(out) == raw
    assert f"header_samples={f['samples']} decoded_samples={f['samples']}" in r.stdout, r.stdout


def test_adpcm_matches_ffmpeg():
    if not FFMPEG:
        raise RuntimeError("ffmpeg not on PATH: needed as the independent MS-ADPCM reference")
    f, raw = xwb_entry("BGM", 7)
    assert f["codec"] == 2 and f["ch"] == 2
    with tempfile.TemporaryDirectory() as tmp:
        src, ref, ours = Path(tmp) / "in.wav", Path(tmp) / "ref.raw", Path(tmp) / "ours.wav"
        src.write_bytes(adpcm_wav(f, raw))
        subprocess.run([FFMPEG, "-v", "error", "-i", str(src), "-f", "s16le", "-acodec", "pcm_s16le", str(ref)], check=True)
        r = run("--export-wave", "BGM:7", ours)
        assert r.returncode == 0, r.stdout + r.stderr
        a, b = wav_samples(ours), ref.read_bytes()
    n = f["samples"] * f["ch"] * 2
    assert len(a) == n, (len(a), n)
    assert a == b[:n], next(i for i in range(n) if a[i] != b[i])


def test_stage_bgm_cue_plays():
    # gemini_stage_table.json sligB "BgmId" : 10001 -> cue BGM10001 (BgmID -> BGM%05d, docs/ASSET_MAP.md)
    r = run("--play-cue", "BGM10001", "--play-seconds", 0)
    assert r.returncode == 0, r.stdout + r.stderr
    r = run("--play-cue", "BGM99999", "--play-seconds", 0)
    assert r.returncode == 1 and "unknown cue BGM99999" in r.stderr, r.stderr


def main():
    tests = [(n, f) for n, f in globals().items() if n.startswith("test_") and callable(f)]
    failed = 0
    for name, fn in tests:
        try:
            fn()
            print("PASS", name)
        except Exception as e:  # noqa: BLE001
            failed += 1
            print("FAIL", name, "-", repr(e)[:2000])
    print(f"{len(tests) - failed}/{len(tests)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
