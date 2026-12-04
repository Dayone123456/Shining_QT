# 用 VS2026 + CMake 编译 qml_memory_test
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts`build.ps1
#
# 原理: 用 vswhere 找到 VS2026 实例, 通过 vcvars64.bat 载入 MSVC 编译环境,
#       再用 CMake + Ninja 编译 (Ninja 缺失时回退到 Visual Studio 生成器)。
param(
    [string]$QtDir = "D:`Qt`6.8.3`msvc2022_64",
    [string]$BuildDir = "build",
    [string]$Config = "Release"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# ---- 1. 找 cmake ----
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $candidate = Get-ChildItem "$env:LOCALAPPDATA`Programs`CMake`bin`cmake.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($candidate) { $cmake = $candidate.FullName }
}
if (-not $cmake) { Write-Error "找不到 cmake, 请先安装 (winget install Kitware.CMake --scope user)" }
Write-Host "cmake: $cmake"

# ---- 2. 找 VS2026 (vswhere) ----
$vswhere = "C:`Program Files (x86)`Microsoft Visual Studio`Installer`vswhere.exe"
if (-not (Test-Path $vswhere)) { Write-Error "找不到 vswhere: $vswhere" }

$vsPath = & $vswhere -products * -prerelease -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vsPath) {
    $vsPath = & $vswhere -products * -prerelease -property installationPath | Select-Object -First 1
}
if (-not $vsPath) { Write-Error "找不到带 C++ 工具链的 Visual Studio 实例" }
Write-Host "VS: $vsPath"

$vcvars = Join-Path $vsPath "VC`Auxiliary`Build`vcvars64.bat"
if (-not (Test-Path $vcvars)) { Write-Error "找不到 vcvars64.bat: $vcvars" }

# ---- 3. 选生成器 ----
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (-not $ninja) {
    $ninja = Get-ChildItem "$env:LOCALAPPDATA`Microsoft`WinGet`Packages" -Filter ninja.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $ninja) {
    $ninja = Get-ChildItem (Join-Path $vsPath "Common7`IDE`CommonExtensions`Microsoft`CMake") -Filter ninja.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
}

# ---- 4. 配置 + 编译 ----
if ($ninja) {
    Write-Host "ninja: $ninja"
    $cmd = 'call "' + $vcvars + '" && "' + $cmake + '" -S "' + $root + '" -B "' + (Join-Path $root $BuildDir) + '" -G Ninja -DCMAKE_BUILD_TYPE=' + $Config + ' -DCMAKE_PREFIX_PATH="' + $QtDir + '" && "' + $cmake + '" --build "' + (Join-Path $root $BuildDir) + '"'
} else {
    Write-Host "未找到 ninja, 回退到 Visual Studio 生成器"
    $cmd = 'call "' + $vcvars + '" && "' + $cmake + '" -S "' + $root + '" -B "' + (Join-Path $root $BuildDir) + '" -DCMAKE_PREFIX_PATH="' + $QtDir + '" && "' + $cmake + '" --build "' + (Join-Path $root $BuildDir) + '" --config ' + $Config
}

Write-Host "开始编译..." -ForegroundColor Cyan
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { Write-Error "编译失败 (exit $LASTEXITCODE)" }

Write-Host "编译完成: $(Join-Path $root $BuildDir)`bin`qml_memory_test.exe" -ForegroundColor Green
