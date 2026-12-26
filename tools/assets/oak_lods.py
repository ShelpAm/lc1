"""Build static distance meshes from the standing oak. Never edits the source.

uv run --with numpy --with pillow --with meshoptimizer==0.2.30a0 tools/assets/oak_lods.py
"""
import io
import json
from pathlib import Path
import struct

import meshoptimizer
import numpy as np
from PIL import Image

from oak_leaves import detach_leaf_maps


folder = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/vegetation/oak"
source = (folder / "oak.glb").read_bytes()
size = struct.unpack_from("<I", source, 12)[0]
doc = json.loads(source[20:20 + size])
_, _, leaf_scale = detach_leaf_maps(doc)
binary = memoryview(source)[28 + size:]
leaves, bark = (mesh["primitives"][0] for mesh in doc["meshes"])


def read(mesh, name):
    key = mesh["indices"] if name == "indices" else mesh["attributes"][name]
    item = doc["accessors"][key]
    view = doc["bufferViews"][item["bufferView"]]
    kind = {5123: "<u2", 5125: "<u4", 5126: "<f4"}[item["componentType"]]
    width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[item["type"]]
    values = np.ndarray((item["count"], width), dtype=kind, buffer=binary,
                        offset=view.get("byteOffset", 0) + item.get("byteOffset", 0),
                        strides=(view.get("byteStride", np.dtype(kind).itemsize * width),
                                 np.dtype(kind).itemsize))
    return values.astype(np.float32) / 65535 if item.get("normalized") else values


# Each authored leaf has a ten-point rim and two centres. Keep both faces,
# the original tilt, tint and pose. Sample across the entire crown rather
# than dropping whole branches, compensating for the lost projected area.
foliage = read(leaves, "POSITION").reshape(-1, 12, 3)
centres = foliage.mean(axis=1)
leaf_normals = read(leaves, "NORMAL").reshape(-1, 12, 3)
leaf_colors = read(leaves, "COLOR_0").reshape(-1, 12, 4)
# Restore the authored tint before combining the leaves into an untextured draw.
leaf_colors[..., :3] = np.rint(leaf_colors[..., :3] * np.asarray(leaf_scale) * 65535) / 65535
faces = read(leaves, "indices").reshape(-1, 20, 3)
assert np.array_equal(faces - np.arange(len(faces))[:, None, None] * 12,
                      np.broadcast_to(faces[0], faces.shape))

# Bake bark albedo at source vertices before welding the UV seams. All parts
# can then share one vertex-coloured draw without duplicating any 2K textures.
texture_id = doc["materials"][bark["material"]]["pbrMetallicRoughness"]["baseColorTexture"]["index"]
image = doc["images"][doc["textures"][texture_id]["source"]]
view = doc["bufferViews"][image["bufferView"]]
start = view["byteOffset"]
albedo = np.asarray(Image.open(io.BytesIO(binary[start:start + view["byteLength"]])).convert("RGB"))
u, v = (read(bark, "TEXCOORD_0") % 1 * albedo.shape[1::-1]).astype(int).T
colors = read(bark, "COLOR_0")[:, :3] * (albedo[v, u] / 255.) ** 2.2
trunk, keep, remap = np.unique(np.round(read(bark, "POSITION"), 4), axis=0,
                               return_index=True, return_inverse=True)
branches = remap[read(bark, "indices")].ravel().astype(np.uint32)
normals = read(bark, "NORMAL")


def build(level, leaf_count, triangle_count):
    indices = np.empty_like(branches)
    count = meshoptimizer.simplify(indices, branches, trunk, target_index_count=triangle_count * 3,
                                   target_error=1.)
    vertices, triangles = np.unique(indices[:count], return_inverse=True)
    assert trunk[vertices, 1].min() == 0

    # A collapsed edge can leave the authored normal pointing into the
    # simplified branch. Split those corners so adjacent faces keep their normals.
    wood = trunk[vertices]
    wood_normals = normals[keep[vertices]]
    a, b, c = wood[triangles.reshape(-1, 3)].transpose(1, 0, 2)
    face_normals = np.cross(b - a, c - a)
    face_normals /= np.linalg.norm(face_normals, axis=1, keepdims=True)
    corner_normals = np.repeat(face_normals, 3, axis=0)
    split = (wood_normals[triangles] * corner_normals).sum(axis=1) <= 0
    vertices = np.concatenate((vertices, vertices[triangles[split]]))
    triangles[split] = np.arange(len(wood), len(vertices))
    wood_normals = np.vstack((wood_normals, corner_normals[split]))

    ids = np.empty(len(centres), dtype=np.uint32)
    count = meshoptimizer.simplify_points(ids, centres, target_vertex_count=leaf_count)
    ids = ids[:count]
    rim = foliage[ids][:, [0, 3, 5, 8]]
    center = centres[ids, None]
    original = foliage[:, :10] - centres[:, None]
    area = np.linalg.norm(np.cross(original, np.roll(original, 1, axis=1)), axis=2).sum()
    reduced = np.linalg.norm(np.cross(rim[:, 0] - rim[:, 2], rim[:, 1] - rim[:, 3]), axis=1).sum()
    rim = center + (rim - center) * np.sqrt(area / reduced)
    if level == 4:
        # The last few leaf cards represent clusters. Keep them within the
        # authored crown so the silhouette does not grow at the batch seam.
        rim = np.clip(rim, foliage.min(axis=(0, 1)), foliage.max(axis=(0, 1)))
    faces = np.arange(count)[:, None] * 8 + [0, 2, 1, 2, 0, 3, 4, 5, 6, 6, 7, 4]
    triangles = np.concatenate((triangles.ravel(), faces.ravel() + len(vertices)))
    xyz = np.vstack((trunk[vertices], np.tile(rim, (1, 2, 1)).reshape(-1, 3)))
    tint = np.vstack((colors[keep[vertices]], np.repeat(leaf_colors[ids, :, :3].mean(axis=1), 8, axis=0)))
    normal = np.vstack((wood_normals, np.repeat(leaf_normals[ids, 10:12], 4, axis=1).reshape(-1, 3)))
    assert len(xyz) <= 65536 and len(triangles) % 3 == 0 and np.isfinite(normal).all()

    payload = bytearray()
    views, accessors = [], []

    def pack(values, kind):
        while len(payload) % 4:
            payload.append(0)
        info = dict(bufferView=len(views), componentType=5123 if kind == "SCALAR" else 5126,
                    type=kind, count=len(values))
        if not views:
            info.update(min=values.min(axis=0).tolist(), max=values.max(axis=0).tolist())
        raw = values.astype("<u2" if kind == "SCALAR" else "<f4").tobytes()
        views.append(dict(buffer=0, byteOffset=len(payload), byteLength=len(raw)))
        payload.extend(raw)
        accessors.append(info)
        return len(views) - 1

    attributes = {"POSITION": pack(xyz, "VEC3"), "NORMAL": pack(normal, "VEC3"),
                  "COLOR_0": pack(tint, "VEC3")}
    primitive = dict(attributes=attributes, indices=pack(triangles, "SCALAR"), material=0)
    material = dict(pbrMetallicRoughness=dict(metallicFactor=0, roughnessFactor=0.73))
    model = dict(asset=dict(version="2.0", generator="lc1 oak_lods.py"), scene=0,
                 scenes=[dict(nodes=[0])], nodes=[dict(mesh=0, name="Oak")],
                 meshes=[dict(primitives=[primitive])], materials=[material],
                 accessors=accessors, bufferViews=views,
                 buffers=[dict(byteLength=len(payload))])
    header = json.dumps(model, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    payload += b"\0" * (-len(payload) % 4)
    output = folder / f"oak-lod-{level}.glb"
    output.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(payload),
                                   len(header), b"JSON") + header +
                       struct.pack("<I4s", len(payload), b"BIN\0") + payload)
    print(f"{output.name}: {count} leaves, {len(triangles)//3} triangles")


build(1, 5200, 5500)
build(2, 1150, 1100)
build(3, 220, 180)
build(4, 18, 20)
