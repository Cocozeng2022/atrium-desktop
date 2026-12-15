"""Writes Atrium's icon set (assets/icons/*.svg) for both code bases. The SVGs are Atrium's own
masters, started from Tabler Icons (MIT, assets/icons/LICENSE) and edited in place: 24 grid,
content within 2..22, round caps and joins. Each path becomes absolute moves, lines, cubics and
closes (arcs and quadratics converted), so neither side parses SVG. Run after editing an icon:

    python3 tools/generate-icons.py
"""

import math
import os
import re
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, 'assets', 'icons')
HEADER = 'Atrium\'s icons (assets/icons via tools/generate-icons.py; do not edit).'
MOVE, LINE, CUBIC, CLOSE = 0, 1, 2, 3


def tokens(d):
    for cmd, args in re.findall(r'([MmLlHhVvCcSsQqTtAaZz])([^MmLlHhVvCcSsQqTtAaZz]*)', d):
        nums = [float(n) for n in re.findall(r'[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?', args)]
        yield cmd, nums


def arc(x0, y0, rx, ry, phi, large, sweep, x, y):
    """An SVG arc as cubics (SVG 1.1 F.6.5)."""
    if rx == 0 or ry == 0 or (x0, y0) == (x, y):
        return [(x0, y0, x, y, x, y)]
    rx, ry, phi = abs(rx), abs(ry), math.radians(phi)
    c, s = math.cos(phi), math.sin(phi)
    dx, dy = (x0 - x) / 2, (y0 - y) / 2
    x1, y1 = c * dx + s * dy, -s * dx + c * dy
    k = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry)
    if k > 1:
        rx, ry = rx * math.sqrt(k), ry * math.sqrt(k)
    num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1
    f = math.sqrt(max(0, num / (rx * rx * y1 * y1 + ry * ry * x1 * x1))) * (-1 if large == sweep else 1)
    cx1, cy1 = f * rx * y1 / ry, -f * ry * x1 / rx
    cx, cy = c * cx1 - s * cy1 + (x0 + x) / 2, s * cx1 + c * cy1 + (y0 + y) / 2
    angle = lambda ux, uy, vx, vy: math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
    t0 = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry)
    dt = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry)
    if not sweep and dt > 0:
        dt -= 2 * math.pi
    elif sweep and dt < 0:
        dt += 2 * math.pi
    n = max(1, math.ceil(abs(dt) / (math.pi / 2) - 1e-9))
    h = dt / n
    a = 4 / 3 * math.tan(h / 4)
    point = lambda t: (cx + rx * math.cos(t) * c - ry * math.sin(t) * s, cy + rx * math.cos(t) * s + ry * math.sin(t) * c)
    deriv = lambda t: (-rx * math.sin(t) * c - ry * math.cos(t) * s, -rx * math.sin(t) * s + ry * math.cos(t) * c)
    out = []
    for i in range(n):
        ta, tb = t0 + i * h, t0 + (i + 1) * h
        (pax, pay), (pbx, pby) = point(ta), point(tb)
        (dax, day), (dbx, dby) = deriv(ta), deriv(tb)
        out.append((pax + a * dax, pay + a * day, pbx - a * dbx, pby - a * dby, pbx, pby))
    out[-1] = out[-1][:4] + (x, y)
    return out


def path_ops(d):
    ops, x, y, sx, sy, last = [], 0.0, 0.0, 0.0, 0.0, None
    for cmd, nums in tokens(d):
        rel, up = cmd.islower(), cmd.upper()
        if up == 'Z':
            ops.append((CLOSE,))
            x, y, last = sx, sy, None
            continue
        size = {'M': 2, 'L': 2, 'H': 1, 'V': 1, 'C': 6, 'S': 4, 'Q': 4, 'T': 2, 'A': 7}[up]
        for i in range(0, len(nums), size):
            a = nums[i:i + size]
            ox, oy = (x, y) if rel else (0, 0)
            if up == 'M':
                x, y = a[0] + ox, a[1] + oy
                sx, sy = x, y
                ops.append((MOVE, x, y))
                up = 'L'  # further pairs are lines
            elif up in 'LHV':
                nx = a[0] + ox if up in 'LH' else x
                ny = (a[1] + oy if up == 'L' else a[0] + oy) if up in 'LV' else y
                x, y = nx, ny
                ops.append((LINE, x, y))
            elif up in 'CS':
                if up == 'S':
                    c1 = (2 * x - last[0], 2 * y - last[1]) if last else (x, y)
                    c2, end = (a[0] + ox, a[1] + oy), (a[2] + ox, a[3] + oy)
                else:
                    c1, c2, end = (a[0] + ox, a[1] + oy), (a[2] + ox, a[3] + oy), (a[4] + ox, a[5] + oy)
                ops.append((CUBIC, *c1, *c2, *end))
                x, y = end
                last = c2
                continue
            elif up in 'QT':
                q = (a[0] + ox, a[1] + oy) if up == 'Q' else ((2 * x - last[0], 2 * y - last[1]) if last else (x, y))
                end = (a[2] + ox, a[3] + oy) if up == 'Q' else (a[0] + ox, a[1] + oy)
                ops.append((CUBIC, x + 2 / 3 * (q[0] - x), y + 2 / 3 * (q[1] - y), end[0] + 2 / 3 * (q[0] - end[0]), end[1] + 2 / 3 * (q[1] - end[1]), *end))
                x, y = end
                last = q
                continue
            else:
                end = (a[5] + ox, a[6] + oy)
                ops += [(CUBIC, *seg) for seg in arc(x, y, a[0], a[1], a[2], int(a[3]), int(a[4]), *end)]
                x, y = end
            last = None
    return ops


def shape_d(el):
    """An element as path data (Tabler's masters are paths; the basic shapes are for edited icons)."""
    tag, g = el.tag.split('}')[-1], lambda k: float(el.get(k, 0))
    if tag == 'path':
        return el.get('d')
    if tag in ('circle', 'ellipse'):
        rx = g('r') if tag == 'circle' else g('rx')
        ry = g('r') if tag == 'circle' else g('ry')
        cx, cy = g('cx'), g('cy')
        return f'M{cx - rx} {cy}A{rx} {ry} 0 1 0 {cx + rx} {cy}A{rx} {ry} 0 1 0 {cx - rx} {cy}Z'
    if tag == 'line':
        return f'M{g("x1")} {g("y1")}L{g("x2")} {g("y2")}'
    if tag == 'rect':
        x, y, w, h, r = g('x'), g('y'), g('width'), g('height'), g('rx')
        if not r:
            return f'M{x} {y}h{w}v{h}h{-w}Z'
        return (f'M{x + r} {y}H{x + w - r}A{r} {r} 0 0 1 {x + w} {y + r}V{y + h - r}A{r} {r} 0 0 1 {x + w - r} {y + h}'
                f'H{x + r}A{r} {r} 0 0 1 {x} {y + h - r}V{y + r}A{r} {r} 0 0 1 {x + r} {y}Z')
    if tag in ('polyline', 'polygon'):
        pts = el.get('points').split()
        return 'M' + ' L'.join(pts) + ('Z' if tag == 'polygon' else '')
    raise ValueError(f'unsupported element {tag}')


def load(path):
    root = ET.parse(path).getroot()
    filled = root.get('fill', 'none') != 'none'
    ops = []
    for el in root.iter():
        if el is root or el.tag.split('}')[-1] in ('g', 'title', 'desc') or (el.get('stroke') == 'none' and el.get('fill') == 'none'):
            continue
        ops += path_ops(shape_d(el))
    return filled, ops


def bounds(ops):
    """The path's extent on the grid (the stroke not included), the cubics sampled."""
    xs, ys, x, y = [], [], 0, 0
    for op in ops:
        if op[0] in (MOVE, LINE):
            x, y = op[1], op[2]
            xs.append(x)
            ys.append(y)
        elif op[0] == CUBIC:
            for i in range(1, 33):
                t = i / 32
                u = 1 - t
                xs.append(u ** 3 * x + 3 * u * u * t * op[1] + 3 * u * t * t * op[3] + t ** 3 * op[5])
                ys.append(u ** 3 * y + 3 * u * u * t * op[2] + 3 * u * t * t * op[4] + t ** 3 * op[6])
            x, y = op[5], op[6]
    return min(xs), min(ys), max(xs), max(ys)


def pascal(stem):
    return ''.join(p[:1].upper() + p[1:] for p in stem.split('-'))


def num(v):
    s = f'{round(v, 3):.3f}'.rstrip('0').rstrip('.')
    return '0' if s in ('-0', '') else s


def flat(op):
    return [str(op[0])] + [num(v) for v in op[1:]]


def main():
    icons = [(pascal(f[:-4]), *load(os.path.join(SOURCE, f))) for f in sorted(os.listdir(SOURCE)) if f.endswith('.svg')]
    data = lambda ops, suffix='': ', '.join(v + suffix if '.' in v else v for op in ops for v in flat(op))

    cpp = ['// ' + HEADER, '#pragma once', '', '#include <cstdint>', '#include <span>', '', 'namespace atrium {', '',
           '// Ops on the 24 grid: 0 move x y, 1 line x y, 2 cubic x1 y1 x2 y2 x y, 3 close.',
           'enum class Icon : uint8_t {']
    cpp += [f'    {name},' for name, _, _ in icons]
    cpp += ['};', '', 'struct IconShape {', '    std::span<const float> ops;', '    bool filled; // filled, else stroked',
            '    float left, top, right, bottom; // the path\'s extent on the grid, the stroke not included', '};', '',
            'namespace icon_data {']
    def rows(ops, pad):
        # Whole ops packed into lines that stay within the column limit.
        out, line = [], ''
        for op in ops:
            part = data([op], 'f') + ','
            if line and len(pad) + len(line) + 1 + len(part) > 150:
                out.append(pad + line)
                line = ''
            line = f'{line} {part}' if line else part
        return out + [pad + line] if line else out

    cpp += ['// clang-format off: whole ops packed a line, as generated',
            '// NOLINTBEGIN(modernize-use-std-numbers): path coordinates, some of which merely resemble constants']
    for name, _, ops in icons:
        cpp += [f'inline constexpr float k{name}[] = {{', *rows(ops, '    '), '};']
    cpp += ['// NOLINTEND(modernize-use-std-numbers)', '// clang-format on', '} // namespace icon_data', '',
            'inline constexpr IconShape kIconShapes[] = {']
    edge = lambda ops: ', '.join(num(v) + ('f' if '.' in num(v) else '') for v in bounds(ops))
    cpp += [f'    {{icon_data::k{name}, {"true" if filled else "false"}, {edge(ops)}}},' for name, filled, ops in icons]
    cpp += ['};', '', '} // namespace atrium', '']
    with open(os.path.join(ROOT, 'native', 'core', 'render', 'icon_data.h'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(cpp))

    cs = ['// ' + HEADER, 'namespace Atrium.Settings;', '', '// Ops on the 24 grid: 0 move x y, 1 line x y, 2 cubic x1 y1 x2 y2 x y, 3 close.',
          'public enum Icon', '{']
    cs += [f'    {name},' for name, _, _ in icons]
    cs += ['}', '', 'internal static class IconData', '{',
           '    // Bounds: the path\'s extent on the grid (left, top, right, bottom), the stroke not included.',
           '    internal static readonly (float[] Ops, bool Filled, float[] Bounds)[] Shapes =', '    [']
    for _, filled, ops in icons:
        cs += ['        (', '            [', *rows(ops, '                '), '            ],',
               f'            {"true" if filled else "false"}, [{edge(ops)}]),']
    cs += ['    ];', '}', '']
    with open(os.path.join(ROOT, 'settings', 'Atrium.Settings', 'IconData.cs'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(cs))
    print(f'{len(icons)} icons')


if __name__ == '__main__':
    main()
