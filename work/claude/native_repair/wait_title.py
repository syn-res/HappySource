"""Host-side: poll VM screenshots until the Happy Wars title screen shows (blue sky in the top-left region; the HWGAMERS
splash and loading screens are white / grey / black), up to TIMEOUT s. Exit 0 when seen, 1 on timeout.
  python -B wait_title.py <timeout_s>"""
import os, subprocess, sys, time
from PIL import Image

VBOX = r'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
out = os.path.join(os.environ.get('TEMP', '.'), 'wait_title.png')
t0, limit = time.time(), float(sys.argv[1]) if len(sys.argv) > 1 else 90
splash = False
while time.time() - t0 < limit:
    subprocess.run([VBOX, 'controlvm', 'HappyWars Rebuild', 'screenshotpng', out], capture_output=True)
    try:
        im = Image.open(out).convert('RGB')
        w, h = im.size
        px = list(im.crop((int(w * 0.05), int(h * 0.02), int(w * 0.30), int(h * 0.12))).resize((20, 8)).getdata())
        r, g, b = (sum(p[i] for p in px) / len(px) for i in range(3))
        if min(r, g, b) > 200:
            splash = True   # white HWGAMERS splash (the Windows desktop is also blue, so require the splash first)
        if b > 180 and r < 170 and b - r > 50 and (splash or time.time() - t0 > 40):
            print(f'title after {time.time() - t0:.1f}s (rgb {r:.0f},{g:.0f},{b:.0f})')
            sys.exit(0)
    except OSError:
        pass
    time.sleep(2)
print(f'no title within {limit}s')
sys.exit(1)
