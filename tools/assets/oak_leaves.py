"""Apply the scanned leaf texture to the original standing, cut and falling oaks."""
from io import BytesIO
import json
from pathlib import Path
import struct


def detach_leaf_maps(doc):
    """Undo only this script's appended resources, also when deriving branchless models."""
    mesh = next(m for m in doc["meshes"] if m.get("name") == "Oak leaves")
    primitive = mesh["primitives"][0]
    attrs = primitive["attributes"]
    material = doc["materials"][primitive["material"]]
    previous = material.get("extras", {}).pop("lc1OakLeaves", None)
    if not previous:
        return attrs, material, 1.
    if not material["extras"]:
        del material["extras"]
    material["pbrMetallicRoughness"] = previous["pbr"]
    doc["buffers"][0]["byteLength"] = previous["size"]
    del attrs["TEXCOORD_0"]
    doc["accessors"].pop()
    del doc["bufferViews"][-3:]
    del doc["textures"][-2:]
    del doc["images"][-2:]
    return attrs, material, previous["scale"]


def texture_oak(path, albedo, orm, mean):
    import numpy as np

    raw = path.read_bytes()
    length = struct.unpack_from("<I", raw, 12)[0]
    doc = json.loads(raw[20:20 + length])
    attrs, material, previous = detach_leaf_maps(doc)
    size = doc["buffers"][0]["byteLength"]
    data = bytearray(raw[28 + length:28 + length + size])
    views = doc["bufferViews"]

    # The authored greens are linear UNORM16. Dividing by at least their peak
    # avoids clipping. The inverse rounds back to the exact original LOD colours.
    color = doc["accessors"][attrs["COLOR_0"]]
    count = color["count"]
    start = views[color["bufferView"]]["byteOffset"]
    rgb = np.frombuffer(data, "<u2", count * 4, start).reshape(-1, 4)[:, :3]
    source = np.rint(rgb * np.asarray(previous))
    scale = np.maximum(mean, source.max(axis=0) / 65535)
    rgb[:] = np.rint(source / scale)
    del rgb
    material.setdefault("extras", {})["lc1OakLeaves"] = dict(
        scale=scale.tolist(), size=size, pbr=material["pbrMetallicRoughness"])
    pbr = material["pbrMetallicRoughness"] = dict(metallicFactor=0)

    def append(payload):
        data.extend(b"\0" * (-len(data) % 4))
        views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(payload)))
        data.extend(payload)
        return len(views) - 1

    # Each leaf has the same ten-point outline and two midrib centres.
    uv = np.array([[.5, .97], [.90, .70], [.76, .62], [.97, .35], [.87, .18],
                   [.5, .03], [.13, .20], [.07, .34], [.26, .60], [.15, .72],
                   [.5, .50], [.5, .50]])
    coords = np.rint(uv * 65535).astype("<u2").tobytes() * (count // len(uv))
    attrs["TEXCOORD_0"] = len(doc["accessors"])
    doc["accessors"].append(dict(bufferView=append(coords), componentType=5123,
                                 count=count, normalized=True, type="VEC2"))
    for key, image in (("baseColorTexture", albedo), ("metallicRoughnessTexture", orm)):
        pbr[key] = dict(index=len(doc["textures"]))
        doc["textures"].append(dict(source=len(doc["images"])))
        doc["images"].append(dict(bufferView=append(image), mimeType="image/jpeg"))
    doc["buffers"][0]["byteLength"] = len(data)
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    data += b"\0" * (-len(data) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(data),
                                 len(header), b"JSON") + header +
                     struct.pack("<I4s", len(data), b"BIN\0") + data)
    print(path.name, count // len(uv), "leaves")


if __name__ == "__main__":
    import numpy as np
    from PIL import Image
    from leaves import leaf_maps

    folder = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/vegetation/oak"
    albedo, _, orm = leaf_maps("oak")
    srgb = np.asarray(Image.open(BytesIO(albedo)).convert("RGB")) / 255.
    linear = np.where(srgb <= .04045, srgb / 12.92, ((srgb + .055) / 1.055) ** 2.4)
    mean = linear.mean(axis=(0, 1))
    for stage in ("", "-cut-01", "-cut-02", "-cut-03", "-felling"):
        texture_oak(folder / f"oak{stage}.glb", albedo, orm, mean)
