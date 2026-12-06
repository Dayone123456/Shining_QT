# =============================================================================
# 01_windbg_heap_stats.ps1 —— 用 WinDbg/cdb 的 !heap 扩展给堆分配点排名 (P0)
#
# !heap -p -stats 能把"哪个调用点分配了多少"直接排成表, 是本清单里
# 成本最低、见效最快的一条。
#
# 前置条件:
#   * 安装 Debugging Tools for Windows (含 cdb.exe / windbg.exe)
#   * 管理员权限 (要读别的进程并开启堆跟踪)
#   * ntdll.pdb 在本地符号缓存里 (用 scripts\tools\00_fetch_symbols.ps1 抓)
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -TargetPid 12345
#   powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -ProcessName multipage_harness.exe
#   powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -TargetPid 12345 -Addr 0x000001F4C0000000
# =============================================================================
param(
    [int]$TargetPid = 0,
    [string]$ProcessName = "",
    [string]$SymbolDir = "",
    [string]$OutDir = "",
    [string]$Addr = "",
    [switch]$SkipAdminCheck
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$cdb = Find-Tool 'cdb.exe'
if (-not $cdb) { $cdb = Find-Tool 'windbg.exe' }
if (-not $cdb) {
    Write-Err "找不到 cdb.exe / windbg.exe, 需要安装 Debugging Tools for Windows"
    Write-Err "参考 docs/runbooks/01-ntdll-pdb-heap-stats.md"
    exit 1
}
if (-not $SkipAdminCheck -and -not (Test-Admin)) {
    Write-Err "附加到进程并开启堆跟踪需要管理员权限"
    exit 2
}

$pid0 = Resolve-TargetPid -TargetPid $TargetPid -ProcessName $ProcessName
if (-not $OutDir) { $OutDir = New-ResultDir 'windbg' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$sym = Set-SymbolPathEnv -SymbolDir (Get-SymbolDir $SymbolDir)
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$log = Join-Path $OutDir ("heap_" + $pid0 + "_" + $stamp + ".txt")

Write-Step "调试器 : $cdb"
Write-Step "目标   : PID $pid0"
Write-Step "符号   : $sym"
Write-Step "日志   : $log"

# 组装调试器命令串:
#   !heap -stat        堆使用统计 (核心)。
#                      注意: 官方没有 "!heap -p -stats" 这种写法 ——
#                      -p 是 page heap 选项组, 统计要用 -stat 或 -s。
#   !heap -x <addr>    找地址附近最近的堆块
#   !heap -p -a <addr> 完整页堆下的块详情 (需要目标启动前就开了 page heap)
#   qd                 退出并分离, 让目标进程继续跑
$cmds = '!heap -stat'
$cmds += '; !heap -s'
if ($Addr) {
    $cmds += '; !heap -x ' + $Addr
    $cmds += '; !heap -p -a ' + $Addr
}
$cmds += '; qd'

Write-Step ("调试器命令: " + $cmds)
Write-Host ""

& $cdb -sins -p $pid0 -y $sym -logo $log -c $cmds 2>&1 | ForEach-Object { Write-Host $_ }

Write-Host ""
if (Test-Path $log) {
    Write-Ok ("日志已写出: " + $log + "  (" + (Format-Bytes (Get-Item $log).Length) + ")")
    Write-Host ""
    Write-Host "---- 日志节选 (前 120 行) ----" -ForegroundColor Cyan
    Get-Content $log -TotalCount 120 | ForEach-Object { Write-Host $_ }
} else {
    Write-Warn "没有生成日志文件, 检查调试器是否被拦截"
}
