# =============================================================================
# 09_memtrack_capture.ps1 —— 自研分配点归因 (memtrack) 的采集封装
#
# 两种接入方式:
#   1) 注入模式 (默认): 启动目标程序 -> 注入 MemTrack.dll -> 采集 -> 停掉落盘
#      适合真实项目: 目标程序不需要重新编译
#   2) 静态模式 (-Static): 目标程序链接了 MemTrack.lib (harness 支持),
#      由目标程序自己的 MEMTRACK_AUTOSTART=1 触发记录
#
# 用法 (单行):
#   powershell -ExecutionPolicy Bypass -File scripts\tools\09_memtrack_capture.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
#   powershell -ExecutionPolicy Bypass -File scripts\tools\09_memtrack_capture.ps1 -TargetPid 12345 -DurationSec 20
# =============================================================================
param(
    [string]$TargetExe = "",
    [int]$TargetPid = 0,
    [string]$ProcessName = "",
    [string[]]$ExeArgs = @(),
    [int]$DurationSec = 20,
    [int]$MinBytes = 1048576,
    [string]$OutDir = "",
    [string]$SymbolDir = "",
    [switch]$Static,
    [switch]$KeepRunning
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$injector = Find-Tool 'memtrack_inject.exe'
$dll = Find-Tool 'MemTrack.dll'
if (-not $injector -or -not $dll) {
    Write-Err "找不到 memtrack_inject.exe / MemTrack.dll, 先编译: scripts\build.ps1"
    exit 1
}
if (-not $OutDir) { $OutDir = New-ResultDir 'memtrack' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$symPath = Set-SymbolPathEnv -SymbolDir (Get-SymbolDir $SymbolDir)
Write-Step "注入器 : $injector"
Write-Step "DLL    : $dll"
Write-Step "输出   : $OutDir"
Write-Step "符号   : $symPath"

$started = $null
if ($TargetPid -gt 0) {
    $pid0 = $TargetPid
    Write-Step "附加到已有进程 PID $pid0"
} else {
    if (-not $TargetExe) { $TargetExe = Join-Path (Get-RepoRoot) 'build\bin\multipage_harness.exe' }
    if (-not (Test-Path $TargetExe)) { Write-Err "找不到 $TargetExe"; exit 1 }
    $exe = (Resolve-Path $TargetExe).Path
    Write-Step ("启动 " + $exe + " " + ($ExeArgs -join ' '))
    if ($ExeArgs.Count -gt 0) {
        $started = Start-Process -FilePath $exe -ArgumentList $ExeArgs -PassThru
    } else {
        $started = Start-Process -FilePath $exe -PassThru
    }
    $pid0 = $started.Id
    Start-Sleep -Seconds 2
    Write-Ok ("PID = " + $pid0)
}
$pid0 = Resolve-TargetPid -TargetPid $pid0 -ProcessName $ProcessName

$commit0 = Get-ProcessCommit -TargetPid $pid0
Write-Step ("采集前提交量: " + (Format-Bytes $commit0))

if ($Static) {
    Write-Step "静态模式: 目标程序需自带 MemTrack.lib 并设置 MEMTRACK_AUTOSTART=1"
    Write-Warn "静态模式的记录由目标程序自己开启, 本脚本只负责等待与收集产物"
} else {
    Write-Step "注入 MemTrack.dll 并开始记录"
    $out = & $injector $pid0 $dll 2>&1
    $out | ForEach-Object { Write-Host ("    " + $_) }
    if ($LASTEXITCODE -ne 0) {
        Write-Err "注入失败"
        if (-not $KeepRunning -and $started) { Stop-TargetProcess -TargetPid $pid0 -Force }
        exit 3
    }
}

Write-Step ("采集 " + $DurationSec + " 秒, 每秒看一次提交量")
for ($i = 1; $i -le $DurationSec; $i++) {
    Start-Sleep -Seconds 1
    $c = Get-ProcessCommit -TargetPid $pid0
    if ($c -lt 0) { Write-Warn "目标进程已退出"; break }
    Write-Host ("    [" + $i.ToString().PadLeft(3) + "s] 提交 " + (Format-Bytes $c))
}

if (-not $Static) {
    Write-Step "停止记录并落盘"
    & $injector $pid0 --stop | ForEach-Object { Write-Host ("    " + $_) }
    Start-Sleep -Seconds 2
}

$commit1 = Get-ProcessCommit -TargetPid $pid0
if ($commit1 -gt 0) {
    Write-Step ("采集后提交量: " + (Format-Bytes $commit1) +
                " (净增 " + (Format-Bytes ($commit1 - $commit0)) + ")")
}

$dllDir = Split-Path -Parent $dll
$candidates = @(Get-ChildItem $dllDir -Filter 'memtrack-*.json' -ErrorAction SilentlyContinue)
if ($candidates.Count -eq 0) {
    $candidates = @(Get-ChildItem $OutDir -Filter '*.json' -ErrorAction SilentlyContinue)
}
foreach ($c in $candidates) {
    $dst = Join-Path $OutDir $c.Name
    if ($c.FullName -ne $dst) { Copy-Item $c.FullName $dst -Force }
    Write-Ok ("报告: " + $dst)
}

if (-not $KeepRunning -and $started) {
    Write-Step "关闭目标程序"
    Stop-TargetProcess -TargetPid $pid0 -Force
}
Write-Ok "完成。下一步: python scripts\analyze_alloc_trace.py <报告.json> --md <报表.md>"
