"""Capture Ray references and qualify offscreen camera views and cascade transitions."""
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


# Regrouped: the modules this script imports live in sibling folders.
_ROOT = Path(__file__).resolve().parents[3]
for _shared in ("code/tools/analyze",):
    sys.path.insert(0, str(_ROOT / _shared))

from compare_ray_frames import SIZE, capture, compare


VIEWS = ("front", "orbit")
STAGES = ("off", "on", "off-again")
READBACKS = {"final.rgba": SIZE[0] * SIZE[1] * 4, "light-specular.rgba16f": SIZE[0] * SIZE[1] * 8}
ROOT = Path(__file__).resolve().parents[3]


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


def render(command, view, log, native=False, cascade_mask=False, shadow_reference=None):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("MDS_RAY_")}
    env["MDS_RAY_VIEW"] = view
    if cascade_mask:
        env["MDS_RAY_CASCADE_MASK"] = "1"
    if shadow_reference:
        env["MDS_RAY_SHADOW_REFERENCE"] = str(shadow_reference)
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


def cascade_sweep(args):
    from compare_ray_cascades import compare as compare_sweep, sequence
    from probe_ray_shadow_projection import prepare
    native = args.backend == "dx9"
    assets = inputs(args)
    device_view = "MMD +80Z"
    if not native:
        ref = json.loads((args.reference / "capture.json").read_text(encoding="utf-8"))
        if ref["backend"] != "dx9" or ref["inputs"] != assets:
            raise ValueError("far-sweep requires a DX9 capture of the same model and Ray assets")
        if ref.get("device_view") != device_view:
            raise ValueError("recapture the DX9 sweep with MMD's fixed +80Z device view")
    args.output.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix=args.backend + "-", dir=args.output))
    print(f"Evidence: {output}", flush=True)
    report = {"backend": args.backend, "host": platform.platform(), "renderer_sha256": digest(args.test),
              "inputs": assets, "device_view": device_view}
    if native:
        report["originals"] = {n: digest(args.mmd_dir / n)
                               for n in ("MikuMikuDance.exe", "MMHack.dll", "MMEffect.dll")}
    else:
        report["dxc_sha256"] = digest(args.dxc)
        report["reference_manifest_sha256"] = digest(args.reference / "capture.json")
    with tempfile.TemporaryDirectory(dir=output) as temp:
        probe = Path(temp) / "ray-mmd"
        prepare(args.ray_dir, probe, mode="cascade")
        for mode, tree in (("color", args.ray_dir), ("mask", probe)):
            if native:
                command = [args.test, "--original", args.mmd_dir / "MikuMikuDance.exe",
                           "--mmhack", args.mmd_dir / "MMHack.dll", "--mme", args.mmd_dir / "MMEffect.dll",
                           "--output", output / mode, "--ray-dir", tree, "--model", args.model, "--hardware-vp", "1"]
            else:
                command = [args.test, args.backend, args.dxc, ROOT / "res/assets", tree, args.model,
                           output / mode, "point"]
            # On DX9 the observer can read the original R8 without interrupting
            # the frame. Keep it for replay into the candidate's first blur pass.
            control = args.reference / "color" if args.shadow_control and mode == "color" else None
            log = render(command, "far-sweep", output / (mode + ".log"), native,
                         native or mode == "mask", control)
            prefix = args.backend + " adapter: "
            adapter = next((s[len(prefix):] for s in log.splitlines() if s.startswith(prefix)), "")
            pose = "Ray reference view" if native else "Ray candidate view"
            if native and f"Ray reference device view: {device_view}" not in log.splitlines():
                raise ValueError("DX9 renderer did not confirm the device view convention")
            if not adapter or adapter != report.setdefault("adapter", adapter) or f"{pose}: far-sweep" not in log:
                raise ValueError("far-sweep capture did not confirm the pose and same adapter")
    sequence(output)
    (output / "capture.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if native:
        return True
    passed = compare_sweep(args.reference, output, output / "comparison")
    if args.shadow_control:
        compare_sweep(args.reference, output, output / "shadow-control", output / "color")
    return passed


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
    sweep = commands.add_parser("sweep", parents=[common], help="capture or qualify the far-cascade camera sweep")
    sweep.add_argument("--backend", choices=("dx9", "dx11", "dx12", "vulkan", "metal"), required=True)
    sweep.add_argument("--dxc", type=Path)
    sweep.add_argument("--mmd-dir", type=Path)
    sweep.add_argument("--reference", type=Path, help="completed DX9 sweep directory")
    sweep.add_argument("--shadow-control", action="store_true",
                       help="also measure the candidate with the matching DX9 R8 input to the blur")
    args = parser.parse_args()
    if args.command == "reference":
        return reference(args)
    if args.command == "sweep":
        if args.backend == "dx9" and not args.mmd_dir:
            parser.error("a DX9 sweep requires --mmd-dir")
        if args.backend == "dx9" and args.shadow_control:
            parser.error("--shadow-control applies to candidate backends")
        if args.backend != "dx9" and not (args.dxc and args.reference):
            parser.error("a backend sweep requires --dxc and --reference")
        return cascade_sweep(args)
    return qualify(args)


if __name__ == "__main__":
    try:
        sys.exit(0 if main() else 1)
    except (OSError, ValueError, RuntimeError, KeyError, BadZipFile) as error:
        sys.exit(str(error))
