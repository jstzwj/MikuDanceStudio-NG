"""Install the actual APK on an isolated emulator; check GPU, language and lifecycle."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time
import shlex
import re
import zipfile
import sys
import hashlib
import shutil
import wave

# Regrouped: the modules this script imports live in sibling folders.
_ROOT = Path(__file__).resolve().parents[3]
for _shared in ("code/tools/release",):
    sys.path.insert(0, str(_ROOT / _shared))

import cpu_import_fixture
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'code/tools'))
from release_contract import binary_arch, inspect_archive

PACKAGE = 'io.github.jstzwj.mikudancestudiong'
ACTIVITY = PACKAGE + '/' + PACKAGE + '.EditorActivity'
FILES = '/data/user/0/' + PACKAGE + '/files'


def adb(*args, **kwargs):
    kwargs.setdefault('timeout', 45)
    return subprocess.run(['adb', *args], check=True, **kwargs)


def read_report(name):
    result = subprocess.run(['adb', 'shell', 'cat', FILES + '/' + name], capture_output=True, text=True, encoding='utf-8', timeout=15)
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError:
        return None


def wait_report(name, expected, output):
    deadline = time.monotonic() + 150
    capture_after = time.monotonic() + 5
    stopped = 0
    while time.monotonic() < deadline:
        report = read_report(name)
        if report and report.get('state') == 'failed':
            raise RuntimeError(f'Android gate failed: {report}')
        if report and (not expected or report.get('state') in expected):
            return report
        if time.monotonic() >= capture_after:
            with (output / (name + '.waiting.png')).open('wb') as image:
                adb('exec-out', 'screencap', '-p', stdout=image)
            windows = adb('shell', 'dumpsys', 'window', 'windows', capture_output=True, text=True).stdout
            (output / (name + '.windows.txt')).write_text(windows, encoding='utf-8')
            capture_after = float('inf')
        process = subprocess.run(['adb', 'shell', 'pidof', PACKAGE], capture_output=True, text=True, timeout=15)
        stopped = 0 if process.stdout.strip() else stopped + 1
        if stopped >= 10:
            raise RuntimeError(f'Android process exited before writing {name}; see logcat.txt')
        time.sleep(1)
    raise RuntimeError(f'Android gate timed out waiting for {name}: {read_report(name)}')


def start(arguments, driver):
    # QtActivity's loader accepts this documented development extra. No shell
    # interpolation or real-device input is used; this runner owns the emulator.
    arguments = '--gpu-driver ' + driver + ' ' + arguments
    adb('shell', 'am', 'start', '-W', '-n', ACTIVITY, '--es', 'applicationArguments', shlex.quote(arguments))


RAY_SCENE_FILES = (
    '03_cornell_box.pmm', '03_cornell_box.ray.txt', '03_cornell_box.rtscene',
    'cornell_shell.x', 'cornell.x', 'light_panel.x', 'pedestal_a.x', 'pedestal_b.x',
    'glass_cyan.x', 'glass_green.x', 'glass_rod.x', 'teapot.x', 'teapot_lid.x',
    'checker.png', 'checker_light.png',
)


def check_render_paths(driver, output, uid, root):
    """Ray-MMD, CPU reference and GPU ray tracing must each present frames."""
    output.mkdir(parents=True, exist_ok=True)
    scene = FILES + '/scene'
    adb('shell', 'mkdir', '-p', scene)
    for name in RAY_SCENE_FILES:
        adb('push', str(root / 'res/examples/RayTracing' / name), scene + '/')
    adb('push', str(root / 'res/examples/RayTracing/env'), scene + '/')
    adb('shell', 'chown', '-R', uid + ':' + uid, scene)
    adb('shell', 'restorecon', '-RF', scene)
    for name, expected in (('ray', 0), ('raytracing', 2), ('raytracing-gpu', 3)):
        report_name = 'render-' + name + '.json'
        adb('shell', 'am', 'force-stop', PACKAGE)
        adb('shell', 'rm', '-f', FILES + '/' + report_name)
        start('--render-path ' + name + ' --android-ui-report ' + FILES + '/' + report_name +
              ' ' + scene + '/03_cornell_box.pmm', driver)
        # Android's idle frame gate publishes the first frame after an input
        # event on a cold process; wake the ordinary editor without editing it.
        adb('shell', 'input', 'tap', '640', '400')
        deadline = time.monotonic() + 120
        data = None
        while time.monotonic() < deadline:
            data = read_report(report_name)
            if data and data.get('submissions', 0) >= 3 and data.get('presentationState') == 1:
                break
            time.sleep(1)
        if not data or data.get('submissions', 0) < 3:
            raise RuntimeError(f'Android {name} path never presented a frame: {data}')
        if (data.get('error') or data.get('activePath') != expected or
                data.get('rayPathActive') != (name == 'ray')):
            raise RuntimeError(f'Android {name} path reported an inconsistent state: {data}')
        (output / report_name).write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        with (output / (name + '.png')).open('wb') as image:
            adb('exec-out', 'screencap', '-p', stdout=image)
        adb('shell', 'am', 'force-stop', PACKAGE)
        print('Android render path passed:', name, 'submissions', data['submissions'])



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=Path('out/android-tests'))
    parser.add_argument('--media-only', action='store_true', help='Run only media and native lifecycle on a development emulator')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    identity = inspect_archive(args.apk)
    with zipfile.ZipFile(args.apk) as apk:
        codecs = ('libavcodec.so', 'libavformat.so', 'libavutil.so', 'libswscale.so')
        for abi in identity['abis']:
            for name in codecs:
                with apk.open(f'lib/{abi}/{name}') as library:
                    assert binary_arch(library.read(64)) == ('arm64' if abi == 'arm64-v8a' else 'x64')
            assert f'lib/{abi}/libplugins_multimedia_ffmpegmediaplugin_{abi}.so' in apk.namelist()
        (args.output / 'build-info.json').write_bytes(apk.read('assets/build-info.json'))
        if hashlib.sha256(apk.read('assets/fonts/NotoSansCJK-Regular.ttc')).hexdigest() != \
                'b76b0433203017ca80401b2ee0dd69350349871c4b19d504c34dbdd80541690a':
            raise RuntimeError('APK is missing the unchanged qualified font collection')
    emulator = adb('shell', 'getprop', 'ro.kernel.qemu', capture_output=True, text=True)
    if emulator.stdout.strip() != '1':
        raise RuntimeError('Android qualification requires an isolated emulator, not a physical device')
    # A release APK stays non-debuggable and runs as its normal application UID.
    # Root is only an emulator-side fixture/report transport into that sandbox;
    # no external-storage permission or production-device root is required.
    adb('root')
    adb('wait-for-device')
    if adb('shell', 'id', '-u', capture_output=True, text=True).stdout.strip() != '0':
        raise RuntimeError('Use an isolated, rootable non-Play emulator image for qualification')
    try:
        adb('install', '-r', str(args.apk), timeout=120)
        packages = adb('shell', 'cmd', 'package', 'list', 'packages', '-U', PACKAGE,
                       capture_output=True, text=True).stdout
        application_uid = re.search(r'package:' + re.escape(PACKAGE) + r'\s+uid:(\d+)', packages)
        if not application_uid:
            raise RuntimeError('Cannot determine installed application UID')
        uid = application_uid.group(1)
        adb('shell', 'mkdir', '-p', FILES + '/fixtures')
        with tempfile.TemporaryDirectory() as temporary:
            fixture = Path(temporary)
            cpu_import_fixture.write(fixture)
            # SAF workspace import renames the selected UserFile root. Exercise
            # old-machine paths without rewriting the PMM on the device.
            (fixture / 'relocated.pmm').write_bytes(cpu_import_fixture.scene(
                2, model=r'HB\DownLoad\MMD\UserFile\Model\triangle.pmx'))
            (fixture / 'Model').mkdir()
            for name in ('triangle.pmx', 'checker.bmp'):
                shutil.copyfile(fixture / name, fixture / 'Model' / name)
            subprocess.run(['ffmpeg', '-y', '-v', 'error', '-f', 'lavfi', '-i',
                            'testsrc2=size=160x96:rate=30:duration=4', '-c:v', 'mpeg4',
                            str(fixture / 'mobile.avi')], check=True, timeout=20)
            with wave.open(str(fixture / 'mobile.wav'), 'wb') as pcm:
                pcm.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
                pcm.writeframes(bytes(4 * 48000 * 4))
            adb('push', *(str(path) for path in sorted(Path(temporary).iterdir())), FILES + '/fixtures/')
        adb('shell', 'chown', '-R', uid + ':' + uid, FILES)
        adb('shell', 'restorecon', '-RF', FILES)
        adb('shell', 'test', '-r', FILES + '/fixtures/v2.pmm')
        # Query the guest device, not the runner host. SwiftShader is a CPU
        # device and must use the same explicit software selection as desktops.
        gpu = adb('shell', 'cmd', 'gpu', 'vkjson', capture_output=True, text=True).stdout
        (args.output / 'vulkan-device.json').write_text(gpu, encoding='utf-8')
        devices = json.loads(gpu)['devices']
        driver = 'software' if devices and all(d['properties']['deviceType'] == 4 for d in devices) else 'hardware'
        print('Android guest Vulkan:', [(d['properties']['deviceName'], d['properties']['apiVersion'],
                                         d['properties']['deviceType']) for d in devices], 'driver:', driver)
        adb('logcat', '-c')
        adb('shell', 'rm', '-f', FILES + '/deployment.json', FILES + '/native.json')
        start('--deployment-check ' + FILES + '/deployment.json ' + FILES + '/fixtures/v2.pmm', driver)
        deployment = wait_report('deployment.json', None, args.output)
        version = (Path(__file__).resolve().parents[3] / 'VERSION').read_text().strip()
        languages = ['en', 'ja', 'zh_CN', 'zh_TW', 'ko', 'fr', 'de', 'es', 'it',
                     'pt_BR', 'ru', 'nl', 'pl', 'tr', 'vi']
        if deployment.get('version') != version or deployment.get('languages') != languages:
            raise RuntimeError(f'Incomplete Android deployment check: {deployment}')
        if deployment.get('width') != 96 or deployment.get('height') != 64 or not deployment.get('vulkan'):
            raise RuntimeError(f'Android offscreen rendering did not pass: {deployment}')
        if not deployment.get('bundledFonts') or deployment.get('runtimeShaderCompiler') is not False:
            raise RuntimeError(f'Unexpected Android fonts/compiler deployment: {deployment}')
        if not all(size in deployment.get('applicationIconSizes', []) for size in ([16, 16], [32, 32])):
            raise RuntimeError('Android could not load its original application icon')
        labels = deployment.get('standardCancelLabels', [])
        if len(labels) != len(languages) or labels[0] != 'Cancel' or any(not t or t == 'Cancel' for t in labels[1:]):
            raise RuntimeError(f'Qt standard dialog translations were not deployed: {labels}')
        (args.output / 'deployment.json').write_text(json.dumps(deployment, indent=2) + '\n')
        adb('pull', FILES + '/deployment.json.png', str(args.output / 'offscreen.png'))
        adb('shell', 'am', 'force-stop', PACKAGE)
        check_render_paths(driver, args.output, uid, Path(__file__).resolve().parents[3])
        arguments = ('--android-acceptance ' + FILES + '/native.json --android-media-fixtures ' +
                     FILES + '/fixtures ' + FILES + '/fixtures/relocated.pmm')
        start(arguments, driver)
        wait_report('native.json', ('await-lifecycle',), args.output)
        adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
        time.sleep(2)
        start(arguments, driver)
        native = wait_report('native.json', ('passed',), args.output)
        if (not all(native.get(k) for k in ('suspended', 'resumed', 'mediaPlayed', 'mediaSought'))
                or native.get('submissions', 0) < 3):
            raise RuntimeError(f'Android native lifecycle was not exercised: {native}')
        (args.output / 'native.json').write_text(json.dumps(native, indent=2) + '\n')
        with (args.output / 'presentation.png').open('wb') as image:
            adb('exec-out', 'screencap', '-p', stdout=image)
        if args.media_only:
            return
        # These drive the ordinary editor, using real Android touch events and
        # an emulator-only IME. The opt-in JSON observer never performs edits.
        root = Path(__file__).resolve().parents[3]
        subprocess.run([sys.executable, str(root / 'code/tests/scripts/test_android_presentation.py'),
                        '--driver', driver, '--output', str(args.output / 'orientation')],
                       check=True, timeout=300)
        subprocess.run([sys.executable, str(root / 'code/tests/scripts/test_android_ui.py'),
                        '--driver', driver, '--phone', '--ime', str(root / 'out/android-test-ime/test-ime.apk'),
                        '--project', FILES + '/native.json.pmm', '--media-project',
                        '--output', str(args.output / 'touch')], check=True, timeout=1800)
        (args.output / 'media-qualification.json').write_text(json.dumps({
            'target': 'android-universal', 'packageSha256': identity['sha256'],
            'commit': identity['commit'], 'verifiedCodecAbis': identity['abis'],
            'vulkanDevices': [d['properties']['deviceName'] for d in devices],
            'driver': driver, 'playedSilentWave': native['mediaPlayed'],
            'backgroundSeek': native['mediaSought'], 'suspendResume': native['resumed'],
            'mediaProjectTouch': True, 'runtimeFx': False,
        }, indent=2) + '\n', encoding='utf-8')
    except Exception:
        # Root on the isolated emulator permits stacks from the unchanged,
        # non-debuggable shipping APK. Collect before stopping a hung process.
        try:
            process = adb('shell', 'pidof', PACKAGE, capture_output=True, text=True).stdout.strip()
            if process:
                trace = subprocess.run(['adb', 'shell', 'debuggerd', '-b', process.split()[0]],
                                       capture_output=True, text=True, timeout=30)
                (args.output / 'native-backtrace.txt').write_text(trace.stdout + trace.stderr, encoding='utf-8')
            for name in ('deployment.json', 'native.json'):
                report = read_report(name)
                if report:
                    (args.output / name).write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
            with (args.output / 'failure.png').open('wb') as image:
                adb('exec-out', 'screencap', '-p', stdout=image)
        except (subprocess.SubprocessError, OSError) as error:
            print('Could not collect all native diagnostics:', error)
        raise
    finally:
        adb('shell', 'am', 'force-stop', PACKAGE)
        log = adb('logcat', '-d', capture_output=True, text=True, encoding='utf-8', errors='replace').stdout
        (args.output / 'logcat.txt').write_text(log, encoding='utf-8')
        markers = ('Qt', ' default :', 'AndroidRuntime', 'MikuDance', 'mikudancestudio',
                   'vulkan', 'FATAL', 'Fatal', 'Abort message', 'SIGSEGV', 'SIGABRT')
        print('\n'.join([line for line in log.splitlines() if any(marker in line for marker in markers)][-100:]))


if __name__ == '__main__':
    main()
