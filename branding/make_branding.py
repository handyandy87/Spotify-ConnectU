"""Build the Wii U Menu icon and boot images from the app's own artwork in ../assets/.

  - icon.png: ../assets/icon.png at 128x128, the size the Wii U Menu takes.
  - boot-tv.png and boot-drc.png: ../assets/boot.png at the fixed 1280x720 and 854x480 a
    title's meta carries. All three are 16:9, so each is the whole picture resized, with no crop
    and no padding. The console scales the TV one up for a 1080p picture.

  - ../data/web/connectu-logo.png: ../assets/logo-on-dark-alt.png at 960 px wide, twice the 480 px the
    TV page draws it at. It keeps its alpha and is only resized, never redrawn or recolored.

The icon and boot sources are flattened onto black first, so no partly clear edge gets resampled.

    python3 make_branding.py          rewrites the pictures
    python3 make_branding.py --check  exits 1 if a committed picture differs from what the
                                      sources make (decoded pixels, not file bytes)
"""
import os
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "..", "assets")
WEB = os.path.join(HERE, "..", "data", "web")

BLACK = (0, 0, 0, 255)

PICTURES = {
    "icon.png": ("icon.png", (128, 128)),
    "boot-tv.png": ("boot.png", (1280, 720)),
    "boot-drc.png": ("boot.png", (854, 480)),
}


LOGOS = {
    "connectu-logo.png": ("logo-on-dark-alt.png", (960, 193)),
}


def make_logo(source, size):
    return Image.open(os.path.join(ASSETS, source)).convert("RGBA").resize(size, Image.LANCZOS)


def make(source, size):
    art = Image.open(os.path.join(ASSETS, source)).convert("RGBA")
    flat = Image.new("RGBA", art.size, BLACK)
    flat.alpha_composite(art)
    return flat.convert("RGB").resize(size, Image.LANCZOS)


def main():
    check = "--check" in sys.argv[1:]
    bad = 0
    for name, (source, size) in PICTURES.items():
        made = make(source, size)
        path = os.path.join(HERE, name)
        if check:
            have = Image.open(path).convert("RGB") if os.path.exists(path) else None
            if have is None or have.size != made.size or have.tobytes() != made.tobytes():
                print(f"{name} differs from what {source} makes")
                bad += 1
            else:
                print(f"{name} ok")
        else:
            made.save(path, optimize=True)
    for name, (source, size) in LOGOS.items():
        made = make_logo(source, size)
        path = os.path.join(WEB, name)
        if check:
            have = Image.open(path).convert("RGBA") if os.path.exists(path) else None
            if have is None or have.size != made.size or have.tobytes() != made.tobytes():
                print(f"{name} differs from what {source} makes")
                bad += 1
            else:
                print(f"{name} ok")
        else:
            made.save(path, optimize=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
