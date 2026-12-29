#!/usr/bin/env python3
"""Make assets/entropy, the pictures, letters and colours of the Entropy layout, from an installed Entropy desktop.

    python3 scripts/gen-entropy-art.py [/usr/share/entropy]

The wallpapers and the logo are kept as levels, not colours: a grey of 36 * n is colour n of the theme's eight
(`sky` in the theme's file), so one picture serves every theme. Needs Pillow and fonttools.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image

SRC = Path(sys.argv[1] if len(sys.argv) > 1 else "/usr/share/entropy")
OUT = Path(__file__).resolve().parent.parent / "assets" / "entropy"
FONT = Path("/usr/share/fonts/entropy/EntropyMono-Bold.ttf")

# Entropy's own list, in its order (/etc/entropy/themes).
THEMES = {"entropy": "Entropy", "vantablack": "Vantablack", "tokyo-night": "Tokyo Night", "gruvbox": "Gruvbox",
          "everforest": "Everforest", "catppuccin-latte": "Catppuccin Latte"}
# Wallpaper -> how much of its 960x540 lies left of and above the 640x360 the console shows.
SKIES = {"0-galaxy": (290, 90), "1-event-horizon": (50, 40), "2-loose-tiles": (200, 90), "3-blackout": (0, 150),
         "4-first-light": (240, 70), "5-attractor": (300, 90)}
ICONS = """apps archive bluetooth clock code console contacts cube discord document download emoji film folder fonts gamepad gear globe
image info joystick keyboard lock mixer mail menu music network package palette pinwheel planet power screenshot search
settings shield update usb video weather wifi""".split()


def levels(im, ramp):
    """The picture as the numbers of its colours in the ramp."""
    rgb = im.convert("RGB")
    near = {}

    def level(c):
        if c not in near:
            near[c] = min(range(8), key=lambda i: sum((a - b) ** 2 for a, b in zip(c, ramp[i])))
        return near[c]
    out = Image.new("L", rgb.size)
    out.putdata([36 * level(c) for c in rgb.getdata()])
    return out


def main():
    ramps = json.loads((SRC / "sky/ramps.json").read_text())
    for d in ("sky", "icons", "themes"):
        (OUT / d).mkdir(parents=True, exist_ok=True)

    ramp = [tuple(int(c[i:i + 2], 16) for i in (1, 3, 5)) for c in ramps["entropy"]]
    for i, (name, (x, y)) in enumerate(SKIES.items()):
        im = Image.open(SRC / f"desktop/themes/entropy/backgrounds/{name}.png")
        im = im.resize((im.width // 4, im.height // 4), Image.NEAREST).crop((x, y, x + 640, y + 360))
        levels(im, ramp).save(OUT / "sky" / f"{name}.png", optimize=True)

    for name in ICONS:
        p = SRC / f"icons/apps/{name}.png"
        if p.exists():
            Image.open(p).convert("RGBA").save(OUT / "icons" / f"{name}.png", optimize=True)
        else:
            print("no icon", name)

    # Sixteen frames of 28x28; its alpha says how bright, in steps of 40. Its colours are the sky's from the third on.
    logo = Image.open(SRC / "logo/galaxy-28x16.png").convert("LA")
    out = Image.new("L", logo.size)
    out.putdata([36 * (n and n + 1) for n in (min(6, (l * a // 255 + 20) // 40) for l, a in logo.getdata())])
    out.save(OUT / "logo.png", optimize=True)

    for n, (key, title) in enumerate(THEMES.items()):
        d = SRC / "desktop/themes" / key
        colours = dict(re.findall(r'^(background|foreground|accent|red) = "(#\w{6})"', (d / "colors.toml").read_text(), re.M))
        shell = (d / "shell.toml").read_text() if (d / "shell.toml").exists() else ""
        hud = re.search(r"^\[hud\]\n(.*?)(?=^\[|\Z)", shell, re.M | re.S)
        text = f'name = "{title}"\n' + "".join(f'{k} = "{v}"\n' for k, v in colours.items())
        text += 'sky = "' + " ".join(ramps[key]) + '"\n'
        if hud:
            text += "\n[hud]\n" + "".join(f'{k} = "{v}"\n' for k, v in re.findall(r'^([\w-]+) *= *"(#\w{6})"', hud[1], re.M))
        (OUT / "themes" / f"{n}-{key}.toml").write_text(text)

    subprocess.run([sys.executable, "-m", "fontTools.subset", str(FONT), f"--output-file={OUT}/EntropyMono.ttf",
                    "--unicodes=0020-052F,1E00-1EFF,2000-206F,20A0-20BF,2100-22FF,2500-25FF,2713-2718",
                    "--layout-features=", "--no-hinting", "--name-IDs=*", "--drop-tables="], check=True)


main()
