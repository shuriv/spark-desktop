from __future__ import annotations

import io
from pathlib import PurePosixPath
import struct
import zlib

from PIL import Image

ASSET_PREFIX = 'Telegram/Resources/spark/'
ASSET_PATHS = frozenset(ASSET_PREFIX + name for name in
    ('logo_256.png', 'logo_256_no_margin.png', 'spark.ico'))
ASSET_LIMIT = 1024 * 1024
ICON_SIZES = frozenset((16, 20, 24, 32, 40, 48, 64, 128, 256))


def is_source_asset(name: str) -> bool:
    relative = name[len('source/'):] if name.startswith('source/') else name
    return relative in ASSET_PATHS


def _validate_png(data: bytes, size: int) -> None:
    if not data.startswith(b'\x89PNG\r\n\x1a\n'):
        raise ValueError('invalid PNG signature')
    position = 8
    chunks = []
    while position < len(data):
        if position + 12 > len(data):
            raise ValueError('truncated PNG')
        length = struct.unpack_from('>I', data, position)[0]
        end = position + 12 + length
        if end > len(data):
            raise ValueError('truncated PNG chunk')
        kind = data[position + 4:position + 8]
        payload = data[position + 8:position + 8 + length]
        crc = struct.unpack_from('>I', data, end - 4)[0]
        if zlib.crc32(kind + payload) & 0xffffffff != crc:
            raise ValueError('invalid PNG checksum')
        if kind not in (b'IHDR', b'IDAT', b'IEND'):
            raise ValueError('unexpected PNG metadata')
        if kind == b'IHDR':
            if chunks or length != 13:
                raise ValueError('invalid PNG header')
            width, height, depth, color = struct.unpack_from('>IIBB', payload)
            if (width, height) != (size, size) or depth != 8 or color not in (2, 6):
                raise ValueError('invalid PNG dimensions or color format')
        chunks.append(kind)
        position = end
        if kind == b'IEND':
            if length or position != len(data):
                raise ValueError('trailing PNG payload')
            break
    if not chunks or chunks[0] != b'IHDR' or chunks[-1] != b'IEND' or b'IDAT' not in chunks:
        raise ValueError('incomplete PNG')
    with Image.open(io.BytesIO(data)) as image:
        if image.format != 'PNG' or image.size != (size, size):
            raise ValueError('PNG decoding mismatch')
        image.load()


def _validate_ico(data: bytes) -> None:
    if len(data) < 6:
        raise ValueError('truncated ICO')
    reserved, kind, count = struct.unpack_from('<HHH', data)
    if reserved or kind != 1 or not 1 <= count <= len(ICON_SIZES):
        raise ValueError('invalid ICO header')
    offset = 6 + count * 16
    if offset > len(data):
        raise ValueError('truncated ICO directory')
    seen = set()
    for index in range(count):
        width, height, colors, reserved, planes, depth, length, start = struct.unpack_from('<BBBBHHII', data, 6 + index * 16)
        size = width or 256
        if size not in ICON_SIZES or (height or 256) != size or size in seen:
            raise ValueError('invalid ICO dimensions')
        if colors or reserved or planes != 1 or depth != 32 or not length or start != offset:
            raise ValueError('invalid ICO entry')
        if start + length > len(data):
            raise ValueError('truncated ICO image')
        _validate_png(data[start:start + length], size)
        seen.add(size)
        offset += length
    if offset != len(data):
        raise ValueError('trailing ICO payload')
    with Image.open(io.BytesIO(data)) as image:
        if image.format != 'ICO':
            raise ValueError('ICO decoding mismatch')
        for size in seen:
            image.ico.getimage((size, size)).load()


def asset_problems(name: str, data: bytes) -> list[str]:
    if not is_source_asset(name):
        return ['binary path is not an approved Spark source asset']
    if not 0 < len(data) <= ASSET_LIMIT:
        return ['Spark source asset exceeds the 1 MiB limit or is empty']
    try:
        if PurePosixPath(name).suffix == '.png':
            _validate_png(data, 256)
        else:
            _validate_ico(data)
    except (ValueError, OSError, SyntaxError, struct.error):
        return ['invalid Spark source asset format, dimensions or payload']
    return []
