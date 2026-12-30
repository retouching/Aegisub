#!/usr/bin/env python3
"""Draw the picture of a version, for its section in CHANGELOG.md.

Usage: tools/version-image.py X.Y.Z

It writes docs/images/X.Y.Z/version.svg from docs/art-sources/version.svg.in, which
has the stage and the shapes of the digits.
"""
import re
import sys
from pathlib import Path

WIDTH = 1660
BASELINE = 300
SPACING = 16
GLYPH = re.compile(r'<path id="n(\w+)" data-advance="([\d.]+)" (d="[^"]*"/>)\n')

if len(sys.argv) != 2 or not re.fullmatch(r"[0-9.]+", sys.argv[1]):
    sys.exit(__doc__)
version = sys.argv[1]

docs = Path(__file__).resolve().parent.parent / "docs"
stage = (docs / "art-sources/version.svg.in").read_text(encoding="utf-8")
glyphs = {name: (float(advance), shape) for name, advance, shape in GLYPH.findall(stage)}
names = ["dot" if character == "." else character for character in version]

width = sum(glyphs[name][0] for name in names) + SPACING * (len(names) - 1)
x = (WIDTH - width) / 2
strings, digits = "", ""
for name in names:
    advance = glyphs[name][0]
    digits += f'<use href="#n{name}" x="{x:.1f}" y="{BASELINE}"/>'
    if name != "dot":
        middle = x + advance / 2
        strings += f"M{middle:.1f} {BASELINE - 168}L{middle + (WIDTH / 2 - middle) * 0.12:.1f} 0"
    x += advance + SPACING

number = f"""<defs><g id="number">{digits}</g></defs>
<path d="{strings}" stroke="#f1dcc0" stroke-opacity=".6" stroke-width="1.6"/>
<use href="#number" fill="#04020c" opacity=".85" y="9" filter="url(#blur)"/>
<use href="#number" fill="#1a0b1c" stroke="#1a0b1c" stroke-width="7" stroke-linejoin="round"/>
<use href="#number" fill="url(#gold)"/>"""

picture = GLYPH.sub(lambda glyph: f'<path id="n{glyph[1]}" {glyph[3]}\n' if glyph[1] in names else "", stage)
picture = picture.replace("@NUMBER@", number).replace("@VERSION@", version)

path = docs / "images" / version / "version.svg"
path.parent.mkdir(parents=True, exist_ok=True)
path.write_text(picture, encoding="utf-8")
print(path.relative_to(docs.parent))
