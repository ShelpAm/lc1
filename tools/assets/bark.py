"""Prepare CC0 bark maps for the tree GLBs. Cache originals outside the runtime."""
from io import BytesIO
from pathlib import Path
from urllib.request import Request, urlopen
from zipfile import ZipFile

from PIL import Image


def fetch(name, url):
    cache = Path(__file__).resolve().parents[2] / "build/vegetation-sources"
    cache.mkdir(parents=True, exist_ok=True)
    file = cache / name
    if not file.exists():
        request = Request(url, headers={"User-Agent": "lc1-vegetation/1.0"})
        with urlopen(request, timeout=60) as response:
            file.write_bytes(response.read())
    return file


def bark_maps(kind):
    if kind in ("pine", "willow"):
        name = "pine_bark" if kind == "pine" else "bark_willow_02"
        maps = []
        for key, channel in (("Diffuse", "diff"), ("nor_gl", "nor_gl"), ("arm", "arm")):
            url = f"https://dl.polyhaven.org/file/ph-assets/Textures/jpg/1k/{name}/{name}_{channel}_1k.jpg"
            path = fetch(f"{name}-{key}.jpg", url)
            maps.append(Image.open(path).convert("RGB"))
        return maps

    if kind == "spruce":
        file = fetch("Bark014_1K-JPG.zip", "https://ambientcg.com/get?file=Bark014_1K-JPG.zip")
        paths = [f"Bark014_1K-JPG_{part}.jpg" for part in ("Color", "NormalGL", "Roughness")]
    else:
        file = fetch("wood_0027.zip", "https://www.texturecan.com/downloads/wood_0027/wood_0027_1k_RX4LjN.zip")
        paths = ["wood_0027_color_1k.jpg", "wood_0027_normal_opengl_1k.png", "wood_0027_roughness_1k.jpg"]
    with ZipFile(file) as archive:
        color, normal, rough = [Image.open(BytesIO(archive.read(p))).convert("RGB") for p in paths]
    # glTF samples the green channel for roughness. All bark is nonmetallic.
    return color, normal, Image.merge("RGB", (rough.getchannel(0), rough.getchannel(0),
                                              Image.new("L", rough.size)))


def encode(maps, size):
    result = []
    for source in maps:
        texture = source.resize((size, size), Image.Resampling.LANCZOS)
        data = BytesIO()
        texture.save(data, "JPEG", quality=90, subsampling=0)
        result.append(data.getvalue())
    return result
