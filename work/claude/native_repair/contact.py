"""Contact sheet of an evidence folder: title, menu, scene, camera, zoom, attack, gate, after-hold (3x3 grid).
  python -I contact.py <evidence_dir>"""
import os, sys
from PIL import Image
d = sys.argv[1]
names = ['title.png', 'menu.png', 'scene_loaded.png', '01_camera_right.png', '03_zoom_out.png', '05_moved_left_wall.png',
         '06_attack.png', '09_gate_open.png', '99_after_hold.png']
c = Image.new('RGB', (1920, 1080))
for i, n in enumerate(names):
    p = os.path.join(d, n)
    if os.path.exists(p):
        c.paste(Image.open(p).convert('RGB').resize((640, 360)), ((i % 3) * 640, (i // 3) * 360))
c.save(os.path.join(d, 'contact.jpg'), quality=70)
print('saved', os.path.join(d, 'contact.jpg'))
