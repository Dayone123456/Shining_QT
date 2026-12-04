# 用 VS2026 (MSVC v14.52) + CMake + Ninja 编译 qt_dll_test
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\build.ps1
#
# 工具链自动发现:
#   编译器   : VS2026 的 VC\Tools\MSVC (cl.exe / link.exe / lib.exe)
#   SDK 头文件: 优先用 VS 自带的 Windows Kits, 没有则用 nuget 版 Microsoft.Windows.SDK.CPP
#   SDK 库    : 优先用 VS 自带的 Windows Kits, 没有则用 nuget 版 microsoft.windows.sdk.cpp.x64
#   CRT 导入库 : 工具集自带 + 由 redist DLL 生成的 msvcp140.lib 等
param(
    [string]$QtDir = "D:\Qt\6.8.3\msvc2022_64",
    [string]$BuildDir = "build",
    [string]$Config = "Release",
    [string]$VsRoot = "C:\Program Files\Microsoft Visual Studio\18\Community",
    [string]$ExtraLibDir = "D:\msvc_extra",
    [string]$FallbackSdkHeaders = "D:\winsdk_pkg\c\Include",
    [string]$FallbackSdkLibs = "D:\sdkx64\c",
    [string]$FallbackSdkBin = "D:\winsdk_pkg\c\bin",
    [switch]$Fresh
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# ---- 1. cmake ----
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $cands = @("$env:LOCALAPPDATA\Programs\CMake\bin\cmake.exe", "C:\Program Files\CMake\bin\cmake.exe")
    $cands += Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Filter cmake.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
    $c = $cands | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if ($c) { $cmake = $c }
}
if (-not $cmake) { Write-Error "找不到 cmake" }

# ---- 2. ninja ----
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (-not $ninja) {
    $cands = @("D:\Python3.10.11\Scripts\ninja.exe")
    $cands += Get-ChildItem (Join-Path $VsRoot "Common7") -Filter ninja.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
    $n = $cands | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if ($n) { $ninja = $n }
}
if (-not $ninja) { Write-Error "找不到 ninja (pip install ninja)" }
Write-Host "cmake : $cmake"
Write-Host "ninja : $ninja"

# ---- 3. MSVC 工具集 ----
$toolset = Get-ChildItem (Join-Path $VsRoot "VC\Tools\MSVC") -Directory -ErrorAction SilentlyContinue |
           Sort-Object { [version]($_.Name -replace '[^0-9.].*$','') } -Descending | Select-Object -First 1
if (-not $toolset) { Write-Error "找不到 MSVC 工具集" }
$tcBin = Join-Path $toolset.FullName "bin\Hostx64\x64"
if (-not (Test-Path (Join-Path $tcBin "cl.exe"))) { Write-Error "找不到 cl.exe" }
Write-Host "MSVC  : $($toolset.Name)"

# ---- 4. Windows SDK 头文件 / 库 / 工具 ----
$sdkIncDirs = @()
$sdkLibDirs = @()
$sdkBinDir = $null

$vsSdk = "C:\Program Files (x86)\Windows Kits\10"
$vsInc = Get-ChildItem (Join-Path $vsSdk "Include") -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if ($vsInc) {
    $sdkIncDirs = @('ucrt','um','shared','winrt','cppwinrt') | ForEach-Object { Join-Path $vsInc.FullName $_ } | Where-Object { Test-Path $_ }
    $sdkLibDirs = @((Join-Path $vsSdk "Lib\$($vsInc.Name)\ucrt\x64"), (Join-Path $vsSdk "Lib\$($vsInc.Name)\um\x64"))
    $sdkBinDir = Join-Path $vsSdk "bin\$($vsInc.Name)\x64"
    Write-Host "SDK   : VS 自带 $($vsInc.Name)"
}
if ($sdkIncDirs.Count -eq 0 -or ($sdkLibDirs | Where-Object { Test-Path $_ }).Count -eq 0) {
    $fbInc = Get-ChildItem $FallbackSdkHeaders -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $fbInc) { Write-Error "找不到 Windows SDK 头文件" }
    $sdkIncDirs = @('ucrt','um','shared','winrt','cppwinrt') | ForEach-Object { Join-Path $fbInc.FullName $_ } | Where-Object { Test-Path $_ }
    $sdkLibDirs = @((Join-Path $FallbackSdkLibs "ucrt\x64"), (Join-Path $FallbackSdkLibs "um\x64"))
    $sdkBinDir = Join-Path $FallbackSdkBin "$($fbInc.Name)\x64"
    Write-Host "SDK   : nuget 版 $($fbInc.Name)"
}
$sdkLibDirs = @($sdkLibDirs | Where-Object { Test-Path $_ })
if (-not $sdkBinDir -or -not (Test-Path $sdkBinDir)) { $sdkBinDir = $null }

# ---- 5. 组装编译环境 ----
$env:PATH = "$tcBin;" + $env:PATH
if ($sdkBinDir) { $env:PATH = "$sdkBinDir;" + $env:PATH }
$env:INCLUDE = (@((Join-Path $toolset.FullName "include")) + $sdkIncDirs) -join ';'
$env:LIB = (@((Join-Path $toolset.FullName "lib\x64")) + $sdkLibDirs) -join ';'
if (Test-Path $ExtraLibDir) { $env:LIB = $env:LIB + ';' + $ExtraLibDir }

# ---- 6. 配置 + 编译 ----
$buildPath = Join-Path $root $BuildDir
$freshFlag = if ($Fresh) { '--fresh ' } else { '' }
$cmd = '"' + $cmake + '" ' + $freshFlag + '-S "' + $root + '" -B "' + $buildPath + '" -G Ninja -DCMAKE_BUILD_TYPE=' + $Config +
       ' -DCMAKE_PREFIX_PATH="' + $QtDir + '" -DCMAKE_C_COMPILER=cl.exe -DCMAKE_CXX_COMPILER=cl.exe' +
       ' -DCMAKE_MAKE_PROGRAM="' + $ninja + '" && "' + $cmake + '" --build "' + $buildPath + '"'

Write-Host "开始编译..." -ForegroundColor Cyan
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { Write-Error "编译失败 (exit $LASTEXITCODE)" }

# ---- 7. 拷贝 MSVC 运行库到输出目录 ----
$outDir = Join-Path $buildPath "bin"
$redist = Get-ChildItem (Join-Path $VsRoot "VC\Redist\MSVC") -Recurse -Filter "msvcp140.dll" -ErrorAction SilentlyContinue |
          Where-Object { $_.DirectoryName -match "x64" -and $_.DirectoryName -notmatch "onecore" } | Select-Object -First 1
if ($redist -and (Test-Path $outDir)) {
    Copy-Item (Join-Path $redist.DirectoryName "*.dll") $outDir -Force -ErrorAction SilentlyContinue
    Write-Host "已复制 MSVC 运行库到 $outDir"
}

Write-Host ("编译完成: " + (Join-Path $outDir "dll_test_host.exe")) -ForegroundColor Green
