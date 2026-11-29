from __future__ import annotations

import argparse
import hashlib
import io
import json
from pathlib import Path
import struct

from PIL import Image, ImageDraw, ImageOps

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_IMAGE = ROOT / 'ЛОГОТИП/Сияющая звезда на орбите.png'
DEFAULT_OUTPUT = ROOT / '.buildenv/tdesktop/Telegram/Resources/spark'
ICON_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
# Unified Spark mark: 4-point star + diagonal orbital swoosh matching
# ЛОГОТИП/Сияющая звезда на орбите.png across monochrome tray, ico, window & settings.
STAR_AND_ORBIT_SVG = (
    '<path d="M8 1.2 C8.75 5.65 10.35 7.25 14.8 8 C10.35 8.75 8.75 10.35 8 14.8 '
    'C7.25 10.35 5.65 8.75 1.2 8 C5.65 7.25 7.25 5.65 8 1.2 Z" fill="#FFFFFF"/>'
    '<path d="M9.6 4.5 C12.4 2.7 14.8 2.8 14.4 4.6 C14.1 6.0 12.6 7.5 10.9 8.7 '
    'C12.1 7.2 13.0 5.8 13.1 4.9 C13.2 4.1 11.7 4.0 9.6 4.5 Z" fill="#FFFFFF" opacity="0.92"/>'
    '<path d="M6.4 11.5 C3.6 13.3 1.2 13.2 1.6 11.4 C1.9 10.0 3.4 8.5 5.1 7.3 '
    'C3.9 8.8 3.0 10.2 2.9 11.1 C2.8 11.9 4.3 12.0 6.4 11.5 Z" fill="#FFFFFF" opacity="0.92"/>'
)


def transparent_mark(source: Image.Image) -> Image.Image:
    rgb = source.convert('RGB')
    w, h = rgb.size
    src = rgb.load()
    out = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    dst = out.load()
    min_x, min_y = w, h
    max_x, max_y = -1, -1
    for y in range(h):
        for x in range(w):
            r, g, b = src[x, y]
            level = max(r, g, b)
            if level <= 8:
                continue
            alpha_f = min(1.0, (level - 8.0) / 247.0)
            safe_a = max(alpha_f, 1.0 / 255.0)
            dst[x, y] = (
                min(255, int(r / safe_a)),
                min(255, int(g / safe_a)),
                min(255, int(b / safe_a)),
                int(round(alpha_f * 255.0)),
            )
            if level > 18:
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y
    if max_x < 0:
        raise ValueError('Source has no visible mark.')
    margin = max(2, round(min(w, h) * 0.012))
    crop = (
        max(0, min_x - margin),
        max(0, min_y - margin),
        min(w, max_x + margin + 1),
        min(h, max_y + margin + 1),
    )
    return out.crop(crop)


def centered(mark: Image.Image, size: int, fraction: float) -> Image.Image:
    result = Image.new('RGBA', (size, size))
    inner = mark.copy()
    inner.thumbnail((round(size * fraction), round(size * fraction)), Image.Resampling.LANCZOS)
    result.alpha_composite(inner, ((size - inner.width) // 2, (size - inner.height) // 2))
    return result


def unified_badge(mark: Image.Image, size: int) -> Image.Image:
    # Unified dark obsidian squircle (#10141D + crisp subtle slate rim) with the exact
    # Spark orbital-star mark at ALL icon sizes (16..256) so EXE, taskbar, tray & menus match.
    scale = 4 if size <= 64 else 2
    hi = size * scale
    canvas = Image.new('RGBA', (hi, hi), (0, 0, 0, 0))
    draw = ImageDraw.Draw(canvas)
    pad = max(1, round(hi * 0.04))
    radius = round(hi * 0.23)
    rim_w = max(1, round(hi * 0.025))
    draw.rounded_rectangle(
        (pad, pad, hi - pad - 1, hi - pad - 1),
        radius=radius,
        fill=(16, 20, 29, 255),
        outline=(54, 72, 98, 255),
        width=rim_w,
    )
    fraction = 0.84 if size <= 32 else 0.80
    inner = mark.copy()
    inner.thumbnail((round(hi * fraction), round(hi * fraction)), Image.Resampling.LANCZOS)
    if size <= 48:
        # Boost alpha slightly at small sizes so thin star tips & orbit stay sharp at 16px/24px.
        r, g, b, a = inner.split()
        a = a.point(lambda v: min(255, int(round(v * 1.35))))
        inner = Image.merge('RGBA', (r, g, b, a))
    canvas.alpha_composite(inner, ((hi - inner.width) // 2, (hi - inner.height) // 2))
    return canvas.resize((size, size), Image.Resampling.LANCZOS)


def ico_bytes(images: list[Image.Image]) -> bytes:
    payloads = []
    for image in images:
        stream = io.BytesIO()
        image.save(stream, format='PNG', optimize=True)
        payloads.append(stream.getvalue())
    offset = 6 + len(images) * 16
    entries = []
    for image, data in zip(images, payloads):
        size = image.width
        entries.append(struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    return struct.pack('<HHH', 0, 1, len(images)) + b''.join(entries) + b''.join(payloads)


def outputs(source: Path) -> dict[str, bytes]:
    with Image.open(source) as image:
        mark = transparent_mark(image)
    result = {}
    for name, fraction in (('logo_256.png', 0.84), ('logo_256_no_margin.png', 0.94)):
        stream = io.BytesIO()
        centered(mark, 256, fraction).save(stream, format='PNG', optimize=True)
        result[name] = stream.getvalue()
    icon_images = [unified_badge(mark, size) for size in ICON_SIZES]
    result['spark.ico'] = ico_bytes(icon_images)
    for name, extra in (
            ('tray_monochrome.svg', ''),
            ('tray_monochrome_attention.svg', '<circle cx="13.2" cy="2.8" r="2.3" fill="#FFFFFF"/>'),
            ('tray_monochrome_mute.svg', '<path d="M2 14L14 2" stroke="#FFFFFF" stroke-width="1.8" stroke-linecap="round"/>')):
        result[name] = ('<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">'
                        f'{STAR_AND_ORBIT_SVG}{extra}</svg>\r\n').encode('utf-8')
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Derive bounded Spark source icons from the provided mark; preserve the original.')
    parser.add_argument('--image', type=Path, default=DEFAULT_IMAGE)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--verify', action='store_true')
    parser.add_argument('--force', action='store_true')
    args = parser.parse_args(argv)
    source = args.image.resolve()
    output = args.output.resolve()
    source_before = hashlib.sha256(source.read_bytes()).hexdigest()
    payloads = outputs(source)
    failures = []
    for name, data in payloads.items():
        destination = output / name
        if len(data) > 1024 * 1024:
            raise ValueError('Generated source asset exceeds the bounded limit.')
        if args.verify:
            if not destination.is_file() or destination.read_bytes() != data:
                failures.append(name)
        else:
            if destination.exists() and destination.read_bytes() != data and not args.force:
                raise ValueError(f'Existing different asset will not be overwritten: {name}')
            destination.parent.mkdir(parents=True, exist_ok=True)
            if not destination.exists() or args.force:
                destination.write_bytes(data)
    if hashlib.sha256(source.read_bytes()).hexdigest() != source_before:
        raise ValueError('Original image changed unexpectedly.')
    print(json.dumps({'mode': 'verify' if args.verify else 'generate', 'original_unchanged': True,
        'icon_sizes': ICON_SIZES, 'assets': [{'name': name, 'bytes': len(data),
        'sha256': hashlib.sha256(data).hexdigest()} for name, data in payloads.items()], 'mismatches': failures}, indent=2))
    return 2 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
