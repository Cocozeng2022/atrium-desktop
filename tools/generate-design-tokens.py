"""Writes Atrium's design tokens (docs/design-tokens.json) for both code bases, so the core and the
settings app read the same numbers and colours. Run after editing the JSON; the outputs are checked in:

    python3 tools/generate-design-tokens.py
"""

import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = 'Atrium\'s design tokens (docs/design-tokens.json via tools/generate-design-tokens.py; do not edit).'


def pascal(*parts):
    return ''.join(p[:1].upper() + p[1:] for p in parts)


def flatten(tokens):
    """(name, value) pairs: nested keys joined in PascalCase; pairs stay pairs."""
    out = []

    def walk(prefix, node):
        for key, value in node.items():
            if key.startswith('$'):
                continue
            name = prefix + [key]
            if isinstance(value, dict):
                if set(value) == {'size', 'line'}:
                    out.append((pascal(*name), value['size']))
                    out.append((pascal(*name, 'line'), value['line']))
                else:
                    walk(name, value)
            else:
                out.append((pascal(*name), value))

    walk([], tokens)
    return out


def is_color(v):
    return isinstance(v, str) or (isinstance(v, list) and isinstance(v[0], str))


def argb(hex_):
    """'#RRGGBB' or '#AARRGGBB' as 0xAARRGGBB."""
    h = hex_.lstrip('#')
    return int(h if len(h) == 8 else 'FF' + h, 16)


def hexa(v):
    return f'0x{argb(v):08X}'


def num(v):
    return repr(float(v)).rstrip('0').rstrip('.') if float(v) != int(v) else str(int(v))


def write_cpp(pairs):
    lines = ['// ' + HEADER, '#pragma once', '', 'namespace atrium::design {', '',
             '// Opacity of an ink over the glass: light ink (dark glass), dark ink (bright glass).',
             'struct InkAlpha {', '    float light, dark;', '};', '',
             '// A colour (0xAARRGGBB) over dark glass or the dark theme, and over bright glass or the light theme.',
             'struct ColorPair {', '    unsigned dark, light;', '};', '']
    for name, v in pairs:
        if is_color(v):
            if isinstance(v, list):
                lines.append(f'inline constexpr ColorPair k{name}{{{hexa(v[0])}u, {hexa(v[1])}u}};')
            else:
                lines.append(f'inline constexpr unsigned k{name} = {hexa(v)}u;')
        elif isinstance(v, list):
            lines.append(f'inline constexpr InkAlpha k{name}{{{num(v[0])}f, {num(v[1])}f}};')
        else:
            lines.append(f'inline constexpr float k{name} = {num(v)}{"f" if "." in num(v) else ""};')
    lines += ['', '} // namespace atrium::design', '']
    with open(os.path.join(ROOT, 'native', 'core', 'design_tokens.h'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))


def write_cs(pairs):
    lines = ['// ' + HEADER, 'namespace Atrium.Settings;', '', 'internal static class Design', '{']
    for name, v in pairs:
        if is_color(v):
            if isinstance(v, list):
                lines.append(f'    public static readonly (uint Dark, uint Light) {name} = ({hexa(v[0])}, {hexa(v[1])});')
            else:
                lines.append(f'    public const uint {name} = {hexa(v)};')
        elif isinstance(v, list):
            lines.append(f'    public static readonly (double Light, double Dark) {name} = ({num(v[0])}, {num(v[1])});')
        else:
            lines.append(f'    public const double {name} = {num(v)};')
    lines += ['}', '']
    with open(os.path.join(ROOT, 'settings', 'Atrium.Settings', 'DesignTokens.cs'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))


# The colours the settings app's XAML takes as resources: the solid surfaces, the accent and the function colours.
XAML_COLORS = ('accent', 'accentHover', 'accentPressed', 'red', 'orange', 'green', 'indigo', 'pink', 'stagePlaceholder')


def write_xaml(tokens):
    def entries(name, value, indent):
        pad = ' ' * indent
        key = pascal(name)
        return [f'{pad}<Color x:Key="{key}Color">#{argb(value):08X}</Color>',
                f'{pad}<SolidColorBrush x:Key="{key}Brush" Color="#{argb(value):08X}" />']

    themed = [(k, v) for k, v in tokens['surface'].items() if not k.startswith('$')]
    themed += [(k, tokens['color'][k]) for k in XAML_COLORS if isinstance(tokens['color'][k], list)]
    plain = [(k, tokens['color'][k]) for k in XAML_COLORS if isinstance(tokens['color'][k], str)]
    lines = ['<?xml version="1.0" encoding="utf-8"?>', f'<!-- {HEADER} -->',
             '<ResourceDictionary xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"',
             '                    xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">',
             '    <ResourceDictionary.ThemeDictionaries>']
    for theme, i in (('Light', 1), ('Dark', 0)):
        lines.append(f'        <ResourceDictionary x:Key="{theme}">')
        for k, v in themed:
            lines += entries(k, v[i], 12)
        lines.append('        </ResourceDictionary>')
    lines.append('    </ResourceDictionary.ThemeDictionaries>')
    for k, v in plain:
        lines += entries(k, v, 4)
    lines += ['</ResourceDictionary>', '']
    with open(os.path.join(ROOT, 'settings', 'Atrium.Settings', 'DesignColors.xaml'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))


def main():
    with open(os.path.join(ROOT, 'docs', 'design-tokens.json'), encoding='utf-8') as f:
        tokens = json.load(f)
    pairs = flatten(tokens)
    write_cpp(pairs)
    write_cs(pairs)
    write_xaml(tokens)


if __name__ == '__main__':
    main()
