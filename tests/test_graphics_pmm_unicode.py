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

with tempfile.TemporaryDirectory(prefix="mds-graphics-unicode-") as root:
    cpu_import_fixture.write(root)
    shutil.copy(Path(root) / "checker.bmp", Path(root) / "テクスチャ.bmp")
    shutil.copy(Path(root) / "bound.x", Path(root) / "アクセサリ.x")
    assets = Path(args.assets)
    for source in assets.glob("toon*.png"):
        shutil.copy(source, Path(root) / source.name)
    helper = assets / "accessory_helper.png"
    if helper.exists():
        shutil.copy(helper, Path(root) / helper.name)
    env = os.environ.copy()
    env["MDS_TEST_PMM_UNICODE"] = str(Path(root) / "unicode-v2.pmm")
    env["MDS_TEST_PMM_UNICODE_ACCESSORY"] = str(Path(root) / "unicode-accessory-v2.pmm")
    env["MDS_TEST_ASSETS"] = root
    sys.exit(subprocess.run([args.binary], env=env).returncode)
