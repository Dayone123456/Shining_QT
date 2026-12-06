# =============================================================================
# 06_appverifier_pmm.ps1 —— Application Verifier 运行时检查 + 进程内存监控家族 (P2)
#
# 官方语法 (依据 Microsoft Learn《Application Verifier — Testing Applications》):
#   appverif /verify TARGET [/faults [PROBABILITY [TIMEOUT [DLL ...]]]]
#   appverif -enable  LAYER ... -for TARGET ...
#   appverif -disable LAYER ... -for TARGET ...
#   appverif -query   LAYER ... -for TARGET ...
#   appverif /n TARGET            删除该目标的全部设置
#   appverif -logtofile {enable|disable}
#
# 重要纠错:
#   * 官方可执行文件名是 appverif.exe (不是 appverifier.exe)
#   * 动词是 -enable / -disable / -query, 参数是 LAYER -for TARGET
#   * 不能对运行中的进程启用, 必须先配置再启动程序
#   * 日志目录: %USERPROFILE%\AppVerifierLogs (二进制格式, 可转 XML)
#
# 关于 "PMM":
#   微软官方工具清单里没有叫 "PMM" 的内存调试工具 (已逐项核对 Learn 的
#   《Event Tracing Tools》《Tools Included in Debugging Tools for Windows》
#   与《Application Verifier》)。本工程把 PMM 理解为"进程内存监控家族"的统称:
#     ProcMon / ProcMon64   进程与内存分配事件流
#     procexp64.exe         进程信息 + 内存分类 + 句柄
#     VMMap                 地址视角的内存分布 (见 03_vmmap_diff.ps1)
#   如果你指的是别的内部缩写, 见 docs/runbooks/06-appverifier-pmm.md 的对照表。
#
# 前置条件: 管理员权限 (AppVerifier 写 IFEO 注册表项)
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 -TargetExe .\build\bin\multipage_harness.exe -Enable Heaps,Locks
#   powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 -TargetExe .\build\bin\multipage_harness.exe -Show
#   powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 -TargetExe .\build\bin\multipage_harness.exe -Disable
#   powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 -ProcMon -DurationSec 20
# =============================================================================
param(
    [string]$TargetExe = "",
    [string[]]$Enable = @(),
    [string[]]$Disable = @(),
    [int]$DurationSec = 20,
    [string]$OutDir = "",
    [switch]$Show,
    [switch]$ProcMon,
    [switch]$Verify
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$appverif = Find-Tool 'appverif.exe'
if (-not $appverif) { $appverif = Find-Tool 'appverifier.exe' }
if (-not $OutDir) { $OutDir = New-ResultDir 'appverifier' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# ---------------- ProcMon: 内存事件流 ----------------
if ($ProcMon) {
    $pm = Find-Tool 'Procmon64.exe'
    if (-not $pm) { $pm = Find-Tool 'Procmon.exe' }
    if (-not $pm) {
        Write-Err "找不到 ProcMon, 需要先跑 tools\setup\fetch_tools.ps1"
        exit 1
    }
    if (-not (Test-Admin)) { Write-Err "ProcMon 采内核事件需要管理员"; exit 2 }
    $pmLog = Join-Path $OutDir ("procmon_" + (Get-Date -Format 'yyyyMMdd_HHmmss') + ".pmc")
    Write-Step "ProcMon 采集 $DurationSec 秒 -> $pmLog"
    & $pm /AcceptEula /Quiet /Minimized /BackingFile $pmLog 2>&1 | Select-Object -First 6 |
        ForEach-Object { Write-Host ("    " + $_) }
    Start-Sleep -Seconds 2
    Write-Step "停止采集"
    & $pm /Terminate 2>&1 | Out-Null
    if (Test-Path $pmLog) {
        Write-Ok ("ProcMon 日志: " + $pmLog + "  (" + (Format-Bytes (Get-Item $pmLog).Length) + ")")
        Write-Host "    用 Procmon.exe 打开这个 .pmc, 过滤 操作=VirtualAlloc, 就能看到分配调用栈"
    } else {
        Write-Warn "ProcMon 没产出 .pmc, 检查权限"
    }
    exit 0
}

if (-not $appverif) {
    Write-Err "找不到 appverif.exe, 需要安装 Windows SDK (Application Verifier)"
    Write-Err "参考 docs/runbooks/06-appverifier-pmm.md"
    exit 1
}
if (-not (Test-Admin)) {
    Write-Err "Application Verifier 需要管理员权限 (非管理员下 appverif.exe /? 会直接报 'requires elevation')"
    exit 2
}

# ---------------- 自查工具支持的层与开关 ----------------
Write-Step "appverif 自身帮助 (以此为准)"
$helpOut = & $appverif /? 2>&1
$helpOut | Select-Object -First 45 | ForEach-Object { Write-Host ("    " + $_) }

if (-not $TargetExe) {
    Write-Host ""
    Write-Host "当前可用验证层与开关 (从上面的帮助里读)" -ForegroundColor Cyan
    exit 0
}

$exe = (Resolve-Path $TargetExe).Path
Write-Step "目标: $exe"

if ($Show) {
    Write-Step "查询当前设置: appverif -query Heaps -for <exe>"
    & $appverif -query Heaps -for $exe 2>&1 | ForEach-Object { Write-Host ("    " + $_) }
    exit 0
}

if ($Enable.Count -gt 0) {
    $v = ($Enable -join ' ')
    Write-Step ("启用验证层: " + $v)
    & $appverif -enable $v -for $exe 2>&1 | ForEach-Object { Write-Host ("    " + $_) }
    if ($LASTEXITCODE -ne 0) { Write-Warn ("返回 " + $LASTEXITCODE) }
    Write-Ok "已启用, 下次启动目标程序时生效 (设置一直保留直到显式删除)"
    Write-Host "  * 日志目录: %USERPROFILE%\AppVerifierLogs (二进制, 可转 XML)"
    Write-Host "  * 官方页面上点名的层: Basics / Heaps / Locks / Low Resource Simulation"
    Write-Host "  * 建议在调试器下跑目标程序, 出错会中断到调试器并给出分配栈"
    exit 0
}

if ($Disable.Count -gt 0) {
    $v = ($Disable -join ' ')
    Write-Step ("关闭验证层: " + $v)
    & $appverif -disable $v -for $exe 2>&1 | ForEach-Object { Write-Host ("    " + $_) }
    Write-Ok "已关闭"
    exit 0
}

if ($Verify) {
    Write-Step "一次性验证运行: appverif /verify <exe>"
    & $appverif /verify $exe 2>&1 | ForEach-Object { Write-Host ("    " + $_) }
    exit 0
}

Write-Warn "没有指定动作。可用: -Enable / -Disable / -Show / -Verify / -ProcMon"
Write-Host ""
Write-Host "清理 (官方推荐的用完清理):  appverif /n <exe>" -ForegroundColor Cyan
Write-Host ""
Write-Host "判读要点:" -ForegroundColor Cyan
Write-Host "  * AppVerifier 报的是 '用错了', 不是 '用多了'"
Write-Host "  * Heaps 层报的越界写会给出分配点调用栈 —— 这是最有价值的一条"
Write-Host "  * 完整页堆会放大提交量数倍, 属正常现象"
Write-Host "  * 用完务必 -Disable 或 appverif /n <exe>, 否则长期拖慢程序"
