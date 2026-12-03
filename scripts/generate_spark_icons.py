from __future__ import annotations

import argparse
import hashlib
import io
import json
from pathlib import Path
import struct

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SVG_BG = ROOT / 'docs/assets/spark-logo.svg'
DEFAULT_SVG_NOBG = ROOT / 'docs/assets/spark-logo-nobg.svg'
DEFAULT_OUTPUT = ROOT / '.buildenv/tdesktop/Telegram/Resources/spark'
ICON_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)

# Exact path geometry from user-supplied logo_without_background.svg / logo_with_background.svg (256x256 viewBox).
SWOOSH_TOP_PATH = (
    'M 144 84 C 169 65, 204 59, 212 75 C 219 89, 200 116, 174 134 '
    'C 188 112, 198 92, 192 82 C 186 73, 164 76, 144 84 Z'
)
SWOOSH_BOTTOM_PATH = (
    'M 82 134 C 56 152, 42 172, 50 184 C 58 195, 84 192, 108 182 '
    'C 86 184, 68 183, 64 174 C 59 164, 68 148, 82 134 Z'
)
STAR_PATH = (
    'M 128 38 C 131 96, 160 125, 218 128 C 160 131, 131 160, 128 218 '
    'C 125 160, 96 131, 38 128 C 96 125, 125 96, 128 38 Z'
)

MONOCHROME_MARK_SVG = (
    f'<path d="{SWOOSH_TOP_PATH}" fill="#FFFFFF" opacity="0.88"/>'
    f'<path d="{SWOOSH_BOTTOM_PATH}" fill="#FFFFFF" opacity="0.88"/>'
    f'<path d="{STAR_PATH}" fill="#FFFFFF"/>'
)


def _sample_cubic(
    p0: tuple[float, float],
    p1: tuple[float, float],
    p2: tuple[float, float],
    p3: tuple[float, float],
    steps: int = 36,
) -> list[tuple[float, float]]:
    pts: list[tuple[float, float]] = []
    for i in range(1, steps + 1):
        t = i / steps
        mt = 1.0 - t
        x = (mt**3) * p0[0] + 3 * (mt**2) * t * p1[0] + 3 * mt * (t**2) * p2[0] + (t**3) * p3[0]
        y = (mt**3) * p0[1] + 3 * (mt**2) * t * p1[1] + 3 * mt * (t**2) * p2[1] + (t**3) * p3[1]
        pts.append((x, y))
    return pts


def _polygon_from_cubics(
    start: tuple[float, float],
    segments: list[tuple[tuple[float, float], tuple[float, float], tuple[float, float]]],
    scale: float,
    steps: int = 40,
) -> list[tuple[float, float]]:
    pts: list[tuple[float, float]] = [(start[0] * scale, start[1] * scale)]
    cur = start
    for c1, c2, end in segments:
        for x, y in _sample_cubic(cur, c1, c2, end, steps=steps):
            pts.append((x * scale, y * scale))
        cur = end
    return pts


def _linear_gradient_image(
    size: int,
    x1: float,
    y1: float,
    x2: float,
    y2: float,
    stops: list[tuple[float, tuple[int, int, int]]],
) -> Image.Image:
    # Fast pixel-exact linear gradient in 256x256 space scaled to `size`.
    dx = x2 - x1
    dy = y2 - y1
    denom = dx * dx + dy * dy
    inv_size = 256.0 / float(size)
    buf = bytearray(size * size * 4)
    idx = 0
    for py in range(size):
        sy = (py + 0.5) * inv_size
        wy = (sy - y1) * dy
        for px in range(size):
            sx = (px + 0.5) * inv_size
            t = ((sx - x1) * dx + wy) / denom
            if t <= stops[0][0]:
                r, g, b = stops[0][1]
            elif t >= stops[-1][0]:
                r, g, b = stops[-1][1]
            else:
                r, g, b = stops[-1][1]
                for i in range(len(stops) - 1):
                    t0, c0 = stops[i]
                    t1, c1 = stops[i + 1]
                    if t0 <= t <= t1:
                        u = (t - t0) / max(1e-6, t1 - t0)
                        r = int(round(c0[0] + (c1[0] - c0[0]) * u))
                        g = int(round(c0[1] + (c1[1] - c0[1]) * u))
                        b = int(round(c0[2] + (c1[2] - c0[2]) * u))
                        break
            buf[idx] = r
            buf[idx + 1] = g
            buf[idx + 2] = b
            buf[idx + 3] = 255
            idx += 4
    return Image.frombytes('RGBA', (size, size), bytes(buf))


def _render_spark_vector(size: int, with_background: bool) -> Image.Image:
    hi = max(512, size * 4)
    scale = hi / 256.0
    canvas = Image.new('RGBA', (hi, hi), (0, 0, 0, 0))

    if with_background:
        # Outer border + inner rounded rect matching logo_with_background.svg:
        # rect x=8 y=8 w=240 h=240 rx=56 stroke-width=2.5
        border_grad = _linear_gradient_image(
            hi, 28, 16, 228, 240,
            [(0.0, (83, 102, 178)), (0.55, (55, 69, 126)), (1.0, (34, 43, 82))],
        )
        bg_grad = _linear_gradient_image(
            hi, 36, 20, 220, 236,
            [(0.0, (23, 31, 54)), (0.52, (13, 18, 34)), (1.0, (7, 10, 19))],
        )
        pad = 8.0 * scale
        stroke_half = max(1.25 * scale, (hi / size) * 0.55)
        outer_mask = Image.new('L', (hi, hi), 0)
        ImageDraw.Draw(outer_mask).rounded_rectangle(
            (pad - stroke_half, pad - stroke_half, hi - pad + stroke_half, hi - pad + stroke_half),
            radius=(56.0 + 1.25) * scale,
            fill=255,
        )
        inner_mask = Image.new('L', (hi, hi), 0)
        ImageDraw.Draw(inner_mask).rounded_rectangle(
            (pad + stroke_half, pad + stroke_half, hi - pad - stroke_half, hi - pad - stroke_half),
            radius=max(1.0, (56.0 - 1.25) * scale),
            fill=255,
        )
        canvas.paste(border_grad, (0, 0), outer_mask)
        canvas.paste(bg_grad, (0, 0), inner_mask)

    # Blue-indigo orbital swooshes matching exact SVG paths & gradient (#6c83d8 -> #8399e8 -> #768ce0)
    swoosh_grad = _linear_gradient_image(
        hi, 48, 184, 212, 72,
        [(0.0, (108, 131, 216)), (0.50, (131, 153, 232)), (1.0, (118, 140, 224))],
    )
    swoosh_mask = Image.new('L', (hi, hi), 0)
    sm_draw = ImageDraw.Draw(swoosh_mask)
    top_poly = _polygon_from_cubics(
        (144.0, 84.0),
        [
            ((169.0, 65.0), (204.0, 59.0), (212.0, 75.0)),
            ((219.0, 89.0), (200.0, 116.0), (174.0, 134.0)),
            ((188.0, 112.0), (198.0, 92.0), (192.0, 82.0)),
            ((186.0, 73.0), (164.0, 76.0), (144.0, 84.0)),
        ],
        scale,
    )
    bot_poly = _polygon_from_cubics(
        (82.0, 134.0),
        [
            ((56.0, 152.0), (42.0, 172.0), (50.0, 184.0)),
            ((58.0, 195.0), (84.0, 192.0), (108.0, 182.0)),
            ((86.0, 184.0), (68.0, 183.0), (64.0, 174.0)),
            ((59.0, 164.0), (68.0, 148.0), (82.0, 134.0)),
        ],
        scale,
    )
    sm_draw.polygon(top_poly, fill=255)
    sm_draw.polygon(bot_poly, fill=255)
    swoosh_layer = Image.new('RGBA', (hi, hi), (0, 0, 0, 0))
    swoosh_layer.paste(swoosh_grad, (0, 0), swoosh_mask)
    canvas.alpha_composite(swoosh_layer)

    # Crisp white 4-point star
    star_poly = _polygon_from_cubics(
        (128.0, 38.0),
        [
            ((131.0, 96.0), (160.0, 125.0), (218.0, 128.0)),
            ((160.0, 131.0), (131.0, 160.0), (128.0, 218.0)),
            ((125.0, 160.0), (96.0, 131.0), (38.0, 128.0)),
            ((96.0, 125.0), (125.0, 96.0), (128.0, 38.0)),
        ],
        scale,
    )
    star_layer = Image.new('RGBA', (hi, hi), (0, 0, 0, 0))
    ImageDraw.Draw(star_layer).polygon(star_poly, fill=(255, 255, 255, 255))
    canvas.alpha_composite(star_layer)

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


def outputs() -> dict[str, bytes]:
    result: dict[str, bytes] = {}

    # 256px app/taskbar/about logo (with dark obsidian background squircle)
    s_bg = io.BytesIO()
    _render_spark_vector(256, with_background=True).save(s_bg, format='PNG', optimize=True)
    result['logo_256.png'] = s_bg.getvalue()

    # 256px transparent logo without background (used for 777000 service chat & overlays)
    s_nobg = io.BytesIO()
    _render_spark_vector(256, with_background=False).save(s_nobg, format='PNG', optimize=True)
    result['logo_256_no_margin.png'] = s_nobg.getvalue()

    # Multi-size Windows ICO (with dark squircle background at every size 16..256)
    icon_images = [_render_spark_vector(size, with_background=True) for size in ICON_SIZES]
    result['spark.ico'] = ico_bytes(icon_images)

    # Monochrome Windows tray SVGs derived directly from logo_without_background.svg
    for name, extra in (
            ('tray_monochrome.svg', ''),
            ('tray_monochrome_attention.svg', '<circle cx="212" cy="44" r="36" fill="#FFFFFF"/>'),
            ('tray_monochrome_mute.svg', '<path d="M32 224L224 32" stroke="#FFFFFF" stroke-width="26" stroke-linecap="round"/>')):
        result[name] = (
            '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 256 256">'
            f'{MONOCHROME_MARK_SVG}{extra}</svg>\r\n'
        ).encode('utf-8')
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description='Generate Spark PNG, ICO, and monochrome tray SVG assets from official Spark vectors.')
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--verify', action='store_true')
    parser.add_argument('--force', action='store_true')
    args = parser.parse_args(argv)
    output = args.output.resolve()
    payloads = outputs()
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
    print(json.dumps({
        'mode': 'verify' if args.verify else 'generate',
        'icon_sizes': ICON_SIZES,
        'assets': [{'name': name, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()} for name, data in payloads.items()],
        'mismatches': failures,
    }, indent=2))
    return 2 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
