"""Refresh the scanned texture shared by standing and falling oak leaves."""
from io import BytesIO

import numpy as np
from PIL import Image

from leaves import leaf_maps
from tree_variants import TreeAsset, oak_path


def texture_oak(path, albedo, orm):
    oak = TreeAsset(path)
    doc = oak.doc
    mesh = next(m for m in doc["meshes"] if m["name"] == "Oak leaves")
    primitive = mesh["primitives"][0]
    material = doc["materials"][primitive["material"]]
    tint = material["extras"]["lc1OakLeaves"]
    srgb = np.asarray(Image.open(BytesIO(albedo)).convert("RGB")) / 255.
    linear = np.where(srgb <= .04045, srgb / 12.92, ((srgb + .055) / 1.055) ** 2.4)
    # Restore the original linear UNORM16 tint before scaling it for the new scan.
    key = primitive["attributes"]["COLOR_0"]
    colors = oak.read(key).copy()
    source = np.rint(colors[:, :3] * np.asarray(tint["scale"]))
    scale = np.maximum(linear.mean(axis=(0, 1)), source.max(axis=0) / 65535)
    colors[:, :3] = np.rint(source / scale)
    tint["scale"] = scale.tolist()
    oak.views[doc["accessors"][key]["bufferView"]] = colors.tobytes()
    for slot, data in (("baseColorTexture", albedo), ("metallicRoughnessTexture", orm)):
        texture = material["pbrMetallicRoughness"][slot]["index"]
        image = doc["images"][doc["textures"][texture]["source"]]
        oak.views[image["bufferView"]] = data
    oak.save(path)


if __name__ == "__main__":
    albedo, _, orm = leaf_maps("oak")
    texture_oak(oak_path, albedo, orm)
