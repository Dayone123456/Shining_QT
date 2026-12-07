# =============================================================================
# 00_fetch_symbols.ps1 —— 把微软符号服务器上的 PDB 抓到本地缓存 (P0 前置)
#
# 联网机执行一次, 之后整目录拷到离线机。离线机用
#   set _NT_SYMBOL_PATH=<缓存目录>
# 让调试器只查本地, 不联网。
# 注意: 不要写 srvCache* 前缀 —— 当前微软官方《Symbol Path》文档里已不存在这种写法,
# 离线机一律用【纯本地目录】, 不写任何 srv* 元素, 保证完全不联网。
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1 -TargetExe .\build\bin\multipage_harness.exe
#   powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1 -VerifyOnly
# =============================================================================
param(
    [string]$CacheDir = "",
    [string]$TargetExe = "",
    [switch]$VerifyOnly,
    [switch]$SkipPreset
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

if (-not $CacheDir) { $CacheDir = Join-Path (Get-RepoRoot) 'tools\symbols' }
New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null

$pdbfetch = Find-Tool 'pdbfetch.exe'
if (-not $pdbfetch) {
    Write-Err "找不到 pdbfetch.exe, 先编译: powershell -ExecutionPolicy Bypass -File scripts\build.ps1"
    exit 1
}
Write-Step "pdbfetch: $pdbfetch"
Write-Step "符号缓存目录: $CacheDir"

$targets = @()
if ($TargetExe) { $targets += (Resolve-Path $TargetExe).Path }

if (-not $SkipPreset -and -not $VerifyOnly) {
    Write-Ok "抓取预置的系统模块符号 (ntdll/kernel32/kernelbase/ucrtbase/vcruntime140/msvcp140/win32u/combase/verifier)"
    & $pdbfetch --preset --fetch --cache $CacheDir
    if ($LASTEXITCODE -ne 0) { Write-Warn ("pdbfetch 预置抓取返回 " + $LASTEXITCODE) }
}

if ($targets.Count -gt 0) {
    if ($VerifyOnly) {
        Write-Step ("校验本地缓存能否解析: " + ($targets -join ', '))
        & $pdbfetch --cache $CacheDir --verify @targets
    } else {
        Write-Step ("抓取目标符号: " + ($targets -join ', '))
        & $pdbfetch --fetch @targets --cache $CacheDir
    }
    if ($LASTEXITCODE -ne 0) { Write-Warn ("pdbfetch 返回 " + $LASTEXITCODE) }
}

Write-Step "缓存内容概览"
Get-ChildItem $CacheDir -Recurse -File -ErrorAction SilentlyContinue |
    Sort-Object Length -Descending | Select-Object -First 15 |
    ForEach-Object {
        Write-Host ("    " + (Format-Bytes $_.Length).PadRight(12) + " " + $_.FullName.Substring($CacheDir.Length + 1))
    }

Write-Ok "把 '$CacheDir' 整个目录拷到离线机"
Write-Ok ("离线机调试器符号路径: set _NT_SYMBOL_PATH=" + $CacheDir)
Write-Ok "        (纯本地目录, 不带任何 srv* 元素 -> 离线机绝不联网)" 
