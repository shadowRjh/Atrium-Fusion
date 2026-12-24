"""Assemble a separate offline MyFinder command-line reader. No local profiles."""
import argparse
import hashlib
import json
from pathlib import Path
import tarfile
import urllib.request
import zipfile


def download(cache, name, url, sha256):
    file = cache / name
    if not file.exists():
        with urllib.request.urlopen(url, timeout=90) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != sha256:
            raise ValueError("Checksum mismatch: " + name)
        file.write_bytes(data)
    if hashlib.sha256(file.read_bytes()).hexdigest() != sha256:
        raise ValueError("Invalid cache file: " + name)
    return file


def pack(stage, cache):
    cache.mkdir(exist_ok=True, parents=True)
    root = stage / "Readers" / "MyFinder"
    root.mkdir(exist_ok=True, parents=True)
    archive = download(cache, "myfinder-2.0.9-src.tar.gz",
        "https://codeload.github.com/wushuai0802/myfinder-device-battery/tar.gz/refs/tags/v2.0.9",
        "e88780ad40beede12cf08076411250d42660caf99112f8480db6d4c1aa3c421d")
    with tarfile.open(archive) as tar:
        for entry in tar:
            if not entry.isfile():
                continue
            rel = entry.name.partition("/")[2]
            if rel not in ("LICENSE", "THIRD_PARTY_NOTICES.md", "README.md", "release.json"):
                if not rel.startswith("engine/") or rel.startswith(("engine/tests/", "engine/research/")):
                    continue
                if not rel.endswith((".json", ".py", ".txt", ".md")):
                    continue
            file = root / rel
            if not file.resolve().is_relative_to(root.resolve()):
                raise ValueError(rel)
            file.parent.mkdir(exist_ok=True, parents=True)
            file.write_bytes(tar.extractfile(entry).read())
    engine = root / "engine"
    lock = json.loads((engine / "dependencies.lock.json").read_bytes())
    runtime = engine / "runtime"
    runtime.mkdir(exist_ok=True)
    for key in ("python", "hidapi"):
        item = lock[key]
        file = download(cache, item["url"].split("/")[-1], item["url"], item["sha256"])
        with zipfile.ZipFile(file) as z:
            for name in z.namelist():
                if key == "python" and name not in {
                    "python.exe", "python3.dll", "python314.dll", "python314.zip", "LICENSE.txt",
                    "_ctypes.pyd", "_queue.pyd", "_socket.pyd", "_wmi.pyd", "libffi-8.dll",
                    "select.pyd", "unicodedata.pyd", "vcruntime140.dll", "vcruntime140_1.dll"
                }:
                    continue
                z.extract(name, runtime)
    (runtime / "python314._pth").write_text("python314.zip\n.\n..\n", encoding="ascii")
    (root / "SOURCE.txt").write_text(
        "Standalone MyFinder Device Battery CLI, v2.0.9, AGPL-3.0-only.\n"
        "Unmodified reader source is included in engine/. Upstream source and build files:\n"
        "https://github.com/wushuai0802/myfinder-device-battery/tree/v2.0.9\n"
        "Standalone CPython and hidapi: see engine/dependencies.lock.json and runtime licenses.\n",
        encoding="utf-8")
    readers = json.loads((engine / "compatibility.json").read_bytes())["readers"]
    families = list((engine / "families/builtin").glob("*.json"))
    if (len(readers), len(families)) != (134, 64):
        raise ValueError("Incomplete reader package")
    print("Offline reader ready: 134 providers and 64 families")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", type=Path)
    parser.add_argument("--cache", type=Path, default=Path(".work/discovery"))
    args = parser.parse_args()
    pack(args.stage, args.cache)
