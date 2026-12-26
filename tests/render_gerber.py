"""Run after db_tests and render_tests. Requires pygerber==2.4.2, Pillow, numpy and OpenCV."""
from pathlib import Path
import cv2
import numpy as np
from PIL import Image
from pygerber.gerberx3.api.v2 import ColorScheme, GerberFile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build' / 'gerber-render'
OUT.mkdir(exist_ok=True)
DPMM = 160


def compare(name):
    parsed = GerberFile.from_file(ROOT / 'data/fixtures/gerber-render' / (name + '.gbr')).parse()
    info = parsed.get_info()
    target = OUT / (name + '.png')
    parsed.render_raster(target, color_scheme=ColorScheme.DEFAULT_GRAYSCALE, dpmm=DPMM)
    actual = np.asarray(Image.open(target).convert('L')) > 127
    h, w = actual.shape
    x = float(info.min_x_mm) + (np.arange(w)[None, :] + .5) / DPMM
    y = float(info.min_y_mm) + (h - .5 - np.arange(h)[:, None]) / DPMM

    def disk(cx, cy, radius):
        return (x-cx)**2 + (y-cy)**2 <= radius**2

    if name == 'top':
        # Analytic reference from the ODB fixture, independent of EasyDRC and Gerber.
        reference = (x - np.clip(x, 0, 10))**2 + (y-5)**2 <= .25
        angle = np.arctan2(y-5, x-5)
        reference |= (abs(np.hypot(x-5, y-5) - np.sqrt(50)) <= .5) & (abs(angle + np.pi/2) >= np.pi/4)
        reference |= disk(0, 0, .5) | disk(10, 0, .5) | disk(3, 2, .5)
        square = np.maximum(abs(x-15), abs(y-5))
        reference |= ((square <= 2) & (square >= 1)) | (square <= .5)
        reference |= disk(8.000002, 2, 1)
        reference &= ~disk(8.000002, 2, .5)
        reference |= disk(8.000002, 2, .2)
    else:
        def frame(a, b):
            dx, dy = abs(x-10) - a, abs(y-5) - b
            return np.hypot(np.maximum(dx, 0), np.maximum(dy, 0)) + abs(np.minimum(np.maximum(dx, dy), 0)) <= .025
        reference = frame(10, 5) | frame(1, 1)
    # Preserve the actual registration. Allow raster rounding at edges only.
    kernel = np.ones((5, 5), np.uint8)
    ref = reference.astype(np.uint8)
    mismatch = (actual != reference)
    outside = mismatch & (cv2.erode(ref, kernel, borderType=cv2.BORDER_CONSTANT, borderValue=0) == cv2.dilate(ref, kernel))
    Image.fromarray(ref * 255).save(OUT / (name + '-reference.png'))
    Image.fromarray(np.stack([reference, actual, actual], axis=-1).astype(np.uint8) * 255).save(OUT / (name + '-overlay.png'))
    iou = (actual & reference).sum() / (actual | reference).sum()
    print(name, 'IoU', iou, 'outside 2 px', outside.sum(), 'image', w, h)
    assert outside.sum() == 0
    assert iou > (.97 if name == 'top' else .90)


def compare_canvas():
    folder = ROOT / 'data/fixtures/gerber-canvas'
    canvas = np.asarray(Image.open(folder / 'canvas.png').convert('RGB'))[:, :, 0] > 127
    parsed = GerberFile.from_file(folder / 'canvas.gbr').parse()
    info = parsed.get_info()
    path = OUT / 'canvas-gerber.png'
    parsed.render_raster(path, color_scheme=ColorScheme.DEFAULT_GRAYSCALE, dpmm=100)
    pixels = np.asarray(Image.open(path).convert('L')) > 127
    # Register only by the known camera centre and the Gerber bounding box.
    actual = np.zeros_like(canvas)
    left = round((float(info.min_x_mm) + 4) * 100)
    top = round((13 - float(info.max_y_mm)) * 100)
    h, w = pixels.shape
    x, y = max(0, left), max(0, top)
    crop = pixels[y-top:min(h, canvas.shape[0]-top), x-left:min(w, canvas.shape[1]-left)]
    actual[y:y+crop.shape[0], x:x+crop.shape[1]] = crop
    overlay = np.stack([canvas, actual, actual], axis=-1).astype(np.uint8)*255
    Image.fromarray(overlay).save(OUT / 'canvas-overlay.png')
    mask = canvas.astype(np.uint8)
    kernel = np.ones((5, 5), np.uint8)
    outside = (canvas != actual) & (cv2.erode(mask, kernel) == cv2.dilate(mask, kernel))
    iou = (canvas & actual).sum() / (canvas | actual).sum()
    print('Canvas vs PyGerber', 'IoU', iou, 'outside 2 px', outside.sum())
    assert iou > .97 and not outside.any()


def compare_real_profile(board):
    # Independent reference for the two bundled single-surface MM profiles.
    # Sample the original ODB arc centre and direction, without the DB tessellator.
    source = ROOT / 'data' / board / 'steps/pcb/profile'
    if not source.exists():
        print('Missing optional sample:', board)
        return
    parsed = GerberFile.from_file(ROOT / 'data/fixtures' / ('gerber-' + board) / 'Profile.gbr').parse()
    path = OUT / (board + '-profile.png')
    scale = 40
    parsed.render_raster(path, color_scheme=ColorScheme.DEFAULT_GRAYSCALE, dpmm=scale)
    info = parsed.get_info()
    image = np.asarray(Image.open(path).convert('L'))
    reference = np.zeros_like(image)
    offset = np.array([float(info.min_x_mm), float(info.min_y_mm)])
    rings = []
    lines = source.read_text().splitlines()
    assert lines[0] == 'UNITS=MM' and sum(s.startswith('S ') for s in lines) == 1
    for line in lines:
        parts = line.split()
        if not parts or parts[0] not in ('OB', 'OS', 'OC'):
            continue
        end = np.array(parts[1:3], dtype=float)
        if parts[0] == 'OB':
            rings.append([])
        if parts[0] == 'OC':
            center = np.array(parts[3:5], dtype=float)
            delta = rings[-1][-1] - center
            start = np.arctan2(*delta[::-1])
            sweep = (np.arctan2(*(end-center)[::-1]) - start) % (2*np.pi)
            if parts[5] == 'Y':
                sweep -= 2*np.pi
            elif sweep == 0:
                sweep = 2*np.pi
            t = np.linspace(start, start+sweep, 1025)
            rings[-1].extend(center + np.linalg.norm(delta)*np.column_stack([np.cos(t), np.sin(t)]))
        rings[-1].append(end)
    for ring in rings:
        points = np.floor((np.array(ring)-offset)*scale).astype(np.int32)
        points[:, 1] = len(image)-1-points[:, 1]
        cv2.polylines(reference, [points], True, 255, 1)
    # Raster stroke is 2 px wide. Check coverage in both directions.
    missing = (reference > 0) & (cv2.dilate(image, np.ones((5, 5), np.uint8)) == 0)
    extra = (image > 0) & (cv2.dilate(reference, np.ones((7, 7), np.uint8)) == 0)
    print(board, 'rings', len(rings), 'missing', missing.sum(), 'extra', extra.sum())
    assert not missing.any() and not extra.any()


if __name__ == '__main__':
    compare('top')
    compare('Profile')
    compare_canvas()
    for sample in ['rk3368_v1_0', 'sailwind_nbiot-1']:
        compare_real_profile(sample)
