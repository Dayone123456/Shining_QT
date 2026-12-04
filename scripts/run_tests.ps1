# 运行 Qt UI DLL 动态加载 / 卸载测试
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1
#
# 做的事情:
#   1. 把 Qt 的 bin 目录加进 PATH —— 宿主和插件必须加载同一份 Qt
#   2. 用 ctest 跑 CMakeLists 里注册的全部场景 (每个场景一个独立进程)
#   3. 再完整跑一次宿主, 生成 JSON + Markdown 报告
param(
    [string]$QtDir = "D:\Qt\6.8.3\msvc2022_64",
    [string]$BuildDir = "build",
    [int]$Iterations = 20,
    [string]$ReportDir = "results"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# ---- cmake ----
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $cands = @("$env:LOCALAPPDATA\Programs\CMake\bin\cmake.exe", "C:\Program Files\CMake\bin\cmake.exe")
    $cands += Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Filter cmake.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
    $cmake = $cands | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
}
if (-not $cmake) { Write-Error "找不到 cmake" }

$buildPath = Join-Path $root $BuildDir
$exe = Join-Path $buildPath "bin\dll_test_host.exe"
if (-not (Test-Path $exe)) { Write-Error "找不到 $exe, 请先执行 scripts\build.ps1" }

# 宿主与插件共用同一份 Qt
$env:PATH = (Join-Path $QtDir "bin") + ";" + $env:PATH
$env:QT_QPA_PLATFORM = "offscreen"

# ---- 1. ctest: 每个场景一个独立进程, 互不干扰 ----
Write-Host "== ctest ==" -ForegroundColor Cyan
& $cmake --build $buildPath
if ($LASTEXITCODE -ne 0) { Write-Error "编译失败 (exit $LASTEXITCODE)" }

# ctest.exe 与 cmake.exe 同目录; 直接调用它, 因为 --output-on-failure 是 ctest 的参数
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"
if (-not (Test-Path $ctest)) { Write-Error "找不到 ctest.exe (与 cmake.exe 同目录)" }

Push-Location $buildPath
& $ctest --output-on-failure -C Release
$ctestExit = $LASTEXITCODE
Pop-Location

# ---- 2. 完整跑一遍并生成报告 ----
Write-Host "== 完整测试 + 生成报告 ==" -ForegroundColor Cyan
& $exe --iterations $Iterations --report-dir (Join-Path $root $ReportDir)
$runExit = $LASTEXITCODE

if ($runExit -ne 0) { Write-Error "测试失败 (exit $runExit)" }
if ($ctestExit -ne 0) { Write-Error "ctest 失败 (exit $ctestExit)" }

Write-Host "全部通过" -ForegroundColor Green
Write-Host ("报告: " + (Join-Path $root $ReportDir)) -ForegroundColor Green
