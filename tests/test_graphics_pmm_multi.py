import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpu_import_fixture

parser = argparse.ArgumentParser()
parser.add_argument("--binary", required=True)
parser.add_argument("--assets", required=True)
args = parser.parse_args()

with tempfile.TemporaryDirectory(prefix="mds-graphics-pmm-multi-") as root:
    cpu_import_fixture.write(root)
    assets = Path(args.assets)
    for source in assets.glob("toon*.png"):
        shutil.copy(source, Path(root) / source.name)
    helper = assets / "accessory_helper.png"
    if helper.exists():
        shutil.copy(helper, Path(root) / helper.name)
    (Path(root) / "single.pmm").write_bytes(
        cpu_import_fixture.scene(version=2, model="triangle.pmx", model_count=1))
    (Path(root) / "multi.pmm").write_bytes(
        cpu_import_fixture.scene(version=2, model="triangle.pmx", model_count=2))
    env = os.environ.copy()
    env["MDS_TEST_PMM"] = str(Path(root) / "multi.pmm")
    env["MDS_TEST_PMM_SINGLE"] = str(Path(root) / "single.pmm")
    env["MDS_TEST_MODEL"] = str(Path(root) / "triangle.pmx")
    env["MDS_TEST_MODEL2"] = str(Path(root) / "outline.pmx")
    env["MDS_TEST_ASSETS"] = root
    result = subprocess.run([args.binary], env=env)
    sys.exit(result.returncode)
