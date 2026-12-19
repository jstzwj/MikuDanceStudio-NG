@echo off
setlocal EnableExtensions

rem Local Windows helper: reconfigure, build and development-sign the
rem universal Android APK (arm64-v8a + x86_64) with this machine's toolchain.
rem
rem Usage:
rem   build-android.bat             reconfigure, build, sign
rem   build-android.bat noreconfig  reuse the existing CMake cache (faster)
rem   build-android.bat nopause     do not wait for a key at the end
rem
rem Optional environment overrides:
rem   MDS_ANDROID_ENV    toolchain root (default C:\mds-android-env)
rem   MDS_ANDROID_BUILD  CMake build dir (default %MDS_ANDROID_ENV%\build)

set "RC=0"
set "REPO=%~dp0"
if "%REPO:~-1%"=="\" set "REPO=%REPO:~0,-1%"

set "RECONFIGURE=-Reconfigure"
set "PAUSE_AT_END=1"
:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="noreconfig" (
    set "RECONFIGURE="
) else if /i "%~1"=="nopause" (
    set "PAUSE_AT_END=0"
) else (
    echo Unknown argument: %~1
    echo Usage: build-android.bat [noreconfig] [nopause]
    set "RC=2"
    goto :finish
)
shift
goto :parse_args
:args_done

if not defined MDS_ANDROID_ENV set "MDS_ANDROID_ENV=C:\mds-android-env"
if not defined MDS_ANDROID_BUILD set "MDS_ANDROID_BUILD=%MDS_ANDROID_ENV%\build"
set "ENV_ROOT=%MDS_ANDROID_ENV%"
set "BUILD_DIR=%MDS_ANDROID_BUILD%"
set "QT_ROOT=%ENV_ROOT%\qt\6.8.3"
set "ANDROID_SDK=%ENV_ROOT%\Android"
set "JAVA_HOME=%ENV_ROOT%\jdk17"
set "CMAKE_EXE=%ENV_ROOT%\tools\cmake-3.31.6-windows-x86_64\bin\cmake.exe"
set "DXC=%ENV_ROOT%\tools\dxc\dxc.exe"
set "SPIRV_VAL=%ENV_ROOT%\tools\spirv-val.exe"
set "VULKAN_INCLUDE=%ENV_ROOT%\tools\Vulkan-Headers\include"
set "FFMPEG_SOURCE=%ENV_ROOT%\tools\ffmpeg-7.1.1"
set "NINJA=%ENV_ROOT%\tools\ninja\ninja.exe"
if not exist "%NINJA%" set "NINJA=%LOCALAPPDATA%\Programs\Python\Python312\Scripts\ninja.exe"
if not exist "%NINJA%" for /f "delims=" %%I in ('where ninja 2^>nul') do set "NINJA=%%I"
set "POWERSHELL=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"

set "MISSING="
for %%F in ("%POWERSHELL%" "%QT_ROOT%\android_arm64_v8a\bin\qt-cmake.bat" "%QT_ROOT%\msvc2022_64\bin\moc.exe" "%ANDROID_SDK%\ndk\26.1.10909125" "%JAVA_HOME%\bin\javac.exe" "%CMAKE_EXE%" "%NINJA%" "%DXC%" "%SPIRV_VAL%" "%VULKAN_INCLUDE%\vulkan\vulkan.h" "%FFMPEG_SOURCE%\libavutil\avutil.h" "%REPO%\out\editor-fonts\NotoSansCJK-Regular.ttc") do (
    if not exist "%%~F" (
        echo Missing required path: %%~F
        set "MISSING=1"
    )
)
if defined MISSING (
    echo.
    echo Toolchain is incomplete. Check MDS_ANDROID_ENV ^(currently "%ENV_ROOT%"^).
    set "RC=1"
    goto :finish
)

if not exist "%REPO%\out" mkdir "%REPO%\out"
set "STAMP="
for /f "delims=" %%I in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss"') do set "STAMP=%%I"
if not defined STAMP set "STAMP=%RANDOM%"
set "OUT_DIR=%REPO%\out\releases\android-dev-%STAMP%"
set "LOG=%REPO%\out\android-build-%STAMP%.log"

echo MikuDanceStudio-NG Android build
echo   toolchain : %ENV_ROOT%
echo   build dir : %BUILD_DIR%
echo   output    : %OUT_DIR%
if defined RECONFIGURE (echo   mode      : reconfigure + build) else (echo   mode      : incremental)
echo   log       : %LOG%
echo.

rem Keep Gradle in the foreground; a long-lived daemon can hold the caller's
rem redirected stdout/stderr handles open after the build has finished.
set "GRADLE_OPTS=-Dorg.gradle.daemon=false"

"%POWERSHELL%" -NoProfile -ExecutionPolicy Bypass -File "%REPO%\scripts\build_android_windows.ps1" ^
    -BuildDir "%BUILD_DIR%" ^
    -QtRoot "%QT_ROOT%" ^
    -AndroidSdk "%ANDROID_SDK%" ^
    -JavaHome "%JAVA_HOME%" ^
    -CMake "%CMAKE_EXE%" ^
    -Ninja "%NINJA%" ^
    -Dxc "%DXC%" ^
    -SpirvVal "%SPIRV_VAL%" ^
    -VulkanInclude "%VULKAN_INCLUDE%" ^
    -FfmpegSource "%FFMPEG_SOURCE%" ^
    -OutputDir "%OUT_DIR%" ^
    %RECONFIGURE% > "%LOG%" 2>&1
set "RC=%ERRORLEVEL%"

type "%LOG%"
echo.
if not "%RC%"=="0" (
    echo BUILD FAILED ^(exit code %RC%^). Full log: "%LOG%"
    goto :finish
)

set "APK="
for %%F in ("%OUT_DIR%\*-android-universal.apk") do set "APK=%%~fF"
if not defined APK (
    echo Build reported success but no APK was found in "%OUT_DIR%".
    set "RC=1"
    goto :finish
)
echo BUILD SUCCESSFUL
echo   APK : %APK%
if exist "%APK%.sha256" type "%APK%.sha256"
echo   LOG : %LOG%

:finish
if "%PAUSE_AT_END%"=="1" pause
endlocal & exit /b %RC%
