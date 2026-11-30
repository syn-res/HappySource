"""Clone-profile key-help checks: languages, pad/keyboard glyphs, resolutions, screens (research; read-only on Data)."""
import os, subprocess, sys
from pathlib import Path
from PIL import Image
ROOT = Path(__file__).resolve().parents[4]
EXE = ROOT / "build/claude-dev/Release/hwrt.exe"
OUT = Path(__file__).resolve().parent

def shot(name, *args, size="1280x720"):
    bmp = OUT / (name + ".bmp")
    r = subprocess.run([str(EXE), "--ui", "flow", *args, "--size", size, "--screenshot", str(bmp)], capture_output=True,
                       text=True, cwd=ROOT, timeout=600)
    im = Image.open(bmp).convert("RGB"); im.save(OUT / (name + ".png")); bmp.unlink()
    return r.stdout, im

def row(im):
    """x extent of bright key-help content inside the bar (rows scaled to the image height)."""
    W, H = im.size; s = H / 720
    y0, y1 = int(652 * s), int(676 * s)
    xs = [x for x in range(int(560 * s), W) if sum(1 for y in range(y0, y1, max(1, int(s))) if min(im.getpixel((x, y))) > 185) >= 2]
    return (min(xs), max(xs)) if xs else None

main = ("--flow-scene", "vsc_mainmenu", "--movie-advance", "60")
stage = ("--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input", "down,enter,wait:60")
for lang in ["en", "fr", "gr", "it", "sp", "jp", "kr", "ch"]:
    for prof in ([], ["--profile", "clone"]):
        _, im = shot(f"main_{lang}_{'clone' if prof else 'base'}", *main, "--lang", lang, *prof)
        print(lang, "clone" if prof else "base ", "main row", row(im))
for glyph in ([], ["--pad-glyphs"]):
    _, im = shot("stage_" + ("pad" if glyph else "key"), *stage, "--profile", "clone", *glyph)
    print("stage clone", "pad" if glyph else "key", row(im))
for size in ["1280x720", "1920x1080", "960x540"]:
    _, im = shot("main_size_" + size, *main, "--profile", "clone", size=size)
    r = row(im); w = int(size.split("x")[0])
    print(size, "row", r, "normalized", tuple(round(v * 1280 / w) for v in r) if r else None)
