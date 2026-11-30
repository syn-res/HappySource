"""Host-side: after menu_to_scene.sh, press Enter (hardware scancode, via vbkey.sh) until the in-scene HUD shows
(the yellow-green HP bar at the top left: high green, low blue), at most MAX presses; Esc first to skip a cutscene.
Exit 0 when the HUD is seen. Used because cutscene / popup timing varies between launches.
  python -B to_scene.py <evidence_dir> [max=14]"""
import os, subprocess, sys, time
from PIL import Image

D = os.path.dirname(os.path.abspath(__file__))
VBOX = r'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
ev, mx = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 14
shot = os.path.join(ev, 'to_scene.png')


def hud():
    subprocess.run([VBOX, 'controlvm', 'HappyWars Rebuild', 'screenshotpng', shot], capture_output=True)
    im = Image.open(shot).convert('RGB'); w, h = im.size
    px = list(im.crop((int(w * 0.15), int(h * 0.065), int(w * 0.42), int(h * 0.080))).resize((30, 2)).getdata())
    r, g, b = (sum(p[i] for p in px) / len(px) for i in range(3))
    return g > 150 and b < 90 and r > 90, (round(r), round(g), round(b))


def key(k, wait):
    subprocess.run(['sh', os.path.join(D, 'vbkey.sh'), k, str(wait), '0.3', '_k.png'], capture_output=True)


ok, rgb = hud()
for i in range(mx):
    if ok:
        break
    key('esc' if i == 0 else 'enter', 3)
    ok, rgb = hud()
    print(f'press {i + 1}: hud={ok} rgb={rgb}', flush=True)
print('in scene' if ok else 'scene HUD not reached')
sys.exit(0 if ok else 1)
