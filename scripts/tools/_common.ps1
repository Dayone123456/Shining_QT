# =============================================================================
# _common.ps1 —— 内存追踪脚本的公共辅助函数
#
# 用法: 在各脚本开头 dot-source:
#   . (Join-Path $PSScriptRoot '_common.ps1')
#
# 约束:
#   * 面向 Windows PowerShell 5.1, 不使用 && 与三元运算符
#   * 本文件必须存为 UTF-8 with BOM —— 否则 PS 5.1 按 ANSI(GBK) 读取,
#     中文注释里的字节可能造成续行, 把后面的语句吞掉
# =============================================================================

function Get-RepoRoot {
    # scripts/tools/_common.ps1 -> 上两级是仓库根
    return (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
}

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Find-Tool {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [string[]]$ExtraDirs = @()
    )
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $dirs = @()
    $dirs += $ExtraDirs
    $dirs += (Join-Path (Get-RepoRoot) 'build\bin')
    $dirs += (Join-Path (Get-RepoRoot) 'tools\thirdparty')
    $dirs += (Join-Path (Get-RepoRoot) 'tools\thirdparty\sysinternals')
    $dirs += (Join-Path (Get-RepoRoot) 'tools\thirdparty\perfview')
    $dirs += 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64'
    $dirs += 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags'
    foreach ($d in $dirs) {
        if (-not $d) { continue }
        if (-not (Test-Path $d)) { continue }
        $p = Join-Path $d $Name
        if (Test-Path $p) { return $p }
        $hit = Get-ChildItem $d -Filter $Name -Recurse -ErrorAction SilentlyContinue |
               Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

# 在 Windows Kits 里按版本号找工具 (tracefmt.exe / tracelog.exe / tracelog.exe ...)
#
# 坑: Kits\bin 下面除了版本号目录, 还有 'x64' / 'x86' / 'arm' / 'arm64' 等架构子目录。
# 直接对目录名做 [version] 转换会抛:
#   Cannot convert value "x64" to type "System.Version"
# 所以必须先过滤出形如 10.0.26100.0 的版本目录, 再排序, 然后进架构子目录找。
function Find-KitTool {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$KitRoot = 'C:\Program Files (x86)\Windows Kits\10'
    )
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $binRoot = Join-Path $KitRoot 'bin'
    if (-not (Test-Path $binRoot)) { return $null }

    $kitDirs = @(Get-ChildItem $binRoot -Directory -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -match '^\d+(\.\d+)*$' } |
                 Sort-Object { [version]$_.Name } -Descending)

    foreach ($d in $kitDirs) {
        # 常见布局: <ver>\x64\<tool>.exe
        foreach ($arch in @('x64', 'x86', 'arm64')) {
            $p = Join-Path (Join-Path $d.FullName $arch) $Name
            if (Test-Path $p) { return $p }
        }
        # 少数版本直接放在 <ver>\ 下
        $p = Join-Path $d.FullName $Name
        if (Test-Path $p) { return $p }
    }
    return $null
}

# 确保 Qt 运行库在 PATH 上。
# 正常情况下 scripts\build.ps1 已经用 windeployqt 把 Qt DLL + QML 模块部署到
# build\bin\, harness 不需要 PATH 也能跑。
# 但如果有人绕过 build.ps1 编译, 或者换了 Qt 安装目录, 就会出现
#   0xC0000135 STATUS_DLL_NOT_FOUND —— 进程静默退出, 一行输出都没有, 极难排查。
# 这个函数做兜底: 找到就加进 PATH, 找不到就给出明确警告。
function Ensure-QtOnPath {
    param(
        [string]$QtBin = 'D:\Qt\6.8.3\msvc2022_64\bin',
        [string]$ExeDir = ''
    )
    $dirs = @($env:PATH -split ';')
    if ($dirs -contains $QtBin) { return $env:PATH }
    # exe 旁边已经部署好 Qt DLL 时不需要动 PATH
    if ($ExeDir) {
        $deployed = @(Get-ChildItem $ExeDir -Filter 'Qt6Core.dll' -ErrorAction SilentlyContinue)
        if ($deployed.Count -gt 0) { return $env:PATH }
    }
    if (Test-Path $QtBin) {
        $env:PATH = $QtBin + ';' + $env:PATH
        Write-Warn ("已把 Qt 运行库目录加入 PATH: " + $QtBin)
        return $env:PATH
    }
    Write-Warn ("找不到 Qt 运行库目录: " + $QtBin + " —— Qt 程序会以 0xC0000135 静默退出")
    return $env:PATH
}

function Write-Step { param([string]$Text) Write-Host ("==> " + $Text) -ForegroundColor Cyan }
function Write-Ok   { param([string]$Text) Write-Host ("    [OK] " + $Text) -ForegroundColor Green }
function Write-Warn { param([string]$Text) Write-Host ("    [!]  " + $Text) -ForegroundColor Yellow }
function Write-Err  { param([string]$Text) Write-Host ("    [X]  " + $Text) -ForegroundColor Red }

function New-ResultDir {
    param([string]$Name)
    $dir = Join-Path (Get-RepoRoot) ("results\" + $Name)
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    return $dir
}

# 注意: 不能把参数命名为 $Pid / $PID —— 那是 PowerShell 只读自动变量
function Resolve-TargetPid {
    param(
        [int]$TargetPid = 0,
        [string]$ProcessName = ''
    )
    if ($TargetPid -gt 0) { return $TargetPid }
    if (-not $ProcessName) { throw "必须指定 -TargetPid 或 -ProcessName" }
    $procs = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
    if ($procs.Count -eq 0) { throw ("找不到进程: " + $ProcessName) }
    if ($procs.Count -gt 1) {
        Write-Warn ("有 " + $procs.Count + " 个同名进程, 取第一个 PID " + $procs[0].Id)
    }
    return $procs[0].Id
}

# 离线符号路径。
# 依据官方《Symbol Path》文档, 当前的合法写法是:
#   C:\Dir                      纯本地目录 (完全离线)
#   srv*C:\cache*https://...    在线取符号并缓存到本地
#   cache*C:\Dir;...             缓存到指定目录
# 注意: 流传的 "srvCache*" 前缀在当前官方文档里已不存在, 不要用。
# 离线机一律用纯本地目录, 不写任何 srv* 元素, 保证完全不联网。
function Set-SymbolPathEnv {
    param([string]$SymbolDir = '')
    if (-not $SymbolDir) { $SymbolDir = Join-Path (Get-RepoRoot) 'tools\symbols' }
    $env:_NT_SYMBOL_PATH = $SymbolDir
    return $env:_NT_SYMBOL_PATH
}

function Get-SymbolDir {
    param([string]$SymbolDir = '')
    if (-not $SymbolDir) { $SymbolDir = Join-Path (Get-RepoRoot) 'tools\symbols' }
    return $SymbolDir
}

function Format-Bytes {
    param([double]$Bytes)
    if ($Bytes -ge 1GB) { return ("{0:N2} GB" -f ($Bytes / 1GB)) }
    if ($Bytes -ge 1MB) { return ("{0:N2} MB" -f ($Bytes / 1MB)) }
    if ($Bytes -ge 1KB) { return ("{0:N2} KB" -f ($Bytes / 1KB)) }
    return ("{0} B" -f $Bytes)
}

# 读进程当前的提交量 (PrivateUsage), 用于"这一步到底涨了多少"的对照
function Get-ProcessCommit {
    param([int]$TargetPid)
    try {
        $p = Get-Process -Id $TargetPid -ErrorAction Stop
        return [double]$p.PrivateMemorySize64
    } catch {
        return -1
    }
}

function Stop-TargetProcess {
    param([int]$TargetPid, [switch]$Force)
    if ($TargetPid -le 0) { return }
    try {
        $p = Get-Process -Id $TargetPid -ErrorAction Stop
        if ($Force) { Stop-Process -Id $TargetPid -Force -ErrorAction SilentlyContinue }
        else { $p.CloseMainWindow() | Out-Null }
    } catch {
        Write-Warn ("目标进程 " + $TargetPid + " 已退出")
    }
}
