#!/usr/bin/env python3
"""Checks the cas and dls screenshots taken by tests/run-runtime-tests.sh.

usage: check_sharpening.py <dir>
<dir>/<case>/ holds the screenshot of one vkcube frame with the effects (<name>.png) and without (<name>_original.png).
The cas results are compared with a model of src/shader/cas.frag.glsl, which at the default options is AMD's CAS,
and the options are checked for what they promise: stronger edges, no halos, unchanged colors, no amplified noise.
Needs numpy and Pillow (python3-numpy, python3-pil). Prints PASS/FAIL lines, exits 1 on failures.
"""
import glob
import os
import sys

import numpy as np
from PIL import Image

LUMA = np.array([0.2126, 0.7152, 0.0722])


def shift(img, dx, dy):
    p = np.pad(img, ((1, 1), (1, 1), (0, 0)), mode='edge')
    return p[1 + dy:p.shape[0] - 1 + dy, 1 + dx:p.shape[1] - 1 + dx]


def smoothstep(lo, hi, x):
    t = np.clip((x - lo) / (hi - lo), 0, 1)
    return t * t * (3 - 2 * t)


def cas(img, sharpness=0.4, denoise=0.0, luma_only=False, anti_halo=0.0, hdr=False):
    """The model of cas.frag.glsl, in float64."""
    a, b, c = shift(img, -1, -1), shift(img, 0, -1), shift(img, 1, -1)
    d, e, f = shift(img, -1, 0), img, shift(img, 1, 0)
    g, h, i = shift(img, -1, 1), shift(img, 0, 1), shift(img, 1, 1)
    scale = np.ones(img.shape[:2] + (1,))
    if hdr:
        scale = np.maximum(2.0 * np.max([a, b, c, d, e, f, g, h, i], axis=0).max(-1, keepdims=True), 1 / 65536)
        a, b, c, d, e, f, g, h, i = [x / scale for x in (a, b, c, d, e, f, g, h, i)]
    mn = np.minimum.reduce([d, e, f, b, h])
    mn2 = np.minimum.reduce([mn, a, g, c, i])
    mx = np.maximum.reduce([d, e, f, b, h])
    mx2 = np.maximum.reduce([mx, a, g, c, i])
    mn_soft, mx_soft = mn + mn2, mx + mx2
    amp = np.sqrt(np.clip(np.minimum(mn_soft, 2.0 - mx_soft) / np.maximum(mx_soft, 1 / 65536), 0, 1))
    w = -amp / (8.0 - 3.0 * min(sharpness, 1.0))
    cas_color = ((b + d + f + h) * w + e) / (1 + 4 * w)
    delta = (cas_color - e) * max(sharpness, 1.0)
    if denoise > 0:
        threshold = denoise * 0.15
        delta = delta * smoothstep(0.5 * threshold, 1.5 * threshold, (mx2 - mn2) @ LUMA)[..., None]
    if luma_only:
        delta = (delta @ LUMA)[..., None] * np.ones(3)
    out = e + delta
    if anti_halo > 0:
        margin = (1 - anti_halo) * 0.5 * (mx2 - mn2)
        out = np.clip(out, mn2 - margin, mx2 + margin)
    if hdr:
        return np.clip(out, np.minimum(e, 0), 1) * scale
    return np.clip(out, 0, 1)


def load(path):
    return np.asarray(Image.open(path).convert('RGB')).astype(np.float64) / 255


def shots(directory, case):
    files = sorted(glob.glob(os.path.join(directory, case, '*.png')))
    original = [f for f in files if f.endswith('_original.png')]
    processed = [f for f in files if not f.endswith('_original.png')]
    if len(original) != 1 or len(processed) != 1:
        raise FileNotFoundError(f'{case}: expected one screenshot with and one without effects, found {files}')
    return load(processed[0]), load(original[0])


def gradient(img):
    lum = img @ LUMA
    return np.abs(np.diff(lum, axis=1))[:-1, :] + np.abs(np.diff(lum, axis=0))[:, :-1]


def main():
    directory = sys.argv[1]
    failures = []

    def check(name, ok, detail):
        print(f'{"PASS" if ok else "FAIL"}  sharpening-{name}: {detail}')
        if not ok:
            failures.append(name)

    try:
        cas04, clean = shots(directory, 'cas-default')
        cas10, _ = shots(directory, 'cas-1.0')
        cas25, _ = shots(directory, 'cas-2.5')
        luma, _ = shots(directory, 'cas-luma')
        halo, _ = shots(directory, 'cas-antihalo')
        noisy, _ = shots(directory, 'noise')
        ncas, _ = shots(directory, 'noise-cas')
        nden, _ = shots(directory, 'noise-cas-denoise')
        nall, _ = shots(directory, 'noise-cas-all')
        dls0, _ = shots(directory, 'dls-denoise-0')
        dls1, _ = shots(directory, 'dls-denoise-1')
    except FileNotFoundError as error:
        check('screenshots', False, str(error))
        return 1

    quantize = lambda x: np.round(np.clip(x, 0, 1) * 255)
    # the GPU computes in float32 and rounds the result to 8 bits: allow 1 step in a few pixels
    for name, result, source, options in [
        ('model-default', cas04, clean, {}),
        ('model-1.0', cas10, clean, dict(sharpness=1.0)),
        ('model-2.5', cas25, clean, dict(sharpness=2.5)),
        ('model-luma', luma, clean, dict(sharpness=1.0, luma_only=True)),
        ('model-antihalo', halo, clean, dict(sharpness=2.0, anti_halo=1.0)),
        ('model-denoise', nden, noisy, dict(sharpness=1.0, denoise=1.0)),
        ('model-all', nall, noisy, dict(sharpness=2.0, denoise=1.0, anti_halo=0.5, luma_only=True)),
    ]:
        diff = np.abs(quantize(cas(source, **options)) - quantize(result))
        share = np.count_nonzero(diff.max(-1)) / diff[..., 0].size
        check(name, diff.max() <= 1 and share < 0.01, f'max difference {int(diff.max())}, {share:.3%} of the pixels differ')

    edges = gradient(clean) > 0.08
    flat = gradient(clean) < 0.004
    edge_gain = lambda img, ref: gradient(img)[edges].mean() / gradient(ref)[edges].mean()
    e04, e10, e25 = edge_gain(cas04, clean), edge_gain(cas10, clean), edge_gain(cas25, clean)
    check('stronger', 1.1 < e04 < e10 < e25, f'edge contrast x{e04:.2f} (default) < x{e10:.2f} (1.0) < x{e25:.2f} (2.5)')

    lo = np.min([shift(clean, dx, dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)], axis=0)
    hi = np.max([shift(clean, dx, dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)], axis=0)
    overshoot = lambda img: (np.maximum(img - hi, 0) + np.maximum(lo - img, 0)) * 255
    check('antihalo', overshoot(halo).max() <= 1.0 and edge_gain(halo, clean) > 1.0,
          f'overshoot {overshoot(halo).max():.0f} steps with casAntiHalo = 1 (casSharpness 2.5 without it: {overshoot(cas25).max():.0f})')

    def chroma_shift(img):
        cb = lambda x: x[..., 2] - x @ LUMA
        cr = lambda x: x[..., 0] - x @ LUMA
        return (np.abs(cb(img) - cb(clean)) + np.abs(cr(img) - cr(clean))).mean() * 255

    check('luma', chroma_shift(luma) < 0.4 * chroma_shift(cas10) and edge_gain(luma, clean) > 0.95 * e10,
          f'color change {chroma_shift(luma):.3f} with casLumaOnly vs {chroma_shift(cas10):.3f}, same edges')

    noise = lambda img: gradient(img)[flat].mean() / gradient(noisy)[flat].mean()
    check('denoise', noise(ncas) > 2.0 and noise(nden) < 1.3 and edge_gain(nden, noisy) > 0.9 * edge_gain(ncas, noisy),
          f'grain x{noise(ncas):.2f} without casDenoise, x{noise(nden):.2f} with casDenoise = 1, '
          f'edges x{edge_gain(ncas, noisy):.2f} vs x{edge_gain(nden, noisy):.2f}')

    check('dls-denoise', np.abs(dls0 - dls1).max() > 0, 'dlsDenoise changes the result')

    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
