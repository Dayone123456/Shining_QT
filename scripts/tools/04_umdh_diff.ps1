# =============================================================================
# 04_umdh_diff.ps1 —— UMDH 堆快照: 注册 +ust -> 采两次日志 -> 官方比较 + 本地栈聚合 (P1)
#
# 官方语法 (依据 Microsoft Learn《Using UMDH to Find a User-Mode Memory Leak》
# 与《Analyzing a Running Process》):
#   umdh -p:PID -f:LogFile          抓一份文本日志
#   umdh log1.txt log2.txt          比较两份日志 (官方自带的差分)
#   gflags /i ImageFile +ust        开启"用户模式栈回溯数据库" (必须先做, 否则日志里没有栈)
#
# 重要纠错 (与常见说法不符):
#   * 没有 .ump 二进制转储格式, -f 直接产出文本
#   * 没有 -o 选项
#   * 参数是冒号形式: -p:1234 -f:log.txt, 不是空格形式
#   * 没有单独的 ust.exe; 官方方式就是 gflags /i <映像> +ust
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\04_umdh_diff.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
#   powershell -ExecutionPolicy Bypass -File scripts\tools\04_umdh_diff.ps1 -TargetPid 12345 -DurationSec 20
# =============================================================================
param(
    [string]$TargetExe = "",
    [int]$TargetPid = 0,
    [string]$ProcessName = "",
    [int]$DurationSec = 20,
    [string]$OutDir = "",
    [switch]$KeepUst,
    [switch]$SkipUst
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$umdh = Find-Tool 'umdh.exe'
$gflags = Find-Tool 'gflags.exe'
if (-not $umdh) {
    Write-Err "找不到 umdh.exe, 需要安装 Debugging Tools for Windows"
    Write-Err "参考 docs/runbooks/04-umdh-gflags-ust.md"
    exit 1
}
if (-not (Test-Admin)) {
    Write-Err "UMDH 需要管理员权限 (要读别的进程的堆, gflags 还要写 IFEO 注册表项)"
    exit 2
}
if (-not $OutDir) { $OutDir = New-ResultDir 'umdh' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'

# ---- 启动或附加 ----
$started = $null
if ($TargetPid -gt 0) {
    $pid0 = $TargetPid
    Write-Step "附加到已有进程 PID $pid0"
} else {
    if (-not $TargetExe) { $TargetExe = Join-Path (Get-RepoRoot) 'build\bin\multipage_harness.exe' }
    if (-not (Test-Path $TargetExe)) { Write-Err "找不到 $TargetExe"; exit 1 }
    $exe = (Resolve-Path $TargetExe).Path
    Write-Step ("启动 " + $exe)
    $started = Start-Process -FilePath $exe -PassThru
    $pid0 = $started.Id
    Start-Sleep -Seconds 2
    Write-Ok ("PID = " + $pid0)
}
$pid0 = Resolve-TargetPid -TargetPid $pid0 -ProcessName $ProcessName

# ---- 开启用户模式栈回溯数据库 (+ust) ----
# 没有 ust.exe; 官方方式: gflags /i <映像名> +ust
# 只对新启动的进程实例生效, 所以必须"注册 -> 重启 -> 再采"
if (-not $SkipUst) {
    if (-not $gflags) {
        Write-Err "找不到 gflags.exe —— 没有它就没法开 +ust, UMDH 日志里不会有调用栈"
        exit 3
    }
    $targetExePath = $exe
    if (-not $targetExePath) {
        $targetExePath = (Get-Process -Id $pid0).Path
    }
    Write-Step ("gflags /i " + $targetExePath + " +ust")
    & $gflags /i $targetExePath +ust
    if ($LASTEXITCODE -ne 0) { Write-Warn ("gflags 返回 " + $LASTEXITCODE) }
    Write-Ok "+ust 已注册 (只对新启动的进程实例生效)"

    if ($started) {
        Write-Step "重启目标程序让 +ust 生效"
        Stop-TargetProcess -TargetPid $pid0 -Force
        Start-Sleep -Seconds 2
        $started = Start-Process -FilePath $exe -PassThru
        $pid0 = $started.Id
        Start-Sleep -Seconds 3
        Write-Ok ("新 PID = " + $pid0)
    } else {
        Write-Warn "附加已有进程时无法重启, +ust 不会生效; 请改用 -TargetExe 让脚本自己启动"
    }
}

# ---- 第一次日志 ----
$logA = Join-Path $OutDir ("logA_" + $stamp + ".txt")
Write-Step "第一次 UMDH 日志 -> $logA"
& $umdh ("-p:" + $pid0) ("-f:" + $logA)
if ($LASTEXITCODE -ne 0) { Write-Err ("umdh 返回 " + $LASTEXITCODE); exit 4 }
if (-not (Test-Path $logA)) { Write-Err "UMDH 日志没生成"; exit 5 }
Write-Ok ("日志 A: " + $logA + "  (" + (Format-Bytes (Get-Item $logA).Length) + ")")

# ---- 等一段时间 ----
Write-Step ("等待 " + $DurationSec + " 秒, 让泄漏继续累积")
Start-Sleep -Seconds $DurationSec

# ---- 第二次日志 ----
$logB = Join-Path $OutDir ("logB_" + $stamp + ".txt")
Write-Step "第二次 UMDH 日志 -> $logB"
& $umdh ("-p:" + $pid0) ("-f:" + $logB)
if ($LASTEXITCODE -ne 0) { Write-Err ("umdh 返回 " + $LASTEXITCODE); exit 6 }
Write-Ok ("日志 B: " + $logB)

# ---- 官方自带的比较 ----
Write-Step "官方比较: umdh logA logB"
$cmp = Join-Path $OutDir ("compare_" + $stamp + ".txt")
& $umdh $logA $logB 2>&1 | Tee-Object -FilePath $cmp | Select-Object -First 30 |
    ForEach-Object { Write-Host ("    " + $_) }
if (Test-Path $cmp) {
    Write-Ok ("官方差分: " + $cmp)
    Write-Host "    官方输出格式: '+ <字节数> (...) <n> allocs <BackTraceID>'"
    Write-Host "    找增长最多的 BackTraceID, 再回日志 B 里搜这个 ID 看完整栈"
}

# ---- 本地聚合 (把 BackTrace 归并成模块/函数) ----
Write-Step "本地按调用栈聚合 (scripts/tools/umdh_stack_diff.py)"
$md = Join-Path $OutDir ("umdh_diff_" + $stamp + ".md")
$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
    Write-Warn "没找到 python, 跳过自动聚合"
} else {
    & python (Join-Path (Get-RepoRoot) 'scripts\tools\umdh_stack_diff.py') $logA $logB --md $md --top 40 --quiet
    if (Test-Path $md) {
        Write-Ok ("报表: " + $md)
        Get-Content $md -TotalCount 50 -Encoding UTF8 | ForEach-Object { Write-Host $_ }
    }
}

# ---- 清理 ----
if ($started) { Stop-TargetProcess -TargetPid $pid0 -Force }
if ($gflags -and $targetExePath -and -not $KeepUst) {
    Write-Step "清除 +ust: gflags /i <exe> -ust"
    & $gflags /i $targetExePath -ust 2>&1 | ForEach-Object { Write-Host ("    " + $_) }
}
Write-Host ""
Write-Host "判读要点:" -ForegroundColor Cyan
Write-Host "  * 只关心两次日志之间'增长的分配点', 那是这轮窗口内新分配又没释放的"
Write-Host "  * 栈顶通常是 malloc/operator new, 真正有用的是第 2 层往下的业务帧"
Write-Host "  * UMDH 只管堆, 看不到裸 VirtualAlloc 的大块 —— 那是 WPR/ETW 与 memvad 的地盘"
Write-Host "  * +ust 会显著拖慢目标程序, 采完务必 gflags /i <exe> -ust 清掉"
