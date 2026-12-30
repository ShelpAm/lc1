"""Read source GLBs and store runtime GLBs as single zstd frames."""
import json
import struct
import subprocess


def read_glb(path):
    packed = path.with_suffix(".glb.zst")
    if packed.exists():
        raw = subprocess.check_output(["zstd", "-qdc", packed])
    else:
        raw = path.read_bytes()
    (size,) = struct.unpack_from("<I", raw, 12)
    return json.loads(raw[20 : 20 + size]), bytearray(raw[28 + size :])


def write_glb(path, model, payload):
    header = json.dumps(model, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    payload += b"\0" * (-len(payload) % 4)
    size = 28 + len(header) + len(payload)
    data = (struct.pack("<4sIII4s", b"glTF", 2, size, len(header), b"JSON")
            + header + struct.pack("<I4s", len(payload), b"BIN\0") + payload)
    packed = subprocess.check_output(
        ["zstd", "-q", "-19", "--single-thread", f"--stream-size={size}", "-c"], input=data
    )
    return path.with_suffix(".glb.zst").write_bytes(packed)
