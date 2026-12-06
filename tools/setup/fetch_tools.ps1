# =============================================================================
# fetch_tools.ps1 —— 联网机执行一次, 把整套 Windows 内存追踪工具抓到本地
#
#   powershell -ExecutionPolicy Bypass -File tools\setup\fetch_tools.ps1
#   powershell -ExecutionPolicy Bypass -File tools\setup\fetch_tools.ps1 -Only sysinternals,perfview
#   powershell -ExecutionPolicy Bypass -File tools\setup\fetch_tools.ps1 -UpdateHash
#
# 抓完之后, 把 tools\thirdparty 和 tools\symbols 整个拷到离线机即可复用。
# 脚本是幂等的: 已经存在且哈希正确的文件会跳过。
# =============================================================================
param(
    [string]$CacheDir = "",
    [string[]]$Only = @(),
    [switch]$Force,
    [switch]$UpdateHash,
    [switch]$IncludeInstallers
)

$ErrorActionPreference = 'Stop'
$setupDir = Split-Path -Parent $PSScriptRoot
if (-not $CacheDir) { $CacheDir = Join-Path $setupDir 'thirdparty' }
$lockPath = Join-Path $PSScriptRoot 'tools.lock.json'
if (-not (Test-Path $lockPath)) { Write-Error "缺少 $lockPath" }

New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null
$downloadDir = Join-Path $CacheDir '_downloads'
New-Item -ItemType Directory -Force -Path $downloadDir | Out-Null

[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$lock = Get-Content $lockPath -Raw -Encoding UTF8 | ConvertFrom-Json

function Get-Sha256([string]$path) {
    (Get-FileHash -Algorithm SHA256 -Path $path).Hash.ToLower()
}

function Save-Lock() {
    $lock.updated = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
    $json = $lock | ConvertTo-Json -Depth 8
    [IO.File]::WriteAllText($lockPath, $json, (New-Object Text.UTF8Encoding $false))
}

Write-Host "缓存目录: $CacheDir" -ForegroundColor Cyan
Write-Host "锁定文件: $lockPath" -ForegroundColor Cyan
Write-Host ""

$results = @()

foreach ($tool in $lock.tools) {
    if ($Only.Count -gt 0 -and ($Only -notcontains $tool.id)) { continue }

    Write-Host "=== $($tool.id): $($tool.name) ===" -ForegroundColor Yellow
    Write-Host "  用途: $($tool.purpose)"

    if ($tool.kind -eq 'installer') {
        Write-Host "  类型: 安装器类 (需要管理员, 体积大, 建议在联网机上安装好再把符号/工具拷走)"
        Write-Host "  下载: $($tool.url)"
        Write-Host "  安装: $($tool.installCommand)"
        if ($IncludeInstallers -and $tool.bootstrapper) {
            $dst = Join-Path $downloadDir $tool.bootstrapper
            Write-Host "  下载 bootstrapper -> $dst"
            Invoke-WebRequest -Uri $tool.url -OutFile $dst -UseBasicParsing
            Write-Host "  请以管理员身份执行: $dst $($tool.installCommand)" -ForegroundColor Green
        }
        $results += [pscustomobject]@{ id = $tool.id; status = '安装器(需管理员)'; detail = $tool.url }
        Write-Host ""
        continue
    }

    $targetPath = Join-Path $CacheDir $tool.target
    $isExe = ($tool.kind -eq 'single-exe')
    $archiveName = [IO.Path]::GetFileName(([Uri]$tool.url).AbsolutePath)
    if (-not $archiveName) { $archiveName = "$($tool.id).bin" }
    $archivePath = Join-Path $downloadDir $archiveName

    $needDownload = $true
    if (-not $Force -and (Test-Path $targetPath)) {
        if ($tool.sha256 -and $tool.kind -eq 'single-exe') {
            $h = Get-Sha256 $targetPath
            if ($h -eq $tool.sha256.ToLower()) {
                Write-Host "  已存在且哈希一致, 跳过"
                $needDownload = $false
            }
        } elseif (Test-Path $targetPath) {
            Write-Host "  已存在, 跳过 (加 -Force 可强制重下)"
            $needDownload = $false
        }
    }

    if ($needDownload) {
        Write-Host "  下载: $($tool.url)"
        try {
            Invoke-WebRequest -Uri $tool.url -OutFile $archivePath -UseBasicParsing
        } catch {
            Write-Host "  下载失败: $($_.Exception.Message)" -ForegroundColor Red
            $results += [pscustomobject]@{ id = $tool.id; status = '下载失败'; detail = $_.Exception.Message }
            continue
        }
        $hash = Get-Sha256 $archivePath
        Write-Host "  归档 SHA256: $hash"
        if ($tool.sha256 -and $tool.sha256.ToLower() -ne $hash) {
            Write-Host "  !! 与锁定文件中的哈希不一致 (锁定: $($tool.sha256))" -ForegroundColor Red
        }

        if ($isExe) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $targetPath) | Out-Null
            Copy-Item $archivePath $targetPath -Force
            Write-Host "  安装到: $targetPath"
        } else {
            $extractDir = Split-Path -Parent $targetPath
            New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
            if (Test-Path $targetPath) { Remove-Item $targetPath -Recurse -Force }
            Expand-Archive -Path $archivePath -DestinationPath $targetPath -Force
            Write-Host "  解压到: $targetPath"
        }

        if ($UpdateHash) {
            $tool.sha256 = $hash
            Write-Host "  已更新锁定文件中的哈希" -ForegroundColor Green
        }
    }

    $results += [pscustomobject]@{ id = $tool.id; status = '就绪'; detail = $targetPath }
    Write-Host ""
}

Save-Lock

Write-Host "==== 汇总 ====" -ForegroundColor Cyan
$results | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
Write-Host "把 '$CacheDir' 整个目录拷贝到离线机, 再执行 verify_tools.ps1 检查即可。" -ForegroundColor Green
