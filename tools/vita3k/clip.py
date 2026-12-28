"""Animated WebP for the project page, without leftovers of earlier frames.

libwebp's own animation encoder skips the blocks that barely moved since the
frame before. A slow fade never moves enough, so the old screen stays under the
new one. Here a block is compared with the picture it was last drawn from.
"""
import io
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image

BLOCK = 16      # a VP8 macroblock: nothing leaks from one to the next
NOTICEABLE = 2  # levels out of 255


def _u24(value):
    return int(value).to_bytes(3, "little")


def _chunk(name, data):
    return name + len(data).to_bytes(4, "little") + data + b"\0" * (len(data) & 1)


def _still(image, quality):
    """The picture chunks of one WebP file, ready for an animation frame."""
    out = io.BytesIO()
    image.save(out, "WEBP", quality=quality, method=4, exact=True)
    data, at, kept = out.getvalue(), 12, b""
    while at < len(data):
        size = int.from_bytes(data[at + 4:at + 8], "little")
        end = at + 8 + size + (size & 1)
        if data[at:at + 4] in (b"ALPH", b"VP8 ", b"VP8L"):
            kept += data[at:end]
        at = end
    return kept


def _blocks(change):
    h, w = change.shape
    return change.reshape(h // BLOCK, BLOCK, w // BLOCK, BLOCK).max((1, 3))


def _grow(mask):
    wide = np.pad(mask, 1)
    return np.any([np.roll(wide, (y, x), (0, 1)) for y in (-1, 0, 1) for x in (-1, 0, 1)], 0)[1:-1, 1:-1]


def _pixels(mask):
    return mask.repeat(BLOCK, 0).repeat(BLOCK, 1)


def write(path, frames, fps, quality=82):
    """`frames` gives RGB arrays whose sides are multiples of 16."""
    drawn, parts, shown = None, [], []
    pool = ThreadPoolExecutor(4)
    for n, frame in enumerate(frames):
        if drawn is None:
            drawn = np.zeros_like(frame)
            stale = np.ones((frame.shape[0] // BLOCK, frame.shape[1] // BLOCK), bool)
        else:
            stale = _blocks(np.abs(frame.astype(np.int16) - drawn).max(2)) > NOTICEABLE
        if not stale.any():
            continue
        ys, xs = np.where(stale)
        top, left = ys.min(), xs.min()
        box = np.s_[top:ys.max() + 1, left:xs.max() + 1]
        area = np.s_[top * BLOCK:(ys.max() + 1) * BLOCK, left * BLOCK:(xs.max() + 1) * BLOCK]
        new, picture = _pixels(stale[box]), frame[area].copy()
        if not new.all():
            # Hidden blocks next to a drawn one keep their picture: the
            # decoder smooths the edge between the two.
            picture[~_pixels(_grow(stale)[box])] = 0
            picture = np.dstack([picture, np.where(new, 255, 0).astype(np.uint8)])
        height, width = new.shape
        head = _u24(left * BLOCK // 2) + _u24(top * BLOCK // 2) + _u24(width - 1) + _u24(height - 1)
        parts.append((head, bytes([0 if picture.shape[2] == 4 else 2]), pool.submit(_still, Image.fromarray(picture), quality)))
        shown.append(n)
        drawn[area][new] = frame[area][new]
    parts = [(head, flags, still.result()) for head, flags, still in parts]
    height, width = drawn.shape[:2]
    times = [round(n * 1000 / fps) for n in shown + [n + 1]]
    body = _chunk(b"VP8X", bytes([0x12, 0, 0, 0]) + _u24(width - 1) + _u24(height - 1))
    body += _chunk(b"ANIM", bytes(6))
    for (head, flags, data), start, end in zip(parts, times, times[1:]):
        body += _chunk(b"ANMF", head + _u24(end - start) + flags + data)
    path.write_bytes(b"RIFF" + (len(body) + 4).to_bytes(4, "little") + b"WEBP" + body)


def worst_block(path, frames, fps):
    """Largest mean error of a block, over the whole clip, against its source."""
    worst, at = 0.0, 0
    with Image.open(path) as clip:
        ends, end = [], 0
        for i in range(clip.n_frames):
            clip.seek(i)
            clip.load()
            end += clip.info["duration"]
            ends.append((end, np.asarray(clip.convert("RGB")).astype(np.int16)))
    for n, frame in enumerate(frames):
        while ends[at][0] <= round(n * 1000 / fps) and at + 1 < len(ends):
            at += 1
        error = np.abs(ends[at][1] - frame).mean(2)
        h, w = error.shape
        worst = max(worst, error.reshape(h // BLOCK, BLOCK, w // BLOCK, BLOCK).mean((1, 3)).max())
    return worst
