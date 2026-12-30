"""Bake CC0 leaf scans into opaque glTF materials for the actual blade meshes."""
from functools import cache
from io import BytesIO
from zipfile import ZipFile

import numpy as np
from PIL import Image

from bark import fetch


# Scan, output width/height and midrib landmarks in source pixels, from base to tip.
# Restrict the sampled width to the selected blade, excluding other atlas islands.
scans = {
    "oak": ("LeafSet016", 256, 512,
            [(178, 437, 20), (172, 362, 42), (161, 255, 79), (157, 156, 75), (158, 52, 30)]),
    "birch": ("Leaf001", 256, 512,
              [(253, 799, 82), (264, 591, 169), (241, 339, 110), (249, 220, 43), (269, 128, 4)]),
    "hazel": ("LeafSet024", 256, 256,
              [(164, 641, 37), (177, 537, 108), (173, 456, 83), (178, 372, 9)]),
    "willow": ("LeafSet022", 128, 512,
               [(508, 421, 7), (510, 296, 53), (513, 172, 78), (514, 61, 14)]),
    "broom": ("LeafSet018", 128, 256,
              [(505, 427, 12), (502, 246, 109), (496, 134, 66), (495, 53, 8)]),
    "sage": ("LeafSet014", 128, 256,
             [(170, 435, 31), (169, 293, 83), (170, 169, 48), (172, 78, 6)]),
    "spruce": ("fir_sapling_medium_twigs", 64, 256,
               [(528, 1980, 5), (526, 1890, 7), (526, 1800, 7), (528, 1720, 7), (529, 1672, 4)]),
    "pine": ("pine_sapling_medium_twig", 64, 256,
             [(1770, 1150, 2), (1777, 1230, 3), (1780, 1290, 3), (1781, 1430, 3),
              (1784, 1510, 3), (1788, 1570, 2)]),
    "juniper": ("fir_sapling_medium_twigs", 64, 128,
                [(528, 1960, 5), (526, 1890, 7), (526, 1800, 8), (528, 1720, 6), (529, 1672, 4)]),
    "reed": ("grass_medium_02", 64, 512,
             [(759, 1464, 15), (773, 1260, 22), (791, 1050, 18), (806, 840, 14),
              (823, 650, 6), (823, 560, 2)]),
    "petal": ("flower_empodium", 128, 256,
              [(1361, 1232, 15), (1362, 1168, 16), (1357, 1140, 24), (1352, 1100, 41),
               (1351, 1078, 34), (1351, 1068, 20)]),
    "fern": ("fern_02", 64, 128,
             [(365, 724, 7), (345, 724, 8), (322, 722, 6), (295, 722, 2)]),
}

# Linear diffuse reflectance. Existing per-blade colours modulate these maps.
albedo = {
    "oak": (.18, .32, .06), "birch": (.219, .393, .082), "hazel": (.165, .344, .058),
    "willow": (.226, .378, .127), "broom": (.208, .313, .064), "sage": (.41, .49, .34),
    "spruce": (.076, .191, .108), "pine": (.122, .254, .11), "juniper": (.076, .235, .158),
    "fern": (.145, .416, .079), "reed": (.256, .369, .101), "petal": (.95, .66, .055),
}


def sample_scan(kind):
    name, width, height, marks = scans[kind]
    if name.startswith("Leaf"):
        prefix = name + "_1K-JPG"
        file = fetch(prefix + ".zip", f"https://ambientcg.com/get?file={prefix}.zip")
        with ZipFile(file) as z:
            maps = [Image.open(BytesIO(z.read(f"{prefix}_{part}.jpg")))
                    for part in ("Color", "NormalGL", "Roughness", "Opacity")]
    else:
        asset = name.removesuffix("_twigs").removesuffix("_twig")
        base = f"https://dl.polyhaven.org/file/ph-assets/Models/jpg/2k/{asset}/"
        files = [f"{name}_{part}_2k.jpg" for part in ("diff", "nor_gl", "rough", "alpha")]
        maps = [Image.open(fetch(f, base + f)) for f in files]

    # Project along the measured midrib. Extend the last valid texels past each
    # edge to keep background pixels out of the mip chain and the ray shadows solid.
    x, y, radius = np.array(marks, float).T
    length = np.r_[0., np.cumsum(np.hypot(np.diff(x), np.diff(y)))]
    row = np.linspace(length[-1], 0, height)
    cx, cy, r = (np.interp(row, length, a)[:, None] for a in (x, y, radius))
    dx, dy = (x[-1] - x[0], y[-1] - y[0]) / np.hypot(x[-1] - x[0], y[-1] - y[0])
    lateral = np.linspace(-1, 1, width)[None, :] * radius.max()
    offset = np.clip(lateral, -r, r)
    sx, sy = cx - dy * offset, cy + dx * offset
    ix, iy = sx.astype(int), sy.astype(int)
    fx, fy = (sx - ix)[..., None], (sy - iy)[..., None]
    mask = np.asarray(maps[3].convert("L"))[iy, ix] > 160
    # A few small holes and ragged tips occur on botanical scans.
    cols = np.arange(width)
    nearest = np.maximum.accumulate(np.where(mask, cols, -width), axis=1)
    right = np.minimum.accumulate(np.where(mask, cols, width * 2)[:, ::-1], axis=1)[:, ::-1]
    lookup = np.where(cols - nearest < right - cols, nearest, right)
    lookup = np.where(mask.any(axis=1)[:, None], lookup, width // 2)

    def sample(image):
        pixels = np.asarray(image.convert("RGB"))
        top = pixels[iy, ix] * (1 - fx) + pixels[iy, ix + 1] * fx
        bottom = pixels[iy + 1, ix] * (1 - fx) + pixels[iy + 1, ix + 1] * fx
        return (top * (1 - fy) + bottom * fy)[np.arange(height)[:, None], lookup] / 255.

    # Match the existing biome palette while retaining photographed veins and flecks.
    color = sample(maps[0]) ** 2.2
    mean = color[:, width // 4:3 * width // 4].mean(axis=(0, 1))
    color = (color / np.maximum(.002, mean)) ** 1.32 * albedo[kind]
    diffuse = np.clip(color, 0., 1.) ** (1 / 2.2)
    # Rotate the OpenGL tangent-space normal with the strip, including reversed needles.
    nx, ny, nz = np.moveaxis(sample(maps[1]) * 2 - 1, 2, 0)
    normal = .5 + .5 * np.stack((-dy * nx - dx * ny, dx * nx - dy * ny, nz), axis=2)
    rough = sample(maps[2])[:, :, 0]
    orm = np.stack((np.ones_like(rough), np.clip(rough, .36, .93), np.zeros_like(rough)), axis=2)
    return diffuse, normal, orm


def swatch_uv(kind, level):
    # Centre of the first 8x8 JPEG block, also after LOD reduction.
    _, w, h, _ = scans[kind]
    return (4 << level) / (w * (2 if kind == "broom" else 1)), (4 << level) / h


@cache
def leaf_maps(kind, level=0):
    maps = sample_scan(kind)
    if kind == "broom":
        maps = [np.concatenate(pair, axis=1) for pair in zip(maps, sample_scan("petal"))]
    result = []
    for channel, neutral in zip(maps, ((1, 1, 1), (.5, .5, 1), (1, .73, 0))):
        # A neutral swatch for stems lets each plant retain a single foliage draw.
        image = Image.fromarray(np.rint(channel * 255).astype(np.uint8))
        if level:
            image = image.resize((max(32, image.width // 2), image.height // 2), Image.Resampling.LANCZOS)
        image.paste(tuple(round(v * 255) for v in neutral), (0, 0, 8, 8))
        data = BytesIO()
        image.save(data, "JPEG", quality=94, subsampling=0)
        result.append(data.getvalue())
    return result
