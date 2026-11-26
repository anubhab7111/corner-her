#!/usr/bin/env python3
"""Sakshi sprite pipeline: art/keys/*.png -> art/clean/ -> assets/characters/sakshi/ + manifests + previews.

One command rebuilds everything (new keys included):

    python3 tools/sprite_pipeline.py

Inputs (read-only): art/keys/keys.json and the keys it lists (entries under rejected/ are ignored).
Outputs:
    art/clean/<key>.png           cleaned key, 384x384 RGBA, shared palette (hand-editable, e.g. Pixelorama)
    art/clean/sakshi.gpl          the shared palette as a GIMP/Pixelorama palette
    assets/characters/sakshi/<clip>/frame_%03d.png   exported clips
    assets/characters/sakshi_256/<clip>/...          the same clips at 2x2 sub-cells (docked mode)
    dialogue_packs/*/manifest.json   "assets" block of every pack
    art/preview/<clip>.gif, art/preview/contact_sheet.png, art/preview/index.html

Hand edits: a file in art/clean/ that differs from what this script last wrote there (recorded in
art/clean/.pipeline.json) and is newer than its key is never overwritten without asking. Later stages
use the clean file as it is on disk, so hand edits flow into the clips.

Decisions (see README, "Sprites"): neutral's detected ~10 px grid (125 cells) for every key, each art
pixel split into 3x3 output pixels (the AI draws the face at about twice the grid's resolution),
128 x 128 art pixel canvas = 384 x 384 frames shown at integer scale 1, front-facing, shared
24-colour palette from neutral + 4 expression accents, code-drawn overlays on the art-pixel grid.

Dependencies: Python 3, Pillow, numpy.
"""
import argparse
import hashlib
import json
import os
import sys
import time
from collections import deque
from contextlib import contextmanager
from dataclasses import dataclass
from typing import Optional

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEYS_DIR = os.path.join(ROOT, "art", "keys")
CLEAN_DIR = os.path.join(ROOT, "art", "clean")
PREVIEW_DIR = os.path.join(ROOT, "art", "preview")
TOOLS_DIR = os.path.join(ROOT, "tools")
PACKS_DIR = os.path.join(ROOT, "dialogue_packs")
CHAR_DIR = os.path.join(ROOT, "assets", "characters", "sakshi")
DOCKED_SUB = 2              # docked mode: 2x2 sub-cells per art pixel -> 256 x 256 frames (decision)
DOCKED_DIR = os.path.join(ROOT, "assets", "characters", "sakshi_256")  # 128 art px x DOCKED_SUB
FRAME_PATTERN = "<mood>/frame_%03d.png"

GRID_CELLS = 125            # cells per side of the keys' (uneven, ~10 px) pixel grid
SUB = 3                     # output pixels per art pixel and axis
ART = 128                   # canvas in art pixels
CANVAS = ART * SUB          # 384 x 384 frames
DISPLAY_SCALE = 1           # integer, nearest-neighbour
PAD_L = (CANVAS - GRID_CELLS * SUB) // 2   # 4 px: the 375 px snapped image sits centred ...
PAD_T = CANVAS - GRID_CELLS * SUB          # 9 px: ... and on the bottom edge (feet down)
POCKET_NEAR = 2             # enclosed light pockets <= 2 cells from the outside are trapped background

# ----------------------------------------------------------------------------------------------
# Clip recipes. Keys are referenced by name; a clip whose keys don't exist yet is skipped (the app
# then falls back to its placeholder), so new keys are picked up on the next run.
#   frames: list of (key, dy_art_px) or (key, dy, overlay_step) - built by the helpers below
# ----------------------------------------------------------------------------------------------

def _idle(talk=False):
    """3 s at 8 fps: breathing bob (1 art px) and one blink; talk = mouth pattern on top."""
    keys = ["neutral"] * 24
    if talk:
        mouth = "NTTNTNTTNNTNTTNN"        # 2 s talking pattern, then repeat
        keys = ["talk" if mouth[i % 16] == "T" else "neutral" for i in range(16)]
        keys[13] = "blink"
        return [(k, 0 if i < 8 else 1) for i, k in enumerate(keys)]
    keys[9] = "blink"
    return [(k, 0 if i < 12 else 1) for i, k in enumerate(keys)]

@dataclass(frozen=True)
class Clip:
    mood: str                         # manifest mood this clip belongs to
    fps: int
    loop: bool
    frames: list                      # [(key, dy in art px)], one entry per frame
    overlay: Optional[str] = None     # sparkles | zzz | anger | hearts


CLIPS = {
    "idle":    Clip("idle", 8, True, _idle()),
    "neutral": Clip("neutral", 8, True, _idle()),
    "talk":    Clip("talk", 8, True, _idle(talk=True)),
    "happy":   Clip("happy", 8, True, [("happy", 0), ("happy", 0), ("loving_alt", 0), ("loving_alt", 0)] * 2, "sparkles"),
    "loving":       Clip("loving", 6, True, [("loving", 0 if i < 6 else 1) for i in range(12)], "hearts"),
    "loving_hug":   Clip("loving", 6, True, [("hug", 0 if i < 6 else 1) for i in range(12)], "hearts"),
    "loving_teary": Clip("loving", 6, True, [("teary", 0 if i < 6 else 1) for i in range(12)], "hearts"),
    "caring":  Clip("caring", 4, True, [("caring", 0 if i < 4 else 1) for i in range(8)]),
    "sassy":   Clip("sassy", 4, True, [("sassy", 0)] * 4, "anger"),
    "sleepy":  Clip("sleepy", 4, True, [("sleepy", (i // 3) % 2) for i in range(12)], "zzz"),
    "wave":    Clip("wave", 5, False, [("wave1", 0), ("wave2+", 0)] * 3),
}
# Moods whose manifest entry lists several clips: one is picked at random per appearance.
VARIANTS = {"loving": ["loving", "loving_hug", "loving_teary"]}
# wave2's hand is moved 1 art px further out (decision): neutral is the clean plate behind it.
WAVE_HAND = dict(base="wave2", plate="neutral", box_art=(20, 20, 55, 78), shift_art=(-1, 0))

# ----------------------------------------------------------------------------------------------
# Small utilities
# ----------------------------------------------------------------------------------------------

def log(*a):
    print(*a, flush=True)


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_json(path, obj):
    text = json.dumps(obj, indent=2, ensure_ascii=False) + "\n"
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(tmp, path)


def srgb_to_lab(rgb):
    c = np.asarray(rgb, np.float64) / 255.0
    c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    m = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
    xyz = c @ m.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > (6 / 29) ** 3, np.cbrt(xyz), xyz / (3 * (6 / 29) ** 2) + 4 / 29)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], axis=-1)

# ----------------------------------------------------------------------------------------------
# 1. Grid detection and snapping
# ----------------------------------------------------------------------------------------------

def load_rgb(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def edge_energy(img, axis):
    d = np.abs(np.diff(img, axis=axis)).sum(axis=2)
    return np.concatenate([[0.0], d.sum(axis=0 if axis == 1 else 1)])


def grid_cuts(e, n, period, smin=7, smax=13):
    """Exactly n cells over len(e) px: cut where colours change most, gaps near `period` (DP)."""
    length = len(e)
    lam = 0.02 * np.percentile(e[e > 0], 90)
    ee = np.concatenate([e, [0.0]])
    neg = -1e18
    best = np.full(length + 1, neg)
    best[0] = 0.0
    choice = np.zeros((n + 1, length + 1), dtype=np.int16)
    for k in range(1, n + 1):
        nb = np.full(length + 1, neg)
        arg = np.zeros(length + 1, dtype=np.int16)
        for s in range(smin, smax + 1):
            cand = np.full(length + 1, neg)
            cand[s:] = best[:length + 1 - s] - lam * (s - period) ** 2
            better = cand > nb
            nb[better] = cand[better]
            arg[better] = s
        best = nb + ee
        choice[k] = arg
    cuts = [length]
    for k in range(n, 0, -1):
        cuts.append(cuts[-1] - int(choice[k][cuts[-1]]))
    cuts = np.array(cuts[::-1])
    if cuts[0] != 0:
        raise ValueError("grid fit failed")
    return cuts


def detect_grid(img):
    p = img.shape[1] / GRID_CELLS
    return grid_cuts(edge_energy(img, 1), GRID_CELLS, p), grid_cuts(edge_energy(img, 0), GRID_CELLS, p)


def snap(img, bx, by, sub=1, inset=False):
    """Majority colour per (sub-)cell: pixels binned to 5 bits/channel, the most common bin averaged."""
    h, w = img.shape[:2]

    def split(b):
        out = []
        for i in range(len(b) - 1):
            out.extend(np.linspace(b[i], b[i + 1], sub + 1).round().astype(int)[:-1])
        return np.array(out + [b[-1]])

    sx, sy = split(bx), split(by)
    ncol, nrow = len(sx) - 1, len(sy) - 1
    col = np.searchsorted(sx, np.arange(w), side="right") - 1
    row = np.searchsorted(sy, np.arange(h), side="right") - 1
    vx, vy = np.ones(w, bool), np.ones(h, bool)
    if inset:                                   # skip the blended first/last pixel of wide cells
        for b, v in ((sx, vx), (sy, vy)):
            for i in range(len(b) - 1):
                if b[i + 1] - b[i] >= 5:
                    v[b[i]] = v[b[i + 1] - 1] = False
    valid = vy[:, None] & vx[None, :]
    cell = (row[:, None] * ncol + col[None, :])[valid].astype(np.int64)
    px = img[valid]
    q = px.astype(np.int64) >> 3
    key = cell * 32768 + q[:, 0] * 1024 + q[:, 1] * 32 + q[:, 2]
    uniq, inv, counts = np.unique(key, return_inverse=True, return_counts=True)
    ucell = uniq // 32768
    order = np.lexsort((-counts, ucell))                      # per cell, most common bin first
    first = order[np.r_[True, ucell[order][1:] != ucell[order][:-1]]]
    is_best = np.zeros(len(uniq), bool)
    is_best[first] = True
    m = is_best[inv]
    n = np.bincount(cell[m], minlength=nrow * ncol).astype(np.float64)
    out = np.stack([np.bincount(cell[m], weights=px[m, c], minlength=nrow * ncol) for c in range(3)], axis=1)
    return (out / np.maximum(n, 1)[:, None]).reshape(nrow, ncol, 3).astype(np.float32)

# ----------------------------------------------------------------------------------------------
# 2. Background removal (flood fill from the edges only - never colour-key white)
# ----------------------------------------------------------------------------------------------

def light_unsaturated(c):
    mx, mn = c.max(axis=-1), c.min(axis=-1)
    return (mn >= 185) & (mx - mn <= 40)           # white paper + the generator's light-grey halo


def flood_from_edges(cells):
    h, w = cells.shape[:2]
    cand = light_unsaturated(cells)
    bg = np.zeros((h, w), bool)
    q = deque((j, i) for j in range(h) for i in (0, w - 1) if cand[j, i])
    q.extend((j, i) for i in range(w) for j in (0, h - 1) if cand[j, i])
    for j, i in q:
        bg[j, i] = True
    while q:
        j, i = q.popleft()
        for y, x in ((j + 1, i), (j - 1, i), (j, i + 1), (j, i - 1)):
            if 0 <= y < h and 0 <= x < w and cand[y, x] and not bg[y, x]:
                bg[y, x] = True
                q.append((y, x))
    return bg, cand & ~bg


def regions(mask):
    h, w = mask.shape
    lab = np.zeros((h, w), int)
    n = 0
    for j, i in zip(*np.where(mask)):
        if lab[j, i]:
            continue
        n += 1
        lab[j, i] = n
        q = deque([(j, i)])
        while q:
            y, x = q.popleft()
            for yy, xx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
                if 0 <= yy < h and 0 <= xx < w and mask[yy, xx] and not lab[yy, xx]:
                    lab[yy, xx] = n
                    q.append((yy, xx))
    return lab, n


def dist_to(mask):
    """Chebyshev distance (cells) to the nearest True cell."""
    h, w = mask.shape
    d = np.where(mask, 0, 10 ** 6)
    for _ in range(max(h, w)):
        p = np.pad(d, 1, constant_values=10 ** 6)
        nd = np.minimum(d, np.minimum.reduce([p[1 + dy:h + 1 + dy, 1 + dx:w + 1 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1)]) + 1)
        if (nd == d).all():
            break
        d = nd
    return d

# ----------------------------------------------------------------------------------------------
# 3. Palette
# ----------------------------------------------------------------------------------------------

PALETTE_FILE = os.path.join(TOOLS_DIR, "sprite_palette.json")


def kmeans_palette(colors, weights, k, seed=7, iters=60):
    lab = srgb_to_lab(colors)
    w = weights.astype(np.float64)
    anchors = [int(np.argmin(lab[:, 0])), int(np.argmax(lab[:, 0]))]     # outline + white stay
    rng = np.random.default_rng(seed)
    cent = [lab[a] for a in anchors]
    while len(cent) < k:
        d = np.min([((lab - c) ** 2).sum(1) for c in cent], axis=0) * w
        cent.append(lab[rng.choice(len(lab), p=d / d.sum())])
    cent = np.array(cent)
    for _ in range(iters):
        a = np.argmin(((lab[:, None, :] - cent[None]) ** 2).sum(2), axis=1)
        for j in range(2, k):
            m = a == j
            if m.any():
                cent[j] = (lab[m] * w[m, None]).sum(0) / w[m].sum()
    a = np.argmin(((lab[:, None, :] - cent[None]) ** 2).sum(2), axis=1)
    pal = np.array([(colors[a == j] * w[a == j, None]).sum(0) / w[a == j].sum() if (a == j).any() else colors[anchors[min(j, 1)]]
                    for j in range(k)])
    pal = np.round(pal).astype(np.uint8)
    return pal[np.argsort(srgb_to_lab(pal)[:, 0])]


def write_palette_file(base, accents, rule):
    tri = lambda c: "[%d, %d, %d]" % tuple(int(v) for v in c)
    text = ("{\n"
            '  "_comment": "Shared sprite palette. base: colours k-means\'d (Lab) from neutral with the darkest outline and brightest white pinned; '
            'accents: expression colours (blush / mouth) used only where the base palette is clearly wrong. Frozen so re-runs are stable; '
            'regenerate with --rebuild-palette.",\n'
            '  "base": [\n    ' + ",\n    ".join(tri(c) for c in base) + "\n  ],\n"
            '  "accents": [\n    ' + ",\n    ".join(tri(c) for c in accents) + "\n  ],\n"
            '  "accent_rule": {"min_base_error": %.1f, "min_gain": %.1f}\n}\n' % (rule["min_base_error"], rule["min_gain"]))
    with open(PALETTE_FILE, "w", encoding="utf-8") as f:
        f.write(text)


def build_palette(cells_by_key, base_n=24, n_acc=4):
    """Recompute the palette (only with --rebuild-palette): base from neutral, accents from the rest."""
    c = cells_by_key["neutral"]
    m = ~(c["bg"] | c["shallow"])
    u, n = np.unique(c["cells"][m].round().astype(np.uint8), axis=0, return_counts=True)
    base = kmeans_palette(u, n, base_n)
    pts = []
    bl = srgb_to_lab(base)
    for k, ck in cells_by_key.items():
        if k == "neutral":
            continue
        m = ~(ck["bg"] | ck["shallow"])
        lab = srgb_to_lab(ck["cells"])
        de = np.sqrt(((lab[..., None, :] - bl) ** 2).sum(-1)).min(-1)
        hue = (np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) + 360) % 360
        chroma = np.hypot(lab[..., 1], lab[..., 2])
        pts.append(ck["cells"][m & (de > 14) & ~((hue > 42) & (hue < 85)) & (chroma > 12)])   # not skin-like
    pts = np.concatenate(pts).round().astype(np.uint8)
    u, n = np.unique(pts, axis=0, return_counts=True)
    cand = kmeans_palette(u, n, n_acc + 2)
    support = np.bincount(np.argmin(((srgb_to_lab(pts)[:, None] - srgb_to_lab(cand)[None]) ** 2).sum(2), 1), minlength=len(cand))
    acc = cand[np.sort(np.argsort(-support)[:n_acc])]
    return base, acc


def load_palette():
    p = json.load(open(PALETTE_FILE, encoding="utf-8"))
    return np.array(p["base"], np.uint8), np.array(p["accents"], np.uint8), p.get("accent_rule", {"min_base_error": 12.0, "min_gain": 8.0})


def quantize(rgb, base, acc, rule):
    lab = srgb_to_lab(rgb.reshape(-1, 3))
    db = np.sqrt(((lab[:, None] - srgb_to_lab(base)[None]) ** 2).sum(2))
    da = np.sqrt(((lab[:, None] - srgb_to_lab(acc)[None]) ** 2).sum(2))
    use = (db.min(1) > rule["min_base_error"]) & (da.min(1) < db.min(1) - rule["min_gain"])
    return np.where(use[:, None], acc[da.argmin(1)], base[db.argmin(1)]).reshape(rgb.shape).astype(np.uint8)

# ----------------------------------------------------------------------------------------------
# 4. Cleanup of one key
# ----------------------------------------------------------------------------------------------

def cell_masks(img, bx, by):
    cells = snap(img, bx, by, 1, inset=True)
    bg, pockets = flood_from_edges(cells)
    lab, n = regions(pockets)
    dist = dist_to(bg)
    shallow = np.zeros_like(bg)
    deep = []
    for r in range(1, n + 1):
        c = lab == r
        if dist[c].min() <= POCKET_NEAR:
            shallow |= c
        else:
            deep.append(c)
    return dict(cells=cells, bg=bg, shallow=shallow, deep=deep)


def clean_key(name, img, bx, by, masks, palette, overrides):
    base, acc, rule = palette
    clear = masks["bg"] | masks["shallow"]
    forced = 0
    for d in masks["deep"]:
        ys, xs = np.where(d)
        x0, y0 = PAD_L + xs.min() * SUB, PAD_T + ys.min() * SUB
        x1, y1 = PAD_L + (xs.max() + 1) * SUB, PAD_T + (ys.max() + 1) * SUB
        for o in overrides.get("clear_pockets", []):
            if o.get("keys", "*") not in ("*", name) and name not in o.get("keys", []):
                continue
            a, b, c, e = o["rect"]
            if x0 >= a and y0 >= b and x1 <= c and y1 <= e:
                clear = clear | d
                forced += 1
    rgb = quantize(snap(img, bx, by, SUB), base, acc, rule)
    keep = np.kron(~clear, np.ones((SUB, SUB), bool))            # silhouette at the art's own cell level
    out = np.zeros((CANVAS, CANVAS, 4), np.uint8)
    out[PAD_T:PAD_T + GRID_CELLS * SUB, PAD_L:PAD_L + GRID_CELLS * SUB] = np.dstack([rgb, np.where(keep, 255, 0).astype(np.uint8)])
    return out, forced, len(masks["deep"]) - forced


def quality(masks):
    """Sanity checks that decide whether a key 'failed cleanup'."""
    fg = ~(masks["bg"] | masks["shallow"])
    ys, xs = np.where(fg)
    problems = []
    if not len(ys):
        return ["empty after background removal"]
    h = ys.max() - ys.min() + 1
    if not 110 <= h <= GRID_CELLS:
        problems.append(f"figure height {h} cells (expected 110-125)")
    if fg[0].any() and fg[:, 0].any() and fg[:, -1].any():
        problems.append("figure touches three image edges - background not removed")
    return problems

# ----------------------------------------------------------------------------------------------
# 5. Overlays (code-drawn on the art-pixel grid, palette colours only)
# ----------------------------------------------------------------------------------------------

def palette_colour(base, acc, rgb):
    pal = np.concatenate([base, acc]).astype(int)
    return tuple(int(v) for v in pal[np.argmin(np.abs(pal - np.array(rgb)).sum(1))])


def overlay_glyphs(base, acc):
    col = {"O": palette_colour(base, acc, (13, 8, 10)), "W": palette_colour(base, acc, (252, 249, 248)),
           "G": palette_colour(base, acc, (204, 148, 83)), "R": palette_colour(base, acc, (206, 89, 67)),
           "P": palette_colour(base, acc, (114, 55, 72)), "C": palette_colour(base, acc, (240, 121, 107))}
    g = dict(
        spark={1: [".W.", "WWW", ".W."], 2: ["..G..", "..W..", "GWWWG", "..W..", "..G.."],
               3: ["...G...", "...G...", "..GWG..", "GGWWWGG", "..GWG..", "...G...", "...G..."]},
        z={3: ["WWW", ".W.", "WWW"], 4: ["WWWW", "..W.", ".W..", "WWWW"], 5: ["WWWWW", "...W.", "..W..", ".W...", "WWWWW"]},
        anger=["..R.R..", ".RP.PR.", "RP...PR", ".......", "RP...PR", ".RP.PR.", "..R.R.."],
        heart={1: [".O.O.", "OCOCO", "OCCCO", ".OCO.", "..O.."],
               2: [".OO.OO.", "OCCOCCO", "OWCCCCO", "OCCCCRO", ".OCCRO.", "..ORO..", "...O..."]})
    return col, g


def outlined(rows):
    h, w = len(rows), len(rows[0])
    out = [["."] * (w + 2) for _ in range(h + 2)]
    for y in range(h):
        for x in range(w):
            if rows[y][x] != ".":
                out[y + 1][x + 1] = rows[y][x]
    for y in range(h + 2):
        for x in range(w + 2):
            if out[y][x] == "." and any(0 <= y + dy < h + 2 and 0 <= x + dx < w + 2 and out[y + dy][x + dx] not in (".", "O")
                                        for dy in (-1, 0, 1) for dx in (-1, 0, 1)):
                out[y][x] = "O"
    return ["".join(r) for r in out]


def stamp(art, rows, cx, cy, col):
    h, w = len(rows), len(rows[0])
    x0, y0 = cx - w // 2, cy - h // 2
    for y in range(h):
        for x in range(w):
            ch = rows[y][x]
            if ch != "." and 0 <= y0 + y < ART and 0 <= x0 + x < ART:
                art[y0 + y, x0 + x] = list(col[ch]) + [255]


def anger_pop(rows):
    out = [["."] * 9 for _ in range(9)]
    for y in range(7):
        for x in range(7):
            if rows[y][x] != ".":
                dy = -1 if y < 3 else (1 if y > 3 else 0)
                dx = -1 if x < 3 else (1 if x > 3 else 0)
                out[y + 1 + dy][x + 1 + dx] = rows[y][x]
    return ["".join(r) for r in out]


def overlay_frames(kind, n, base, acc):
    col, g = overlay_glyphs(base, acc)
    frames = [np.zeros((ART, ART, 4), np.uint8) for _ in range(n)]
    if kind == "sparkles":
        cycle = [0, 1, 2, 3, 2, 1, 0, 0]
        for cx, cy, ph in ((101, 12, 0), (113, 31, 3), (17, 22, 5)):
            for f in range(n):
                s = cycle[(f + ph) % len(cycle)]
                if s:
                    stamp(frames[f], g["spark"][s], cx, cy, col)
    elif kind == "zzz":
        path = [(99, 37, 3), (102, 33, 3), (105, 28, 4), (108, 23, 4), (111, 18, 5), (114, 13, 5)]
        for f in range(n):
            for k in range(2):
                x, y, s = path[(f - k * 3) % len(path)]
                stamp(frames[f], outlined(g["z"][s]), x, y, col)
    elif kind == "anger":
        for f in range(n):
            stamp(frames[f], anger_pop(g["anger"]) if f % 2 else g["anger"], 89, 13, col)
    elif kind == "hearts":
        paths = [[(101, 66 - 4 * i, 1 if i < 2 else 2) for i in range(12)], [(22, 70 - 4 * i, 1 if i < 2 else 2) for i in range(12)]]
        for f in range(n):
            for k, p in enumerate(paths):
                i = (f + k * 6) % 12
                if i < 10:
                    x, y, s = p[i]
                    stamp(frames[f], g["heart"][s], x, y, col)
    return [np.kron(a, np.ones((SUB, SUB, 1), np.uint8)) for a in frames]

# ----------------------------------------------------------------------------------------------
# 6. Alignment and composition
# ----------------------------------------------------------------------------------------------

def shift(rgba, dx, dy):
    out = np.zeros_like(rgba)
    h, w = rgba.shape[:2]
    ys, yd = (slice(0, h - dy), slice(dy, h)) if dy >= 0 else (slice(-dy, h), slice(0, h + dy))
    xs, xd = (slice(0, w - dx), slice(dx, w)) if dx >= 0 else (slice(-dx, w), slice(0, w + dx))
    out[yd, xd] = rgba[ys, xs]
    return out


def face_box(rgba):
    a = rgba[..., 3] > 0
    rgb = rgba[..., :3].astype(int)
    skin = a & (rgb[..., 0] > 110) & (rgb[..., 0] > rgb[..., 1] + 25) & (rgb[..., 1] > rgb[..., 2] + 8)
    rows = np.where(a.any(1))[0]
    top, h = rows.min(), rows.max() - rows.min()
    ys, xs = np.where(skin[:top + int(h * 0.45)])
    return max(xs.min() - 6, 0), max(ys.min() - 6, 0), xs.max() + 7, ys.max() + 7


def align_offset(rgba, ref, box, r_art=2):
    """Integer offset in whole art pixels that best matches the face region of the reference."""
    x0, y0, x1, y1 = box
    rl = srgb_to_lab(ref[y0:y1, x0:x1, :3])
    ra = ref[y0:y1, x0:x1, 3] > 0
    kl = srgb_to_lab(rgba[..., :3])
    ka = rgba[..., 3] > 0
    best = None
    for dy in range(-r_art * SUB, r_art * SUB + 1, SUB):
        for dx in range(-r_art * SUB, r_art * SUB + 1, SUB):
            k = kl[y0 - dy:y1 - dy, x0 - dx:x1 - dx]
            kk = ka[y0 - dy:y1 - dy, x0 - dx:x1 - dx]
            both = ra & kk
            cost = (np.sqrt(((k - rl) ** 2).sum(2))[both].mean() if both.any() else 1e9) + 40.0 * (ra ^ kk).mean()
            if best is None or cost < best[0]:
                best = (cost, dx, dy)
    return best


def wave_hand_frame(sprites):
    """wave2 with its whole hand moved 1 art px further out; neutral is the plate behind the hand."""
    w2, plate = sprites[WAVE_HAND["base"]], sprites[WAVE_HAND["plate"]]
    x0, y0, x1, y1 = (v * SUB for v in WAVE_HAND["box_art"])
    differs = ((w2[..., 3] > 0) != (plate[..., 3] > 0)) | (np.abs(w2[..., :3].astype(int) - plate[..., :3].astype(int)).sum(2) > 40)
    box = np.zeros(differs.shape, bool)
    box[y0:y1, x0:x1] = True
    lab, n = regions(differs & box & (w2[..., 3] > 0))
    if not n:
        return w2
    hand = lab == max(range(1, n + 1), key=lambda i: (lab == i).sum())
    grown = hand.copy()
    for dy in range(-SUB, SUB + 1):
        for dx in range(-SUB, SUB + 1):
            grown |= np.roll(np.roll(hand, dy, 0), dx, 1)
    grown &= box & (w2[..., 3] > 0)
    out = w2.copy()
    out[grown] = plate[grown]
    ys, xs = np.where(grown)
    dx, dy = (v * SUB for v in WAVE_HAND["shift_art"])
    out[ys + dy, xs + dx] = w2[ys, xs]
    return out


def compose(sprites, palette):
    base, acc, _ = palette
    clips, skipped = {}, {}
    if "wave2" in sprites and "neutral" in sprites:
        sprites = dict(sprites, **{"wave2+": wave_hand_frame(sprites)})
    for name, c in CLIPS.items():
        need = sorted({k for k, _ in c.frames})
        missing = [k for k in need if k not in sprites]
        if missing:
            skipped[name] = missing
            continue
        n = len(c.frames)
        ovs = overlay_frames(c.overlay, n, base, acc) if c.overlay else [None] * n
        frames = []
        for (key, dy), ov in zip(c.frames, ovs):
            f = shift(sprites[key], 0, dy * SUB) if dy else sprites[key]
            if ov is not None:
                f = f.copy()
                m = ov[..., 3] > 0
                f[m] = ov[m]
            frames.append(f)
        clips[name] = frames
    return clips, skipped

# ----------------------------------------------------------------------------------------------
# 7. Output
# ----------------------------------------------------------------------------------------------

def to_indexed(rgba, colours):
    """RGBA with binary alpha -> palette image (index 0 transparent)."""
    idx = np.zeros(rgba.shape[:2], np.uint8)
    op = rgba[..., 3] > 0
    lut = {c: i + 1 for i, c in enumerate(colours)}
    flat = rgba[..., :3][op]
    idx[op] = [lut[tuple(int(v) for v in p)] for p in flat]
    im = Image.fromarray(idx, "P")
    pal = [0, 0, 0] + [v for c in colours for v in c]
    im.putpalette(pal + [0] * (768 - len(pal)))
    im.info["transparency"] = 0
    return im


def all_colours(arrays):
    cols = set()
    for a in arrays:
        cols.update(map(tuple, np.unique(a[a[..., 3] > 0][:, :3], axis=0).tolist()))
    return sorted(cols)


def export_clips(clips, colours, record):
    os.makedirs(CHAR_DIR, exist_ok=True)
    written = []
    for name in set(record.get("clips", [])) | set(clips):        # clear frames of clips we (used to) own
        d = os.path.join(CHAR_DIR, name)
        if os.path.isdir(d):
            for f in os.listdir(d):
                if f.startswith("frame_") and f.endswith(".png"):
                    os.remove(os.path.join(d, f))
    for name, frames in clips.items():
        d = os.path.join(CHAR_DIR, name)
        os.makedirs(d, exist_ok=True)
        for i, f in enumerate(frames):
            p = os.path.join(d, "frame_%03d.png" % i)
            to_indexed(f, colours).save(p, transparency=0, optimize=True)
            written.append(p)
    record["clips"] = sorted(clips)
    return written


def update_manifests(clips, sprites):
    neutral = sprites["neutral"]
    fx0, fy0, fx1, fy1 = face_box(neutral)
    cx = (fx0 + fx1) // 2
    top = int(np.where(neutral[:, cx, 3] > 0)[0].min())
    moods = {}
    for name, c in CLIPS.items():
        if name not in clips or c.mood != name:
            continue
        entry = {"fps": c.fps, "loop": c.loop, "frames": len(clips[name])}
        if name in VARIANTS:
            entry["variants"] = [v for v in VARIANTS[name] if v in clips]
        moods[name] = entry
    changed = []
    for pack in sorted(os.listdir(PACKS_DIR)):
        mpath = os.path.join(PACKS_DIR, pack, "manifest.json")
        if not os.path.isfile(mpath):
            continue
        m = json.load(open(mpath, encoding="utf-8"))
        a = m.setdefault("assets", {})
        a["character_dir"] = a.get("character_dir", "../../assets/characters/sakshi")
        a["frame_pattern"] = FRAME_PATTERN
        a["size"] = [CANVAS, CANVAS]
        a["scale"] = DISPLAY_SCALE
        a["anchor"] = "bottom"
        a["bubble_target"] = [int(cx), int(top + 4 * SUB)]
        a["fallback"] = "procedural-placeholder"
        a["moods"] = moods
        write_json(mpath, m)
        changed.append(os.path.relpath(mpath, ROOT))
    return changed, moods


def save_gif(frames, path, ms, colours):
    ims = [to_indexed(f, colours) for f in frames]
    ims[0].save(path, save_all=True, append_images=ims[1:], duration=ms, loop=0, disposal=2, transparency=0, optimize=False)


def previews(clips, sprites, offsets, report, colours):
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    for name, frames in clips.items():
        save_gif(frames, os.path.join(PREVIEW_DIR, name + ".gif"), int(1000 / CLIPS[name].fps), colours)
    # contact sheet: every frame of every clip at 1 art px = 1 px (128 x 128), one row per clip
    th = ART
    width = 110 + max(len(f) for f in clips.values()) * (th + 4)
    sheet = Image.new("RGBA", (width, 16 + len(clips) * (th + 18)), (35, 35, 43, 255))
    d = ImageDraw.Draw(sheet)
    for r, (name, frames) in enumerate(clips.items()):
        y = 16 + r * (th + 18)
        c = CLIPS[name]
        d.text((6, y + th // 2 - 12), name, fill="white")
        d.text((6, y + th // 2 + 2), f"{len(frames)} @ {c.fps} fps{'' if c.loop else ' once'}", fill=(170, 166, 182))
        for i, f in enumerate(frames):
            small = Image.fromarray(f[::SUB, ::SUB].copy(), "RGBA")      # one sample per art pixel
            sheet.alpha_composite(small, (110 + i * (th + 4), y))
    sheet.save(os.path.join(PREVIEW_DIR, "contact_sheet.png"))
    rows = "".join(f"<tr><td>{k}</td><td>{v[0] // SUB:+d}</td><td>{v[1] // SUB:+d}</td></tr>" for k, v in offsets.items())
    figs = "".join(f'<figure><img src="{n}.gif" width="{CANVAS * DISPLAY_SCALE}" height="{CANVAS * DISPLAY_SCALE}">'
                   f'<figcaption>{n} - {len(clips[n])} frames @ {CLIPS[n].fps} fps{"" if CLIPS[n].loop else ", once"}</figcaption></figure>'
                   for n in clips)
    html = f"""<!doctype html><html><head><meta charset="utf-8"><title>Sakshi sprite previews</title><style>
body{{background:#23232b;color:#e8e6ef;font:15px/1.5 system-ui,sans-serif;max-width:1600px;margin:0 auto;padding:16px 24px 64px}}
img{{image-rendering:pixelated;display:block}} figure{{margin:0}} figcaption{{color:#a9a6b6;font-size:13px}}
.row{{display:flex;flex-wrap:wrap;gap:24px;align-items:flex-end}} td,th{{padding:2px 10px;border-bottom:1px solid #444}}
pre{{background:#2e2e38;padding:8px 12px}}</style></head><body>
<h1>Sakshi sprite previews</h1><p>True size (display scale {DISPLAY_SCALE}). Generated by <code>tools/sprite_pipeline.py</code>.</p>
<div class="row">{figs}</div><h2>Contact sheet</h2><img src="contact_sheet.png" style="max-width:100%;height:auto">
<h2>Alignment to neutral (art pixels)</h2><table><tr><th>key</th><th>dx</th><th>dy</th></tr>{rows}</table>
<h2>Run report</h2><pre>{report}</pre></body></html>"""
    with open(os.path.join(PREVIEW_DIR, "index.html"), "w", encoding="utf-8") as f:
        f.write(html)


def write_gpl(base, acc):
    lines = ["GIMP Palette", "Name: sakshi", "Columns: 8", "#"]
    lines += ["%3d %3d %3d\tbase %d" % (*c, i) for i, c in enumerate(base)]
    lines += ["%3d %3d %3d\taccent %d" % (*c, i) for i, c in enumerate(acc)]
    with open(os.path.join(CLEAN_DIR, "sakshi.gpl"), "w") as f:
        f.write("\n".join(lines) + "\n")

# ----------------------------------------------------------------------------------------------
# main
# ----------------------------------------------------------------------------------------------

def may_write_clean(name, key_path, clean_path, record, args):
    """Protect hand edits: True if art/clean/<name>.png may be (re)written."""
    if not os.path.exists(clean_path):
        return True
    if name in args.overwrite_clean:
        return True
    ours = record.get("clean", {}).get(name, {}).get("sha") == sha(clean_path)
    if ours:
        return True                                         # still exactly what we wrote last time
    if os.path.getmtime(clean_path) <= os.path.getmtime(key_path):
        return True                                         # older than its key: the key was updated
    if sys.stdin.isatty() and not args.no_input:
        ans = input(f"art/clean/{name}.png was edited by hand and is newer than its key. Overwrite it? [y/N] ")
        return ans.strip().lower() in ("y", "yes")
    return False


@contextmanager
def sub_cells(sub, char_dir):
    """Temporarily run the size-dependent helpers (snap, overlays, alignment, export) at `sub`."""
    g = globals()
    saved = {k: g[k] for k in ("SUB", "CANVAS", "PAD_L", "PAD_T", "CHAR_DIR")}
    g.update(SUB=sub, CANVAS=ART * sub, PAD_L=(ART * sub - GRID_CELLS * sub) // 2,
             PAD_T=ART * sub - GRID_CELLS * sub, CHAR_DIR=char_dir)
    try:
        yield
    finally:
        g.update(saved)


def build_docked(use, ref, images, masks, bx, by, palette, overrides, offsets, colours, record):
    """The smaller docked set: every key re-snapped at DOCKED_SUB straight from art/keys (in memory;
    art/clean stays the 384 px hand-editable source), aligned with the same whole-art-pixel offsets
    as the 384 set, then composed and exported exactly like it."""
    big_sub = SUB
    with sub_cells(DOCKED_SUB, DOCKED_DIR):
        sprites = {}
        for k in use:
            rgba, _, _ = clean_key(k, images[k], bx, by, masks[k], palette, overrides)
            dx, dy = offsets.get(k, (0, 0))
            sprites[k] = shift(rgba, dx // big_sub * SUB, dy // big_sub * SUB) if (dx or dy) else rgba
        if ref == "neutral_alt":
            sprites["neutral"] = sprites["neutral_alt"]
        clips, _ = compose(sprites, palette)
        extra = [c for c in all_colours([f for fr in clips.values() for f in fr]) if c not in colours]
        written = export_clips(clips, colours + extra, record.setdefault("docked", {}))
        neutral = sprites["neutral"]
        fx0, fy0, fx1, fy1 = face_box(neutral)
        cx = (fx0 + fx1) // 2
        top = int(np.where(neutral[:, cx, 3] > 0)[0].min())
        docked = {"character_dir": "../../" + os.path.relpath(DOCKED_DIR, ROOT), "size": [CANVAS, CANVAS],
                  "scale": DISPLAY_SCALE, "bubble_target": [int(cx), int(top + 4 * SUB)]}
    for pack in sorted(os.listdir(PACKS_DIR)):
        mpath = os.path.join(PACKS_DIR, pack, "manifest.json")
        if os.path.isfile(mpath):
            m = json.load(open(mpath, encoding="utf-8"))
            m.setdefault("assets", {})["docked"] = docked
            write_json(mpath, m)
    return clips, written, docked


def main():
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n")[0])
    ap.add_argument("--overwrite-clean", nargs="*", default=[], metavar="KEY",
                    help="regenerate these art/clean files even if they were edited by hand")
    ap.add_argument("--rebuild-palette", action="store_true", help="recompute tools/sprite_palette.json from the keys")
    ap.add_argument("--no-input", action="store_true", help="never prompt (keep hand-edited clean files)")
    ap.add_argument("--no-preview", action="store_true", help="skip art/preview")
    args = ap.parse_args()
    t0 = time.time()
    lines = []

    def rep(s=""):
        lines.append(s)
        log(s)

    meta = json.load(open(os.path.join(KEYS_DIR, "keys.json"), encoding="utf-8"))
    listed = [e["file"] for e in meta["keys"] if not e["file"].startswith("rejected/")]
    keys = {os.path.splitext(f)[0]: os.path.join(KEYS_DIR, f) for f in listed if os.path.isfile(os.path.join(KEYS_DIR, f))}
    missing = [f for f in listed if not os.path.isfile(os.path.join(KEYS_DIR, f))]
    if "neutral" not in keys:
        sys.exit("art/keys/neutral.png is required")
    os.makedirs(CLEAN_DIR, exist_ok=True)
    rec_path = os.path.join(CLEAN_DIR, ".pipeline.json")
    record = json.load(open(rec_path)) if os.path.exists(rec_path) else {}

    # 1. grid from the reference (neutral; neutral_alt only if neutral fails cleanup)
    ref = "neutral"
    img = load_rgb(keys[ref])
    bx, by = detect_grid(img)
    masks = {ref: cell_masks(img, bx, by)}
    problems = quality(masks[ref])
    if problems and "neutral_alt" in keys:
        rep(f"!! neutral.png failed cleanup ({'; '.join(problems)}) - using neutral_alt.png as the reference")
        ref = "neutral_alt"
        img = load_rgb(keys[ref])
        bx, by = detect_grid(img)
        masks = {ref: cell_masks(img, bx, by)}
    elif problems:
        sys.exit("neutral.png failed cleanup: " + "; ".join(problems))
    rep(f"grid: {len(bx) - 1} x {len(by) - 1} cells from {ref}.png, cell sizes {np.diff(bx).min()}-{np.diff(bx).max()} px")

    use = [k for k in keys if k not in ("neutral_alt",) or ref == "neutral_alt"]
    images = {ref: img}
    for k in use:
        if k not in masks:
            images[k] = load_rgb(keys[k])
            masks[k] = cell_masks(images[k], bx, by)
            for p in quality(masks[k]):
                rep(f"!! {k}: {p}")

    if args.rebuild_palette or not os.path.exists(PALETTE_FILE):
        cbk = dict(masks)
        if ref != "neutral":
            cbk["neutral"] = masks[ref]
        b, a = build_palette(cbk)
        write_palette_file(b, a, {"min_base_error": 12.0, "min_gain": 8.0})
        rep("palette rebuilt -> tools/sprite_palette.json")
    palette = load_palette()
    base, acc, _ = palette
    overrides = json.load(open(os.path.join(TOOLS_DIR, "sprite_overrides.json"), encoding="utf-8"))

    # 2. cleanup -> art/clean (hand edits protected), then read back what is on disk
    sprites, kept = {}, []
    record.setdefault("clean", {})
    for k in use:
        cpath = os.path.join(CLEAN_DIR, k + ".png")
        if may_write_clean(k, keys[k], cpath, record, args):
            rgba, forced, deep_kept = clean_key(k, images[k], bx, by, masks[k], palette, overrides)
            Image.fromarray(rgba, "RGBA").save(cpath)
            record["clean"][k] = {"sha": sha(cpath), "key_sha": sha(keys[k])}
            note = f", override cleared {forced}" if forced else ""
            rep(f"clean  {k:11s} -> art/clean/{k}.png  (deep light pockets kept {deep_kept}{note})")
        else:
            kept.append(k)
            rep(f"KEPT   {k:11s} art/clean/{k}.png is a hand edit newer than its key - not overwritten")
        sprites[k] = np.asarray(Image.open(cpath).convert("RGBA")).copy()
        sprites[k][..., 3] = np.where(sprites[k][..., 3] >= 128, 255, 0)
    if ref == "neutral_alt":
        sprites["neutral"] = sprites["neutral_alt"]
    write_gpl(base, acc)
    write_json(rec_path, record)

    # 3. alignment (whole art pixels; the keys line up with neutral, so expect zeros)
    box = face_box(sprites["neutral"])
    offsets = {}
    for k in sprites:
        cost, dx, dy = align_offset(sprites[k], sprites["neutral"], box)
        offsets[k] = (dx, dy)
        if dx or dy:
            sprites[k] = shift(sprites[k], dx, dy)
    rep("alignment to neutral (art px): " + ", ".join(f"{k} {dx // SUB:+d},{dy // SUB:+d}" for k, (dx, dy) in offsets.items()))

    # 4. clips -> assets, manifests
    clips, skipped = compose(sprites, palette)
    for name, why in skipped.items():
        rep(f"skip   clip {name}: missing key(s) {', '.join(why)} - the app uses its placeholder")
    colours = [tuple(int(v) for v in c) for c in np.concatenate([base, acc])]
    extra = [c for c in all_colours([f for fr in clips.values() for f in fr]) if c not in colours]
    if extra:
        rep(f"note   {len(extra)} colour(s) outside the shared palette (hand edits?) kept as-is")
        colours += extra
    written = export_clips(clips, colours, record)
    write_json(rec_path, record)
    changed, moods = update_manifests(clips, sprites)
    rep(f"export {len(clips)} clips, {len(written)} frames -> {os.path.relpath(CHAR_DIR, ROOT)}/<clip>/frame_%03d.png")
    for name, c in moods.items():
        rep(f"       {name:8s} {c['frames']:2d} frames @ {c['fps']} fps{'' if c['loop'] else ', once'}"
            + (f", variants {c['variants']}" if c.get("variants") else ""))
    rep("manifests: " + ", ".join(changed))
    dclips, dwritten, docked = build_docked(use, ref, images, masks, bx, by, palette, overrides, offsets, colours, record)
    write_json(rec_path, record)
    rep(f"docked {len(dclips)} clips, {len(dwritten)} frames -> {os.path.relpath(DOCKED_DIR, ROOT)}/ "
        f"({docked['size'][0]} px, re-snapped from the keys)")
    if kept:
        rep("note   the docked set comes from art/keys, so hand edits in art/clean are not in it")
    unused = sorted(set(sprites) - {k for c in CLIPS.values() for k, _ in c.frames} - {"wave2", "neutral_alt"})
    if unused:
        rep(f"unused keys (cleaned, not in any clip): {', '.join(unused)}")
    if missing:
        rep(f"listed in keys.json but not present: {', '.join(missing)}")
    if kept:
        rep(f"hand-edited clean files used as-is: {', '.join(kept)}")

    # 5. previews
    if not args.no_preview:
        previews(clips, sprites, offsets, "\n".join(lines), colours)
        rep(f"previews -> art/preview/ ({len(clips)} GIFs, contact_sheet.png, index.html)")
    rep(f"done in {time.time() - t0:.1f} s")


if __name__ == "__main__":
    main()
