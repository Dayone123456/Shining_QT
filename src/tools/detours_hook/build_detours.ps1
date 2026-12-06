# =============================================================================
# build_detours.ps1 —— 编译 Detours 库 + 本工程的 Detours hook 样例 (P3)
#
# 两步:
#   1) 用 nmake 编译 Detours 自带的 detours.lib
#      (官方说明: 用 VS 的 "X64 Native Tools Command Prompt", 在 src 目录下 nmake)
#   2) 用 cl.exe 编译 dhook.cpp, 链接 detours.lib + dbghelp.lib
#
# Detours 源码来自 tools/thirdparty/detours (由 fetch_tools.ps1 抓取)
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File src\tools\detours_hook\build_detours.ps1
#   powershell -ExecutionPolicy Bypass -File src\tools\detours_hook\build_detours.ps1 -SkipDetoursLib
# =============================================================================
param(
    [string]$DetoursDir = "",
    [string]$VsRoot = "C:\Program Files\Microsoft Visual Studio\18\Community",
    [string]$FallbackSdkHeaders = "D:\winsdk_pkg\c\Include",
    [string]$FallbackSdkLibs = "D:\sdkx64\c",
    [string]$BuildDir = "build",
    [switch]$SkipDetoursLib
)

$ErrorActionPreference = 'Stop'

$here = $PSScriptRoot
# src/tools/detours_hook -> 上三级是仓库根
$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $here))
if (-not $DetoursDir) { $DetoursDir = Join-Path $repoRoot 'tools\thirdparty\detours\Detours-main' }
if (-not (Test-Path $DetoursDir)) {
    Write-Host "找不到 Detours 源码: $DetoursDir" -ForegroundColor Red
    Write-Host "先跑: powershell -ExecutionPolicy Bypass -File tools\setup\fetch_tools.ps1 -Only detours" -ForegroundColor Yellow
    exit 1
}

# ---- 工具链 ----
$toolset = Get-ChildItem (Join-Path $VsRoot "VC\Tools\MSVC") -Directory -ErrorAction SilentlyContinue |
           Sort-Object { [version]($_.Name -replace '[^0-9.].*$','') } -Descending | Select-Object -First 1
if (-not $toolset) { Write-Host "找不到 MSVC 工具集" -ForegroundColor Red; exit 1 }
$tcBin = Join-Path $toolset.FullName "bin\Hostx64\x64"
$env:PATH = "$tcBin;" + $env:PATH

$sdkIncDirs = @()
$sdkLibDirs = @()
$vsSdk = "C:\Program Files (x86)\Windows Kits\10"
$vsInc = Get-ChildItem (Join-Path $vsSdk "Include") -Directory -ErrorAction SilentlyContinue |
         Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if ($vsInc) {
    $sdkIncDirs = @('ucrt','um','shared','winrt','cppwinrt') | ForEach-Object { Join-Path $vsInc.FullName $_ } | Where-Object { Test-Path $_ }
    $sdkLibDirs = @((Join-Path $vsSdk "Lib\$($vsInc.Name)\ucrt\x64"), (Join-Path $vsSdk "Lib\$($vsInc.Name)\um\x64"))
}
if ($sdkIncDirs.Count -eq 0 -or ($sdkLibDirs | Where-Object { Test-Path $_ }).Count -eq 0) {
    $fbInc = Get-ChildItem $FallbackSdkHeaders -Directory -ErrorAction SilentlyContinue |
             Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if ($fbInc) {
        $sdkIncDirs = @('ucrt','um','shared','winrt','cppwinrt') | ForEach-Object { Join-Path $fbInc.FullName $_ } | Where-Object { Test-Path $_ }
        $sdkLibDirs = @((Join-Path $FallbackSdkLibs "ucrt\x64"), (Join-Path $FallbackSdkLibs "um\x64"))
    }
}
$env:INCLUDE = (@((Join-Path $toolset.FullName "include")) + $sdkIncDirs) -join ';'
$env:LIB = (@((Join-Path $toolset.FullName "lib\x64")) + $sdkLibDirs) -join ';'
Write-Host "MSVC : $($toolset.Name)" -ForegroundColor Cyan
Write-Host "INCLUDE: $env:INCLUDE"
Write-Host "LIB    : $env:LIB"

# ---- nmake ----
$nmake = Get-Command nmake.exe -ErrorAction SilentlyContinue
if (-not $nmake) { $nmake = Get-ChildItem (Join-Path $VsRoot "VC\Tools\MSVC") -Filter nmake.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $nmake) { Write-Host "找不到 nmake.exe" -ForegroundColor Red; exit 1 }
Write-Host "nmake : $($nmake.Source)" -ForegroundColor Cyan

$libDir = Join-Path $DetoursDir 'src\'
if (-not $SkipDetoursLib) {
    Write-Host ""
    Write-Host "=== 1) 编译 detours.lib ===" -ForegroundColor Yellow
    Push-Location $libDir
    try {
        & $nmake.Source /nologo /f Makefile DETOURS_TARGET_PROCESSOR=X64 DETOURS_TARGET_DLLTYPE=AMD64
        if ($LASTEXITCODE -ne 0) { Write-Host "nmake 失败 ($LASTEXITCODE)" -ForegroundColor Red; exit 2 }
    } finally {
        Pop-Location
    }
}

# 找 detours.lib
$detLib = Get-ChildItem $DetoursDir -Filter 'detours.lib' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $detLib) {
    Write-Host "找不到 detours.lib" -ForegroundColor Red
    exit 3
}
Write-Host "detours.lib: $($detLib.FullName)" -ForegroundColor Green

# ---- 编译 dhook.dll ----
Write-Host ""
Write-Host "=== 2) 编译 dhook.dll ===" -ForegroundColor Yellow
$outDir = Join-Path $repoRoot ($BuildDir + "\bin")
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$objDir = Join-Path $repoRoot ($BuildDir + "\detours")
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

$src = Join-Path $here 'dhook.cpp'
# /MT: detours.lib 是用 /MT (静态 CRT) 编的, 本 DLL 必须同样用 /MT,
# 否则两套 CRT 混用会导致 Detours 内部状态异常 (本工程已踩过同类坑)
$cmd = '"' + (Join-Path $tcBin "cl.exe") + '" /nologo /W3 /EHsc /std:c++17 /utf-8 /LD /MT ' +
       '/D_WIN32_WINNT=0x0601 ' +
       '/I"' + (Join-Path $DetoursDir 'src') + '" ' +
       '/Fo"' + (Join-Path $objDir 'dhook.obj') + '" ' +
       '/Fe"' + (Join-Path $outDir 'dhook.dll') + '" ' +
       '"' + $src + '" ' +
       '"' + $detLib.FullName + '" dbghelp.lib'
Write-Host "cl.exe $cmd" -ForegroundColor DarkGray
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { Write-Host "编译失败 ($LASTEXITCODE)" -ForegroundColor Red; exit 4 }

# Detours 的库是 /MT (静态 CRT), 自己的 DLL 也要静态 CRT, 否则混用会随机崩溃
Write-Host ""
Write-Host "编译完成: $(Join-Path $outDir 'dhook.dll')" -ForegroundColor Green
Write-Host ""
Write-Host "用法:" -ForegroundColor Cyan
Write-Host "  1) 把 dhook.dll 放到目标程序同目录 (或任意路径, 注入器用绝对路径)"
Write-Host "  2) 注入: .\build\bin\memtrack_inject.exe <PID> .\build\bin\dhook.dll"
Write-Host "  3) 日志默认在 dhook.dll 同目录 dhook-<pid>.jsonl"
Write-Host "     可用环境变量 DHOOK_OUT 指定别的路径"
