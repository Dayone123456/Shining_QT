# =============================================================================
# 08_pageheap.ps1 —— 用 gflags 给目标程序开关 PageHeap (含完整页堆) (P3 补充手段)
#
# 官方语法 (依据 Microsoft Learn《GFlags Commands》与《Using PageHeap》):
#   gflags /i ImageFile +hpa              给映像开启标准 PageHeap
#   gflags /i ImageFile -hpa              关闭
#   gflags /p /enable ImageFile /full     开启完整页堆 (Full PageHeap)
#   gflags /p /disable ImageFile          关闭完整页堆
#   gflags /i ImageFile +ust              开启用户模式栈回溯数据库 (UMDH 用)
#
# 重要纠错 (与常见说法不符):
#   * "/p <exe> +hpa" 不是有效写法。/p 是"页堆选项组", /i 才是"映像级标志"。
#   * gflags 不带参数运行会打开图形界面。
#
# PageHeap 回答的是"内存写坏了", 不是"内存多了":
#   完整页堆会在每个堆块前后加不可访问的哨兵页, 越界写立刻变成访问违例,
#   崩溃信息里带分配点调用栈。对 QML 图片缓存写越界这类问题是决定性证据。
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 -TargetExe .\build\bin\multipage_harness.exe
#   powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 -TargetExe .\build\bin\multipage_harness.exe -Full
#   powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 -TargetExe .\build\bin\multipage_harness.exe -Show
#   powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 -TargetExe .\build\bin\multipage_harness.exe -Disable
# =============================================================================
param(
    [Parameter(Mandatory = $true)][string]$TargetExe,
    [switch]$Full,
    [switch]$Disable,
    [switch]$Show
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$gflags = Find-Tool 'gflags.exe'
if (-not $gflags) {
    Write-Err "找不到 gflags.exe, 需要安装 Debugging Tools for Windows"
    Write-Err "参考 docs/runbooks/08-pageheap-verifier.md"
    exit 1
}
if (-not (Test-Admin)) {
    Write-Err "gflags 要写 HKLM\Image File Execution Options, 必须以管理员身份运行"
    exit 2
}

$exe = (Resolve-Path $TargetExe).Path
Write-Step "gflags : $gflags"
Write-Step "目标   : $exe"

$ifeo = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\" +
        [IO.Path]::GetFileName($exe)
Write-Step "注册表 : $ifeo"

if ($Show) {
    Write-Step "当前 IFEO 值"
    if (Test-Path $ifeo) {
        Get-ItemProperty $ifeo | Format-List | Out-String -Width 200 | Write-Host
    } else {
        Write-Host "(该 exe 没有 IFEO 项, 说明没开过 PageHeap/ust)" -ForegroundColor Yellow
    }
    exit 0
}

if ($Disable) {
    Write-Step "关闭 PageHeap"
    & $gflags /p /disable $exe
    if ($LASTEXITCODE -ne 0) { Write-Warn ("gflags 返回 " + $LASTEXITCODE) }
    & $gflags /i $exe -hpa
    if ($LASTEXITCODE -ne 0) { Write-Warn ("gflags 返回 " + $LASTEXITCODE) }
    Write-Ok "已关闭 (两种页堆都清了)"
    exit 0
}

if ($Full) {
    Write-Step "开启完整页堆 (Full PageHeap)"
    & $gflags /p /enable $exe /full
    if ($LASTEXITCODE -ne 0) { Write-Err ("gflags 返回 " + $LASTEXITCODE); exit 1 }
    Write-Ok "已开启完整页堆。下次启动该 exe 生效"
    Write-Host "  * 越界写会立刻触碰哨兵页 -> 访问违例, 崩溃时带分配点调用栈"
    Write-Host "  * 应用自己会在 stdout/stderr 打印 'page heap enabled with flags (full traces)'"
    Write-Host "  * 完整页堆会把提交量放大数倍 (每个堆块多占一整页), 属正常现象"
} else {
    Write-Step "开启标准 PageHeap"
    & $gflags /i $exe +hpa
    if ($LASTEXITCODE -ne 0) { Write-Err ("gflags 返回 " + $LASTEXITCODE); exit 1 }
    Write-Ok "已开启标准页堆。下次启动该 exe 生效"
    Write-Host "  * 标准页堆在释放时才检查尾部填充模式, 越界写不一定立刻崩"
    Write-Host "  * 要立刻崩并拿到调用栈, 用 -Full"
}

Write-Host ""
Write-Host "判读要点:" -ForegroundColor Cyan
Write-Host "  * 违规写在调试器下会中断到调试器 (VERIFIER STOP ... corrupted suffix pattern)"
Write-Host "  * 没有调试器时, 标准/完整页堆的越界写最终表现为应用崩溃, 记录在"
Write-Host "    事件查看器 -> 应用程序日志 (Application), 来源 'Application Error' / WER"
Write-Host "  * PageHeap 只作用于 Windows 堆 (ntdll heap), 对裸 VirtualAlloc 无效"
Write-Host "  * 用完务必 -Disable, 否则长期拖慢程序并放大内存占用"
Write-Host "  * 与 UMDH 的 +ust 是不同标志位, 可以共存, 但开销叠加, 建议分两次跑"
