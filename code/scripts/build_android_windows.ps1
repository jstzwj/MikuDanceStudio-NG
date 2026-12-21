# Build the universal MikuDanceStudio-NG Android APK on a Windows host.
#
# This is the local/development profile. Release packages still come from
# .github/workflows/android.yml on Linux, where the signed APK is also run on
# the isolated emulator. The produced APK here is development-signed and is not
# Android emulator/physical-device qualified.
#
# Prerequisites (see docs/process/DISTRIBUTION.md):
#   * Qt 6.8.3 for Android, arm64-v8a and x86_64, plus the matching Windows
#     desktop kit used as QT_HOST_PATH.
#   * Android SDK platform 35, build-tools 35.0.0 and NDK 26.1.10909125.
#   * JDK 17.
#   * cmake, ninja, DXC and spirv-val (the repository's out/ tools are reused).
#
# Example:
#   powershell -ExecutionPolicy Bypass -File code/scripts/build_android_windows.ps1

[CmdletBinding()]
param(
    [string]$BuildDir = 'D:\mds-android',
    [string]$QtRoot = '',
    [string]$AndroidSdk = $(if ($env:ANDROID_HOME) { $env:ANDROID_HOME } elseif ($env:ANDROID_SDK_ROOT) { $env:ANDROID_SDK_ROOT } else { 'D:\Android' }),
    [string]$NdkVersion = '26.1.10909125',
    [string]$JavaHome = '',
    [string]$CMake = '',
    [string]$Ninja = '',
    [string]$Dxc = '',
    [string]$SpirvVal = '',
    [string]$VulkanInclude = '',
    [string]$FontFile = '',
    [string]$FfmpegSource = '',
    [string]$Keystore = '',
    [string]$OutputDir = '',
    [switch]$Reconfigure,
    [switch]$SkipBuild,
    [switch]$SkipSign
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $QtRoot) { $QtRoot = Join-Path $repo 'out\qt\6.8.3' }
if (-not $OutputDir) { $OutputDir = Join-Path $repo 'out\releases' }
$qtAndroid = Join-Path $QtRoot 'android_arm64_v8a'
$qtHost = Join-Path $QtRoot 'msvc2022_64'

function Resolve-FirstFile([string]$what, [string[]]$candidates) {
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate -PathType Leaf)) { return (Resolve-Path $candidate).Path }
    }
    throw "Cannot find $what. Pass it explicitly; tried: $($candidates -join ', ')"
}

if (-not (Test-Path (Join-Path $qtAndroid 'bin\qt-cmake.bat'))) {
    throw "Qt for Android is missing at $qtAndroid. Install it with: python -m aqt install-qt windows android 6.8.3 android_arm64_v8a --outputdir out\qt -m qtmultimedia (and android_x86_64)."
}
if (-not (Test-Path (Join-Path $qtHost 'bin\moc.exe'))) {
    throw "The Windows desktop Qt host kit is missing at $qtHost; it provides QT_HOST_PATH tools such as moc."
}
if (-not (Test-Path (Join-Path $AndroidSdk "ndk\$NdkVersion"))) {
    throw "Android NDK $NdkVersion is missing under $AndroidSdk. Install it with sdkmanager 'ndk;$NdkVersion'."
}
if (-not $JavaHome) {
    $JavaHome = (Get-ChildItem (Join-Path $repo 'out\tools\jdk17') -Directory -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName)
    if (-not $JavaHome) { $JavaHome = $env:JAVA_HOME }
}
if (-not $JavaHome -or -not (Test-Path (Join-Path $JavaHome 'bin\javac.exe'))) {
    throw 'Set -JavaHome (or JAVA_HOME) to a JDK 17 installation.'
}

if (-not $CMake) {
    $CMake = Resolve-FirstFile 'cmake' (@(
        Get-ChildItem (Join-Path $repo 'out\tools') -Directory -Filter 'cmake-*' -ErrorAction SilentlyContinue |
            ForEach-Object { Join-Path $_.FullName 'bin\cmake.exe' }) +
        @((Get-Command cmake -ErrorAction SilentlyContinue).Source))
}
if (-not $Ninja) {
    $Ninja = Resolve-FirstFile 'ninja' @(
        (Join-Path $repo 'out\tools\ninja\ninja.exe'),
        (Get-Command ninja -ErrorAction SilentlyContinue).Source)
}
if (-not $Dxc) { $Dxc = Join-Path $repo 'out\dxc-dist\dxc.exe' }
if (-not (Test-Path $Dxc)) {
    throw "DXC is missing at $Dxc. Run python code/tools/build/fetch_dxc.py --output out/dxc."
}
if (-not $SpirvVal) {
    $SpirvVal = Join-Path $repo 'out\tools\spirv-val.exe'
    if (-not (Test-Path $SpirvVal)) {
        throw 'spirv-val is required to validate the embedded SPIR-V. Install SPIRV-Tools and pass -SpirvVal (or place it at out\tools\spirv-val.exe).'
    }
}
if (-not $VulkanInclude) {
    $VulkanInclude = Get-ChildItem (Join-Path $repo 'out\tools') -Directory -Filter 'KhronosGroup-Vulkan-Headers-*' -ErrorAction SilentlyContinue |
        Select-Object -First 1 | ForEach-Object { Join-Path $_.FullName 'include' }
}
if (-not $VulkanInclude -or -not (Test-Path (Join-Path $VulkanInclude 'vulkan\vulkan.h'))) {
    throw 'Vulkan headers are required. Pass -VulkanInclude (the directory that contains vulkan/vulkan.h).'
}
if (-not $FfmpegSource) {
    $candidate = Join-Path $repo 'out\tools\ffmpeg-7.1.1'
    if (Test-Path (Join-Path $candidate 'libavutil\avutil.h')) { $FfmpegSource = $candidate }
}
if (-not $FontFile) {
    $FontFile = Join-Path $repo 'out\editor-fonts\NotoSansCJK-Regular.ttc'
    if (-not (Test-Path $FontFile)) {
        & python (Join-Path $repo 'code\tools\build\fetch_editor_fonts.py') --output (Join-Path $repo 'out\editor-fonts')
        if ($LASTEXITCODE -ne 0) { throw 'Fetching the pinned Noto CJK font failed; pass -FontFile.' }
    }
}

$env:PATH = "$(Split-Path $CMake);$(Split-Path $Ninja);$(Join-Path $JavaHome 'bin');$env:PATH"
$env:JAVA_HOME = $JavaHome
$env:ANDROID_HOME = $AndroidSdk
$env:ANDROID_SDK_ROOT = $AndroidSdk
$env:ANDROID_NDK_ROOT = Join-Path $AndroidSdk "ndk\$NdkVersion"

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$cache = Join-Path $BuildDir 'CMakeCache.txt'
$configureArgs = @(
    '-S', (Join-Path $repo 'code\cmake\portable-editor'), '-B', $BuildDir, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',
    "-DANDROID_SDK_ROOT=$AndroidSdk", "-DANDROID_NDK_ROOT=$(Join-Path $AndroidSdk "ndk\$NdkVersion")",
    "-DQT_HOST_PATH=$((Resolve-Path $qtHost).Path)",
    "-DMDS_DXC=$((Resolve-Path $Dxc).Path)",
    "-DMDS_SPIRV_VAL=$((Resolve-Path $SpirvVal).Path)",
    "-DMDS_VULKAN_INCLUDE=$((Resolve-Path $VulkanInclude).Path)",
    "-DMDS_EDITOR_FONT_FILE=$((Resolve-Path $FontFile).Path)",
    '-DQT_ANDROID_ABIS=arm64-v8a;x86_64',
    '-DQT_ANDROID_MULTI_ABI_FORWARD_VARS=BUILD_TESTING;MDS_DXC;MDS_SPIRV_VAL;MDS_VULKAN_INCLUDE;MDS_RELEASE_TAG;MDS_RELEASE_SYMBOLS;MDS_EDITOR_FONT_FILE;CMAKE_SHARED_LINKER_FLAGS;FETCHCONTENT_SOURCE_DIR_MDS_MEDIA_HEADERS',
    '-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384'
)
if ($FfmpegSource) { $configureArgs += "-DFETCHCONTENT_SOURCE_DIR_MDS_MEDIA_HEADERS=$((Resolve-Path $FfmpegSource).Path)" }
if ($Reconfigure -or -not (Test-Path $cache)) {
    & (Join-Path $qtAndroid 'bin\qt-cmake.bat') @configureArgs
    if ($LASTEXITCODE -ne 0) { throw "Qt Android configure failed: $LASTEXITCODE" }
}

if (-not $SkipBuild) {
    # Local Windows: only the shipping app APK. The generic `apk` target also
    # builds test executables' APKs, which share android-build/ and fail in
    # androiddeployqt on Windows; CI's Linux profile keeps using `apk`.
    & $CMake --build $BuildDir --target MikuDanceStudioNG_make_apk --parallel 8
    if ($LASTEXITCODE -ne 0) { throw "Android APK build failed: $LASTEXITCODE" }
}

$unsigned = Get-ChildItem $BuildDir -Recurse -Filter '*-unsigned.apk' -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $unsigned) { throw "No unsigned APK under $BuildDir; the apk target did not run." }
Write-Host "Unsigned APK: $($unsigned.FullName)"

if ($SkipSign) { return }
if (-not $Keystore) {
    $Keystore = Join-Path $BuildDir 'qualification.keystore'
    if (-not (Test-Path $Keystore)) {
        & (Join-Path $JavaHome 'bin\keytool.exe') -genkeypair -keystore $Keystore -storepass android -keypass android `
            -alias qualification -dname 'CN=NG Windows local qualification' -keyalg RSA -keysize 2048 -validity 2
        if ($LASTEXITCODE -ne 0) { throw 'Creating the development keystore failed.' }
    }
}
$env:ANDROID_KEYSTORE_PATH = $Keystore
if (-not $env:ANDROID_KEYSTORE_PASSWORD) { $env:ANDROID_KEYSTORE_PASSWORD = 'android' }
if (-not $env:ANDROID_KEY_ALIAS) { $env:ANDROID_KEY_ALIAS = 'qualification' }
if (-not $env:ANDROID_KEY_PASSWORD) { $env:ANDROID_KEY_PASSWORD = 'android' }

& python (Join-Path $repo 'code\tools\release\package_android.py') --apk $unsigned.FullName `
    --build-tools (Join-Path $AndroidSdk 'build-tools\35.0.0') --output $OutputDir
if ($LASTEXITCODE -ne 0) { throw "APK signing failed: $LASTEXITCODE" }
