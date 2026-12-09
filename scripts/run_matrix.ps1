# 批量运行 QML 页面内存测试矩阵
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\run_matrix.ps1
# 交换链对照：先跑离屏矩阵到 <OutDir>，再以相同参数加 -ShowWindow 跑到
# <OutDir>\swapchain 并另设 -ReportPath，最后用 build_report.py --results <OutDir> 汇总两批。
#
# 需要先完成 CMake 配置 + 编译 (见 README)。
param(
    [string]$Exe = "build\bin\qml_memory_test.exe",
    [string]$OutDir = "results",
    [int]$Cycles = 3,
    [int]$SettleMs = 200,
    [int]$Warmup = 1,
    [string]$QtBin = "D:\Qt\6.8.3\msvc2022_64\bin",
    [string]$ReportPath = "docs\qml-memory-report.md",
    [switch]$ShowWindow
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exePath = Join-Path $root $Exe
$outPath = if ([IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $root $OutDir }
if (-not [IO.Path]::IsPathRooted($ReportPath)) { $ReportPath = Join-Path $root $ReportPath }

if (-not (Test-Path $exePath)) {
    Write-Error "找不到可执行文件: $exePath (请先编译)"
}

New-Item -ItemType Directory -Force -Path $outPath | Out-Null

# Qt 运行库必须在 PATH 里
if (Test-Path $QtBin) { $env:PATH = $QtBin + ';' + $env:PATH }

# platform / rhi / render-loop / kind
$combos = @(
    @{ platform = 'offscreen'; rhi = 'software'; loop = 'basic';    kind = 'view' },
    @{ platform = 'offscreen'; rhi = 'software'; loop = 'threaded'; kind = 'view' },
    @{ platform = 'windows';   rhi = 'd3d11';   loop = 'threaded'; kind = 'view' },
    @{ platform = 'windows';   rhi = 'd3d11';   loop = 'basic';    kind = 'view' },
    @{ platform = 'offscreen'; rhi = 'software'; loop = 'basic';    kind = 'engine' },
    @{ platform = 'windows';   rhi = 'd3d11';   loop = 'threaded'; kind = 'engine' },
    @{ platform = 'offscreen'; rhi = 'software'; loop = 'basic';    kind = 'component' }
)

$failedConfigs = @()
$completedFiles = @()
foreach ($c in $combos) {
    $tag = "{0}_{1}_{2}_{3}" -f $c.kind, $c.platform, $c.rhi, $c.loop
    $json = Join-Path $outPath "$tag.json"
    $md = Join-Path $outPath "$tag.md"
    $log = Join-Path $outPath "$tag.log"
    Write-Host "=== 运行 $tag ===" -ForegroundColor Cyan

    $appArgs = @(
        '--platform', $c.platform,
        '--rhi', $c.rhi,
        '--render-loop', $c.loop,
        '--kind', $c.kind,
        '--warmup', $Warmup,
        '--cycles', $Cycles,
        '--settle-ms', $SettleMs,
        '--json', $json,
        '--markdown', $md
    )
    # 默认离屏渲染: 测量会反复创建/销毁 25 个窗口, 显示在桌面上会一直闪。
    # 加 -ShowWindow 才走真实交换链路径 (桌面应用窗口的真实成本, 见 docs/qml-memory-report.md)。
    if ($ShowWindow) { $appArgs += '--show-window' }

    & $exePath @appArgs *> $log

    if ($LASTEXITCODE -ne 0) {
        $failedConfigs += $tag
        Write-Warning "$tag 退出码 $LASTEXITCODE, 详见 $log"
    } else {
        $completedFiles += $json
    }
}

Write-Host "结果已输出到 $outPath" -ForegroundColor Green

if ($completedFiles.Count -eq 0) {
    throw ("没有成功配置，已保留原报告。失败配置：" + ($failedConfigs -join ", "))
}

$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $python) { $python = 'D:\Python3.10.11\python.exe' }
if (Test-Path $python) {
    & $python (Join-Path $root 'scripts\build_report.py') --results $outPath --out $ReportPath --files @completedFiles
    if ($LASTEXITCODE -ne 0) { throw "生成汇总报告失败" }
    Write-Host "报告已生成: $ReportPath" -ForegroundColor Green
}

if ($failedConfigs.Count) {
    throw ("以下配置失败，详见对应日志：" + ($failedConfigs -join ", "))
}
