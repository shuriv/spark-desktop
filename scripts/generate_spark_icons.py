from __future__ import annotations

import argparse
import hashlib
import io
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_IMAGE = ROOT / 'ЛОГОТИП/Сияющая звезда на орбите.png'
DEFAULT_OUTPUT = ROOT / '.buildenv/tdesktop/Telegram/Resources/spark'
ICON_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
STAR_PATH = 'M8 1 C8.8 5.8 10.2 7.2 15 8 C10.2 8.8 8.8 10.2 8 15 C7.2 10.2 5.8 8.8 1 8 C5.8 7.2 7.2 5.8 8 1 Z'


def transparent_mark(source: Image.Image) -> Image.Image:
    rgb = np.asarray(source.convert('RGB'), dtype=np.float32)
    level = rgb.max(axis=2)
    alpha = np.clip((level - 8.0) / 247.0, 0, 1)
    mask = level > 18
    if not mask.any():
        raise ValueError('Source has no visible mark.')
    y, x = np.nonzero(mask)
    rgba = np.zeros((*rgb.shape[:2], 4), dtype=np.uint8)
    safe_alpha = np.maximum(alpha, 1.0 / 255.0)
    rgba[..., :3] = np.clip(rgb / safe_alpha[..., None], 0, 255).astype(np.uint8)
    rgba[..., 3] = np.rint(alpha * 255).astype(np.uint8)
    margin = max(2, round(min(source.size) * 0.012))
    crop = (max(0, int(x.min()) - margin), max(0, int(y.min()) - margin),
            min(source.width, int(x.max()) + margin + 1), min(source.height, int(y.max()) + margin + 1))
    return Image.fromarray(rgba).crop(crop)


def centered(mark: Image.Image, size: int, fraction: float) -> Image.Image:
    result = Image.new('RGBA', (size, size))
    inner = mark.copy()
    inner.thumbnail((round(size * fraction), round(size * fraction)), Image.Resampling.LANCZOS)
    result.alpha_composite(inner, ((size - inner.width) // 2, (size - inner.height) // 2))
    return result


def small_icon(size: int) -> Image.Image:
    scale = 8
    canvas = Image.new('RGBA', (size * scale, size * scale))
    draw = ImageDraw.Draw(canvas)
    unit = size * scale / 16
    draw.rounded_rectangle((0.8 * unit, 0.8 * unit, 15.2 * unit, 15.2 * unit),
                           radius=3.6 * unit, fill=(34, 135, 232, 255))
    points = [(8, 2.0), (9.3, 6.7), (14, 8), (9.3, 9.3),
              (8, 14), (6.7, 9.3), (2.0, 8), (6.7, 6.7)]
    draw.polygon([(x * unit, y * unit) for x, y in points], fill=(255, 255, 255, 255))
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
    icon_images = [small_icon(size) if size <= 48 else centered(mark, size, 0.86) for size in ICON_SIZES]
    result['spark.ico'] = ico_bytes(icon_images)
    for name, extra in (
            ('tray_monochrome.svg', ''),
            ('tray_monochrome_attention.svg', '<circle cx="13" cy="3" r="2.5" fill="#FFFFFF"/>'),
            ('tray_monochrome_mute.svg', '<path d="M2 14L14 2" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round"/>')):
        result[name] = ('<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">'
                        f'<path d="{STAR_PATH}" fill="#FFFFFF"/>{extra}</svg>\r\n').encode('utf-8')
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Derive bounded Spark source icons from the provided mark; preserve the original.')
    parser.add_argument('--image', type=Path, default=DEFAULT_IMAGE)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--verify', action='store_true')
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
            if destination.exists() and destination.read_bytes() != data:
                raise ValueError(f'Existing different asset will not be overwritten: {name}')
            destination.parent.mkdir(parents=True, exist_ok=True)
            if not destination.exists():
                destination.write_bytes(data)
    if hashlib.sha256(source.read_bytes()).hexdigest() != source_before:
        raise ValueError('Original image changed unexpectedly.')
    print(json.dumps({'mode': 'verify' if args.verify else 'generate', 'original_unchanged': True,
        'icon_sizes': ICON_SIZES, 'assets': [{'name': name, 'bytes': len(data),
        'sha256': hashlib.sha256(data).hexdigest()} for name, data in payloads.items()], 'mismatches': failures}, indent=2))
    return 2 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
