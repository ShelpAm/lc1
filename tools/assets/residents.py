"""Build LC1's resident heads, hands and shared PBR atlas from cached source assets.

uv run --python 3.12 --with numpy --with pillow --with meshoptimizer==0.2.30a0 tools/assets/residents.py <cache>
"""

import argparse
import io
import json
import struct
import urllib.request
from pathlib import Path

import meshoptimizer as mo
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/characters"
# Microsoft Rocketbox, MIT. Keep licenses/Rocketbox-MIT.txt with the exported assets.
BASE = (
    "https://huggingface.co/datasets/rxr1/rocketbox-avatars-glb/resolve/"
    "f194aa2dcc699987ca8affb170d0638113ddf873/objects"
)
# The order is shared with the resident appearance selection on the server.
FACES = [f"male-adult-{i:02}" for i in (1, 8, 10, 5, 14, 3)] + [
    f"female-adult-{i:02}" for i in (7, 1, 3, 5, 11, 14)
]
TILE_SIZES = (768, 512, 256)


def fetch(path, url):
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        request = urllib.request.Request(url, headers={"User-Agent": "lc1-model-baker/1.0"})
        with urllib.request.urlopen(request, timeout=120) as response:
            path.write_bytes(response.read())
    return path


def glb(path):
    """Read the quantized meshopt streams used by Rocketbox and embedded GLB images."""
    data = path.read_bytes()
    (size,) = struct.unpack_from("<I", data, 12)
    doc = json.loads(data[20 : 20 + size])
    chunk = data[28 + size :]

    def raw(view):
        offset = view.get("byteOffset", 0)
        return chunk[offset : offset + view["byteLength"]]

    def read(index):
        a = doc["accessors"][index]
        view = doc["bufferViews"][a["bufferView"]]
        e = view["extensions"]["EXT_meshopt_compression"]
        stride = e["byteStride"]
        start = a.get("byteOffset", 0) // stride
        if e["mode"] == "TRIANGLES":
            values = mo.decode_index_buffer(e["count"], 4, raw(e))
        else:
            values = mo.decode_vertex_buffer(
                e["count"], stride, raw(e), dtype=np.dtype(("u1", stride))
            )
            if e.get("filter") == "OCTAHEDRAL":
                values = mo.decode_filter_oct(values, e["count"], stride)
            values = values.view(
                {5126: "f", 5122: "h", 5121: "B", 5123: "H", 5120: "b"}[a["componentType"]]
            )
        return values[start : start + a["count"]]

    def image(index):
        return Image.open(io.BytesIO(raw(doc["bufferViews"][doc["images"][index]["bufferView"]])))

    return doc, read, image


def hands(doc, get, img):
    """From male-adult-01, return two right-handed templates, base color and normal."""
    body = next(
        p
        for p in doc["meshes"][0]["primitives"]
        if "_body" in doc["materials"][p["material"]]["name"]
    )
    a = body["attributes"]
    skin = doc["skins"][0]
    names = [doc["nodes"][i]["name"] for i in skin["joints"]]
    hand = names.index("Bip01 R Hand")
    joints = get(a["JOINTS_0"])
    right = [
        i for i, name in enumerate(names) if name.startswith(("Bip01 R Hand", "Bip01 R Finger"))
    ]
    tri = get(body["indices"]).reshape(-1, 3)
    used, indices = np.unique(tri[np.isin(joints[:, 0], right)[tri].all(1)], return_inverse=True)
    indices = indices.reshape(-1, 3)
    joints = joints[used]
    weights = get(a["WEIGHTS_0"])[used].astype(float)
    weights /= weights.sum(1, keepdims=True)
    uv = get(a["TEXCOORD_0"])[used, :2] / 65535.0
    # Crop both channels identically, retaining the atlas gutter around the nails.
    images = [
        img(next(i for i, entry in enumerate(doc["images"]) if tag in entry["name"]))
        for tag in ("body_color", "body_normal")
    ]
    low = np.floor(uv.min(0) * images[0].size) - 6
    high = np.ceil(uv.max(0) * images[0].size) + 6
    uv = (uv * images[0].size - low) / (high - low)
    color, normal_map = [im.crop((*low, *high)) for im in images]

    # Wrist to knuckles points down, index to little finger points back.
    bind = get(skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
    scale = np.linalg.norm(bind[0, :3, 0]) * 0.01
    pos = np.linalg.inv(bind)[:, :3, 3] * scale
    knuckles = pos[[names.index(f"Bip01 R Finger{i}") for i in range(1, 5)]]
    up = pos[hand] - knuckles.mean(0)
    up /= np.linalg.norm(up)
    back = np.cross(up, knuckles[-1] - knuckles[0])
    back /= np.linalg.norm(back)
    basis = np.stack((back, up, np.cross(back, up)), axis=1)
    vertices = (get(a["POSITION"])[used, :3] * (scale / 32767) - pos[hand]) @ basis
    x, y, z = vertices.T
    t = -y
    wrist = vertices + [0, -0.541, -0.012]
    relaxed = wrist + np.maximum(t - 0.10, 0)[:, None] ** 2 * [-3.5, 2.3, 0]

    # In shaft space the fingers curl around -Z. Compensate the authored bend
    # with a radial profile; the little finger reaches its tip earlier.
    def influence(digit):
        bones = [names.index(f"Bip01 R Finger{digit}{suffix}") for suffix in ("", "1", "2")]
        return (weights * np.isin(joints, bones)).sum(1)

    pinky = influence(4)
    depth = np.interp(t, [0.04, 0.075, 0.095, 0.130, 0.175], [0.045, 0.034, 0.029, 0.033, 0.050])
    depth += pinky * np.clip(t - 0.084, 0, 0.05) * 0.335
    angle = np.maximum(0, t - 0.058) * (30 + pinky * 5)
    # The shovel shaft has a 19 mm radius. Preserve the thickness of the
    # fingers and the shape of the opening when widening the reference grip.
    shaft = 0.019
    radius = np.maximum(0.0155, depth + x)
    grip = np.column_stack(
        (
            radius * np.cos(angle) - (1 - np.clip(t / 0.058, 0, 1)) ** 2 * 0.045,
            np.maximum(0.058 - t, 0) - radius * np.sin(angle),
            z,
        )
    )
    thumb = np.column_stack((x + 0.1 * t, 0.058 - 0.82 * t, z + 0.59 * np.maximum(t - 0.03, 0)))
    thumb_weight = influence(0)
    grip += (thumb - grip) * thumb_weight[:, None]
    grip[:, 1] += 0.03 * thumb_weight * (1 - thumb_weight)
    grip[:, 2] -= 0.038 - 0.021 * np.clip(t / 0.078, 0, 1)
    grip[:, :2] *= np.maximum(1, 0.0153 / np.linalg.norm(grip[:, :2], axis=1, keepdims=True))

    # Push the webs between fingers clear of the handle. Move shared UV seam vertices together.
    _, weld = np.unique(vertices, axis=0, return_inverse=True)
    weld = weld.ravel()
    first, last = indices.ravel(), indices[:, [1, 2, 0]].ravel()
    for _ in range(2):
        p = grip[first, :2]
        e = grip[last, :2] - p
        fraction = np.clip(-(p * e).sum(1) / (e * e).sum(1), 0, 1)
        q = p + fraction[:, None] * e
        offset = q * np.maximum(0, 0.0155 / np.linalg.norm(q, axis=1, keepdims=True) - 1)
        shift = np.zeros_like(grip[:, :2])
        np.add.at(shift, weld[first], offset)
        grip[:, :2] += shift[weld] * 0.6
    grip[:, :2] *= 1 + (shaft - 0.015) / np.linalg.norm(grip[:, :2], axis=1, keepdims=True)
    # Align -Z with RightHandGrip's pitch(-1.15) * +Y and tuck the wrist into the cuff.
    c, s = np.sin(1.15), np.cos(1.15)
    grip = grip @ [[1, 0, 0], [0, c, s], [0, -s, c]] + [0, -0.61, 0]
    grip += (wrist - grip) * np.clip(1 - t / 0.042, 0, 1)[:, None]

    # Area-weighted normals across the UV seams of each baked pose.
    def mesh(v):
        # Taper the cut end of the wrist inside the cuff, including the base of the thumb.
        center = np.array([0, -0.012])
        section = v[:, [0, 2]] - center
        inside = np.clip((v[:, 1:2] + 0.594) / 0.034, 0, 1)
        v[:, [0, 2]] -= section * 0.25 * inside
        a, b, c = v[indices].transpose(1, 0, 2)
        n = np.zeros_like(v)
        np.add.at(n, weld[indices.ravel()], np.repeat(np.cross(b - a, c - a), 3, axis=0))
        n = n[weld]
        return v, n / np.linalg.norm(n, axis=1, keepdims=True), uv, indices

    return mesh(relaxed), mesh(grip), color, normal_map


def save(p, *meshes):
    data = bytearray()
    views, accessors = [], []
    primitives = []
    for vertices, normal, uv, indices in meshes:
        start = len(accessors)
        for i, (a, kind) in enumerate(
            [(vertices, "VEC3"), (normal, "VEC3"), (uv, "VEC2"), (indices.ravel(), "SCALAR")]
        ):
            a = np.ascontiguousarray(a, dtype="<f4" if i != 3 else "<u2")
            views.append({"buffer": 0, "byteOffset": len(data), "byteLength": a.nbytes})
            data += a.tobytes()
            data += b"\0" * (-len(data) % 4)
            accessors.append(
                {
                    "bufferView": start + i,
                    "componentType": 5126 if i != 3 else 5123,
                    "count": len(a),
                    "type": kind,
                }
            )
            if i == 0:
                accessors[start].update(min=a.min(axis=0).tolist(), max=a.max(axis=0).tolist())
        primitives.append(
            {
                "attributes": {"POSITION": start, "NORMAL": start + 1, "TEXCOORD_0": start + 2},
                "indices": start + 3,
            }
        )
    doc = {
        "asset": {"version": "2.0", "copyright": "Copyright (c) 2020 Microsoft. MIT License."},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Portrait" if len(meshes) == 1 else "Hands", "mesh": 0}],
        "meshes": [{"primitives": primitives}],
        "buffers": [{"byteLength": len(data)}],
        "bufferViews": views,
        "accessors": accessors,
    }
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    p.write_bytes(
        struct.pack("<4sIII4s", b"glTF", 2, 28 + len(data) + len(header), len(header), b"JSON")
        + header
        + struct.pack("<I4s", len(data), b"BIN\0")
        + data
    )


def build(cache):
    output = ROOT / "residents"
    output.mkdir(exist_ok=True)
    sizes = TILE_SIZES
    atlases = [
        Image.new("RGB", (size * 4, size * 4), fill)
        for size, fill in zip(sizes, [(255, 255, 255), (128, 128, 255), (255, 200, 0)])
    ]

    def tile(n, channel, image):
        size = sizes[channel]
        pad = size // 32
        inner = image.convert("RGB").resize((size - 2 * pad,) * 2, Image.Resampling.LANCZOS)
        bordered = np.pad(np.array(inner), ((pad, pad), (pad, pad), (0, 0)), mode="edge")
        atlases[channel].paste(Image.fromarray(bordered), (n % 4 * size, n // 4 * size))

    skin_tones = []
    for n, name in enumerate(FACES):
        doc, get, img = glb(fetch(cache / (name + ".glb"), f"{BASE}/{name}/{name}.glb"))
        p = next(
            p
            for p in doc["meshes"][0]["primitives"]
            if "_head" in doc["materials"][p["material"]]["name"]
        )
        a = p["attributes"]
        vertices = get(a["POSITION"])[:, :3].astype(float)
        uv = get(a["TEXCOORD_0"])[:, :2] / 65535.0
        normal = get(a["NORMAL"])[:, :3] / 127.0
        idx = get(p["indices"]).reshape(-1, 3)
        skin = doc["skins"][0]
        names = [doc["nodes"][i]["name"] for i in skin["joints"]]
        eyes = np.isin(
            get(a["JOINTS_0"])[:, 0], [names.index("Bip01 LEye"), names.index("Bip01 REye")]
        )
        # Scale quantized bind coordinates from centimetres to metres. Rotate 180
        # degrees around Y so that the face looks down -Z inside the Head joint.
        origin = vertices[eyes].mean(0)
        scale = np.linalg.norm(get(skin["inverseBindMatrices"])[0, :3]) * 0.01 / 32767
        vertices = (vertices - origin) * scale * [-1, 1, -1] + [0, 0.022, -0.093]
        normal = normal * [-1, 1, -1]
        normal /= np.linalg.norm(normal, axis=1, keepdims=True)
        # Match each hand to the skin below the eyes, excluding lips, ears and hair.
        albedo = img(
            next(i for i, entry in enumerate(doc["images"]) if "head_color" in entry["name"])
        )
        cheeks = (
            (np.abs(vertices[:, 0]) > 0.018)
            & (np.abs(vertices[:, 0]) < 0.048)
            & (vertices[:, 2] < -0.063)
            & (vertices[:, 1] < 0.003)
            & (vertices[:, 1] > -0.024)
        )
        x, y = (uv[cheeks] * albedo.size).astype(int).T
        skin_tones.append(np.median(np.asarray(albedo.convert("RGB"))[y, x], axis=0))
        uv = (uv * 30 / 32 + 1 / 32 + [n % 4, n // 4]) / 4
        # Preserve triangle winding on the eyelids and the inside of the mouth.
        face = np.cross(
            vertices[idx[:, 1]] - vertices[idx[:, 0]], vertices[idx[:, 2]] - vertices[idx[:, 0]]
        )
        flat = np.sum(face * normal[idx].sum(1), axis=1) <= 0
        # Split sharp inner folds from the smoothed cheek and lip normals.
        if flat.any():
            cut = idx[flat].ravel()
            idx[flat] = np.arange(len(vertices), len(vertices) + len(cut)).reshape(-1, 3)
            vertices = np.vstack([vertices, vertices[cut]])
            uv = np.vstack([uv, uv[cut]])
            normal = np.vstack(
                [
                    normal,
                    np.repeat(
                        face[flat] / np.linalg.norm(face[flat], axis=1, keepdims=True), 3, axis=0
                    ),
                ]
            )
        # UV quantization collapses a few tiny triangles inside the mouth and lids.
        # Give them a one-texel footprint in the same region before generating tangents.
        tex = uv.astype("f").astype("d")[idx]
        u, v = tex[:, 1] - tex[:, 0], tex[:, 2] - tex[:, 0]
        singular = u[:, 0] * v[:, 1] == u[:, 1] * v[:, 0]
        if singular.any():
            cut = idx[singular].ravel()
            idx[singular] = np.arange(len(vertices), len(vertices) + len(cut)).reshape(-1, 3)
            vertices = np.vstack([vertices, vertices[cut]])
            normal = np.vstack([normal, normal[cut]])
            local = tex[singular].mean(1)[:, None, :] + np.array([[0, 0], [1, 0], [0, 1]]) / (
                TILE_SIZES[0] * 4
            )
            uv = np.vstack([uv, local.reshape(-1, 2)])
        save(output / f"{n}.glb", (vertices, normal, uv, idx))
        tile(n, 0, albedo)
        tile(
            n,
            1,
            img(next(i for i, entry in enumerate(doc["images"]) if "head_normal" in entry["name"])),
        )
        tile(n, 2, Image.new("RGB", (1, 1), (255, 171, 0)))

    relaxed, grip, color, normals = hands(*glb(cache / "male-adult-01.glb"))
    save(output / "hands.glb", relaxed, grip)
    # The last tile fits twelve patches in the same order as the head meshes.
    size = TILE_SIZES[0]
    patch = (size // 3, size // 4)
    palms = Image.new("RGB", (size, size))
    pixels = np.asarray(color.convert("RGB").resize(patch), dtype=float)
    reference = np.median(pixels, axis=(0, 1))
    for n, tone in enumerate(skin_tones):
        rgb = pixels * (tone / reference) * 0.97
        palms.paste(
            Image.fromarray(np.clip(rgb, 0, 255).astype("uint8")),
            ((n % 3) * patch[0], (n // 3) * patch[1]),
        )
    tile(15, 0, palms)
    tile(
        15, 1, Image.fromarray(np.tile(np.asarray(normals.convert("RGB").resize(patch)), (4, 3, 1)))
    )
    tile(15, 2, Image.new("RGB", (1, 1), (255, 171, 0)))

    # Poly Haven scans are CC0. Match the leather and linen to our linear vertex dyes.
    doc, _, img = glb(ROOT / "runtime/villager.glb")
    materials = (
        ("rough_linen", (0.85, 0.80, 0.74)),
        ("fabric_leather_01", (0.63, 0.46, 0.32)),
        ("Darkened_iron", (0.73, 0.72, 0.7)),
    )
    for slot, (name, tint) in enumerate(materials, start=12):
        if name == "Darkened_iron":
            images = {
                entry["name"]: img(i)
                for i, entry in enumerate(doc["images"])
                if entry.get("name", "").startswith(name)
            }
            maps = [images[name + suffix] for suffix in ("_v2_basecolor", "_v2_normal", "_mr")]
        else:
            folder = cache / name
            info = json.loads(
                fetch(folder / "info.json", f"https://api.polyhaven.com/files/{name}").read_bytes()
            )
            maps = [
                Image.open(fetch(folder / (key + ".jpg"), info[key]["1k"]["jpg"]["url"]))
                for key in ("Diffuse", "nor_gl", "arm")
            ]
        pixels = np.asarray(maps[0].convert("RGB"), dtype=float)
        # Neutralise the scan's dye, retaining the lighter warp and darker weft.
        grain = pixels / pixels.mean((0, 1))
        if name != "Darkened_iron":
            # Dye varies over a few centimetres. Keep that variation below the
            # contrast of the scanned fibres and use the same field for all channels.
            rng = np.random.default_rng(slot)
            mottling = np.zeros(pixels.shape[:2])
            for count, strength in [(9, 0.033), (37, 0.026), (137, 0.019)]:
                noise = Image.fromarray(rng.standard_normal((count, count)).astype("f"))
                mottling += strength * np.asarray(
                    noise.resize(maps[0].size, Image.Resampling.BICUBIC)
                )
            contrast = 3.4 if name == "rough_linen" else 1.6
            grain = 1 + contrast * (grain - 1) + mottling[:, :, None]
        maps[0] = Image.fromarray(np.clip(grain * 255 * tint, 0, 255).astype("uint8"))
        for channel, image in enumerate(maps):
            tile(slot, channel, image)
    for atlas, name in zip(atlases, ("color", "normal", "surface")):
        atlas.save(output / (name + ".jpg"), quality=94, subsampling=0, optimize=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    build(parser.parse_args().cache)
