"""Capture a two-view DX9 reference or qualify an offscreen backend against it."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
import unicodedata
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile

from compare_ray_frames import SIZE, capture, compare


VIEWS = ("front", "orbit")
STAGES = ("off", "on", "off-again")
READBACKS = {"final.rgba": SIZE[0] * SIZE[1] * 4, "light-specular.rgba16f": SIZE[0] * SIZE[1] * 8}
ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    with path.open("rb") as stream:
        sha = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(chunk)
        return sha.hexdigest()


def inputs(args):
    textures = {".bmp", ".dds", ".gif", ".hdr", ".jpg", ".jpeg", ".png", ".spa", ".sph", ".tga"}
    manifest = {"model.pmx": digest(args.model)}

    def record(folder, path, prefix):
        relative = unicodedata.normalize("NFC", path.relative_to(folder).as_posix())
        manifest[prefix + "/" + relative] = digest(path)

    for path in args.model.parent.rglob("*"):
        if path.suffix.lower() in textures and path.is_file():
            record(args.model.parent, path, "model")
    for name in ("ray.fx", "ray.conf", "ray_advanced.conf", "ray.x"):
        record(args.ray_dir, args.ray_dir / name, "ray")
    ray_assets = textures | {".conf", ".fx", ".fxsub", ".pmx"}
    for name in ("Main", "Shader", "Lighting", "Shadow", "Materials", "Skybox/Sky Hemisphere"):
        for path in (args.ray_dir / name).rglob("*"):
            if path.suffix.lower() in ray_assets and path.is_file():
                record(args.ray_dir, path, "ray")
    return manifest


def render(command, view, log, native=False):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("MDS_RAY_")}
    env["MDS_RAY_VIEW"] = view
    if native:
        env["MDS_TEST_DX9EX"] = "1"
    with log.open("wb") as output:
        result = subprocess.run(command, env=env, stdout=output, stderr=subprocess.STDOUT)
    text = log.read_text(encoding="utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(f"{view}: renderer exited {result.returncode}\n{text[-3000:]}")
    return text


def reference(args):
    manifest = {"version": 1, "views": VIEWS, "inputs": inputs(args),
                "host": platform.platform(), "renderer_sha256": digest(args.test),
                "originals": {n: digest(args.mmd_dir / n)
                              for n in ("MikuMikuDance.exe", "MMHack.dll", "MMEffect.dll")}}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
        work = Path(temp)
        with ZipFile(work / "capture.zip", "w", compression=ZIP_DEFLATED) as archive:
            for view in VIEWS:
                target = work / view
                text = render([args.test, "--original", args.mmd_dir / "MikuMikuDance.exe",
                               "--mmhack", args.mmd_dir / "MMHack.dll", "--mme", args.mmd_dir / "MMEffect.dll",
                               "--output", target, "--model", args.model, "--ray-dir", args.ray_dir,
                               "--hardware-vp", "1"], view, work / "native.log", native=True)
                if f"Ray reference view: {view}" not in text:
                    raise ValueError("native fixture did not confirm the requested view")
                adapter = next((s[len("dx9 adapter: "):] for s in text.splitlines()
                                if s.startswith("dx9 adapter: ")), "")
                if not adapter or adapter != manifest.setdefault("adapter", adapter):
                    raise ValueError("DX9 reference views require the same reported adapter")
                capture(target)
                for stage in STAGES:
                    for name in READBACKS:
                        archive.write(target / stage / name, f"{view}/{stage}/{name}")
            if (work / "front/off/final.rgba").read_bytes() == (work / "orbit/off/final.rgba").read_bytes():
                raise ValueError("the two camera poses produced the same reference image")
            archive.writestr("manifest.json", json.dumps(manifest, indent=2))
        (work / "capture.zip").replace(args.output)
    print(f"{args.output}  SHA-256 {digest(args.output)}")
    return True


def qualify(args):
    args.output.mkdir(parents=True, exist_ok=True)
    # A retry has its own log and images even when compilation fails halfway.
    output = Path(tempfile.mkdtemp(prefix=args.backend + "-", dir=args.output))
    print(f"Evidence: {output}", flush=True)
    report = {"backend": args.backend, "host": platform.platform(), "renderer_sha256": digest(args.test),
              "dxc_sha256": digest(args.dxc), "reference_sha256": digest(args.reference), "views": {}}
    assets = inputs(args)
    with ZipFile(args.reference) as archive, tempfile.TemporaryDirectory() as temp:
        manifest = json.loads(archive.read("manifest.json"))
        if manifest["version"] != 1 or manifest["views"] != list(VIEWS):
            raise ValueError("unexpected DX9 reference version or camera poses")
        expected = manifest["inputs"]
        for key in sorted(expected.keys() | assets.keys()):
            if assets.get(key) != expected.get(key):
                raise ValueError(f"DX9 reference asset differs or is missing: {key}")
        for view in VIEWS:
            ref = Path(temp) / ("dx9-" + view)
            for stage in STAGES:
                (ref / stage).mkdir(parents=True)
                for name, size in READBACKS.items():
                    entry = archive.getinfo(f"{view}/{stage}/{name}")
                    if entry.file_size != size:
                        raise ValueError(f"unexpected {entry.filename} size")
                    (ref / stage / name).write_bytes(archive.read(entry))
            target = output / view
            row = report["views"][view] = {"passed": False}
            try:
                text = render([args.test, args.backend, args.dxc, ROOT / "res/assets", args.ray_dir,
                               args.model, target, "toggle"], view, output / (view + ".log"))
                prefix = args.backend + " adapter: "
                row["adapter"] = next((s[len(prefix):] for s in text.splitlines() if s.startswith(prefix)), "")
                if not row["adapter"] or f"Ray candidate view: {view}" not in text:
                    raise ValueError("renderer did not confirm the backend adapter and requested view")
                row["passed"] = compare(ref, target, output / ("comparison-" + view),
                                        candidate_label=f"{args.backend}-{view}")
            except (OSError, ValueError, RuntimeError) as error:
                row["error"] = str(error)
                raise
            finally:
                (output / "qualification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    report["motion"] = {"passed": False}
    try:
        render([args.test, args.backend, args.dxc, ROOT / "res/assets", args.ray_dir,
                args.model, output / "motion", "motion"], "front", output / "motion.log")
        report["motion"]["passed"] = True
    except (OSError, ValueError, RuntimeError) as error:
        report["motion"]["error"] = str(error)
        raise
    finally:
        (output / "qualification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return all(row["passed"] for row in report["views"].values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    common = argparse.ArgumentParser(add_help=False)
    for option in ("test", "model", "ray-dir", "output"):
        common.add_argument("--" + option, type=lambda p: Path(p).resolve(), required=True)
    pack = commands.add_parser("reference", parents=[common], help="create the DX9 readback ZIP")
    pack.add_argument("--mmd-dir", type=Path, required=True)
    run = commands.add_parser("run", parents=[common], help="render and compare both views")
    run.add_argument("--backend", choices=("metal", "vulkan", "dx11", "dx12"), required=True)
    run.add_argument("--dxc", type=Path, required=True)
    run.add_argument("--reference", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "reference":
        return reference(args)
    return qualify(args)


if __name__ == "__main__":
    try:
        sys.exit(0 if main() else 1)
    except (OSError, ValueError, RuntimeError, KeyError, BadZipFile) as error:
        sys.exit(str(error))
