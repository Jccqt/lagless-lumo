"""Turns a trained model into a few lines of text and back, so it can be copied out of a notebook.

    python astext.py pasted.txt FOLDER     writes every model in the text as FOLDER/name.npz

Reading needs only numpy.
"""
import base64
import json
import os
import re
import sys
import zlib

import numpy as np


def write(name, options, weights):
    """weights: name -> array. Kept as 16-bit numbers, with a checksum."""
    names = list(weights)
    raw = b"".join(np.asarray(weights[n], dtype=np.float16).tobytes() for n in names)
    head = json.dumps({"options": options, "shapes": {n: list(np.shape(weights[n])) for n in names}})
    data = base64.b64encode(zlib.compress(head.encode() + b"\n" + raw, 9)).decode()
    lines = [data[i: i + 120] for i in range(0, len(data), 120)]
    return "\n".join([f"BEGIN MODEL {name} {zlib.crc32(raw):08x}", *lines, f"END MODEL {name}"])


def read(text):
    """name -> (options, weights) for every model in the text."""
    out = {}
    for name, crc, body in re.findall(r"BEGIN MODEL (\S+) ([0-9a-f]{8})\s(.*?)END MODEL \1", text, re.S):
        head, raw = zlib.decompress(base64.b64decode("".join(body.split()))).split(b"\n", 1)
        if f"{zlib.crc32(raw):08x}" != crc:
            raise ValueError(f"{name} was not copied completely")
        head, numbers, at, weights = json.loads(head), np.frombuffer(raw, np.float16), 0, {}
        for n, shape in head["shapes"].items():
            size = int(np.prod(shape))
            weights[n] = numbers[at: at + size].reshape(shape).astype(np.float32)
            at += size
        out[name] = head["options"], weights
    return out


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8") as f:
        found = read(f.read())
    os.makedirs(sys.argv[2], exist_ok=True)
    for name, (options, weights) in found.items():
        np.savez(os.path.join(sys.argv[2], name + ".npz"), options=json.dumps(options), **weights)
        print(name, sum(w.size for w in weights.values()), "numbers")
    if not found:
        raise SystemExit("No model in that text.")
