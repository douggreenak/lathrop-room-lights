#!/usr/bin/env python3
"""Fails if web/index.html contains any pink or purple color (hex or rgb()), in light or dark theme.
The one allowed purple is the Purple light-mode swatch (#8E44FF), which shows the color the lights really make."""
import colorsys, re, sys, os
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'index.html')).read()
found = []
ALLOW = {'#8E44FF'}
def check(r, g, b, text):
    if text.upper() in ALLOW: return
    h, l, s = colorsys.rgb_to_hls(r / 255, g / 255, b / 255)
    if 250 <= h * 360 <= 345 and s > .08 and .04 < l < .985: found.append((text, round(h * 360), round(s, 2)))
for m in re.finditer(r'#([0-9a-fA-F]{6}|[0-9a-fA-F]{3})\b', src):
    t = m.group(1); t = ''.join(c * 2 for c in t) if len(t) == 3 else t
    check(int(t[0:2], 16), int(t[2:4], 16), int(t[4:6], 16), m.group(0))
for m in re.finditer(r'rgba?\((\d+),\s*(\d+),\s*(\d+)', src): check(*map(int, m.groups()), m.group(0))
for m in re.finditer(r'%23([0-9a-fA-F]{6})', src): check(*(int(m.group(1)[i:i+2], 16) for i in (0, 2, 4)), m.group(0))
for m in re.finditer(r'hsla?\((\d+)', src):
    if 250 <= int(m.group(1)) <= 345: found.append((m.group(0), int(m.group(1)), 0))
print('\n'.join(f'PINK/PURPLE: {f}' for f in found) if found else 'PASS no pink or purple colors in web/index.html')
sys.exit(1 if found else 0)
