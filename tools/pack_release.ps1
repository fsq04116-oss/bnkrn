# BNKRN 打包流水线 (可复现)
#
# 产物结构 (与官方 Ver.30.0 包一致):
#   BNKRN-driver驱动与对接文档 Ver.<ver>.zip
#     ├── BNKRN-driver 驱动介绍.json
#     ├── 驱动加载器/
#     │     └── BNKRN-drivers-load.sh        (arm64 自解压 ELF, 内嵌 ko 载荷)
#     └── 驱动对接文档/
#           └── BNKRN-对接头文件.h
#
# 用法:
#   # A. 已经有编译好的 ko (CI 产物): 直接打包
#   .\tools\pack_release.ps1 -Ko dist\bnkrn-6.1.155.ko
#
#   # B. 从旧包里抽载荷再打包 (没有新 ko 时)
#   .\tools\pack_release.ps1 -ReferenceLoader 'E:\path\BNKRN-drivers-load.sh'
#
#   # C. 只重编 loader (载荷不变)
#   .\tools\pack_release.ps1 -SkipPayload
param(
    [string[]]$Ko = @(),
    [string]$ReferenceLoader = "",
    [switch]$SkipPayload,
    [string]$Version = "v1",
    [string]$Channel = "@bnstr",
    [string]$ModuleVersion = "v1",
    [string]$Ndk = "E:\Android\Sdk\ndk\30.0.16248370",
    [string]$ApiLevel = "21"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$py = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $py) { $py = "C:\Program Files\Python313\python.exe" }
if (-not (Test-Path $py)) { throw "找不到 python" }

$cc = Join-Path $Ndk "toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android$ApiLevel-clang.cmd"
if (-not (Test-Path $cc)) { throw "找不到 NDK clang: $cc" }

function Step($m) { Write-Host "`n== $m ==" -ForegroundColor Cyan }

# ---- 1. 载荷来源 ----------------------------------------------------
$koDir = "dist\bnkrn"
if (-not $SkipPayload) {
    if ($Ko.Count -gt 0) {
        Step "重命名模块名 (bnkrn -> bnkrn)"
        & $py tools\rebrand_ko.py @Ko -o $koDir --version $ModuleVersion
        if ($LASTEXITCODE -ne 0) { throw "rebrand_ko 失败" }
    } elseif ($ReferenceLoader) {
        Step "从旧 loader 抽载荷"
        & $py tools\extract_payloads.py $ReferenceLoader -o dist
        if ($LASTEXITCODE -ne 0) { throw "extract_payloads 失败" }
        Step "重命名模块名 (bnkrn -> bnkrn)"
        $raw = (Get-ChildItem dist\bnkrn-*.ko).FullName
        & $py tools\rebrand_ko.py @raw -o $koDir --version $ModuleVersion
        if ($LASTEXITCODE -ne 0) { throw "rebrand_ko 失败" }
    }

    $kos = (Get-ChildItem "$koDir\*.ko" -ErrorAction SilentlyContinue).FullName
    if (-not $kos) { throw "没有 ko: 先给 -Ko 或 -ReferenceLoader" }
    Step "生成 payload.c"
    & $py tools\mkpayload.py @kos -o tools\flasher\jni\payload.c
    if ($LASTEXITCODE -ne 0) { throw "mkpayload 失败" }
}

# ---- 2. 编 loader ---------------------------------------------------
Step "编译 BNKRN-drivers-load.sh"
New-Item -ItemType Directory -Force -Path out | Out-Null
$loader = "out\BNKRN-drivers-load.sh"
$cargs = @('-Os', '-std=gnu11', '-fPIE', '-pie', '-Wl,--gc-sections',
           '-Wno-unused-parameter', '-s', '-o', $loader,
           'tools\flasher\jni\main.c', 'tools\flasher\jni\loader.c',
           'tools\flasher\jni\chacha20.c', 'tools\flasher\jni\payload.c')
& $cc @cargs
if ($LASTEXITCODE -ne 0) { throw "loader 编译失败" }
"  loader: {0:N0} 字节" -f (Get-Item $loader).Length

# ---- 3. 组装目录 ----------------------------------------------------
Step "组装包目录"
$pkg = "out\pkg"
if (Test-Path $pkg) { Remove-Item $pkg -Recurse -Force }
New-Item -ItemType Directory -Force -Path "$pkg\驱动加载器", "$pkg\驱动对接文档" | Out-Null
Copy-Item $loader "$pkg\驱动加载器\BNKRN-drivers-load.sh"
Copy-Item 'user\BNKRN-对接头文件.h' "$pkg\驱动对接文档\BNKRN-对接头文件.h"
Copy-Item 'out\pkg\BNKRN-driver 驱动介绍.json' "$pkg\BNKRN-driver 驱动介绍.json" -ErrorAction SilentlyContinue
if (-not (Test-Path "$pkg\BNKRN-driver 驱动介绍.json")) {
    # 首次打包: 从参考包里的 JSON 改频道名, 保证描述与实际一致
    throw "缺少 out\pkg\BNKRN-driver 驱动介绍.json (仓库里带一份模板, 丢了就手写)"
}

# ---- 4. 压 zip (显式目录项, 与官方包同构) --------------------------
Step "打包 zip"
$zip = Join-Path (Resolve-Path out).Path "BNKRN-driver驱动与对接文档 $Version.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip }
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$fs = [System.IO.File]::Open($zip, [System.IO.FileMode]::CreateNew)
$za = New-Object System.IO.Compression.ZipArchive($fs, [System.IO.Compression.ZipArchiveMode]::Create)
$opt = [System.IO.Compression.CompressionLevel]::Optimal
function Add-Entry($name, $path) {
    $e = $za.CreateEntry($name, $opt)
    if ($path) {
        $s = $e.Open(); $b = [System.IO.File]::ReadAllBytes($path); $s.Write($b, 0, $b.Length); $s.Dispose()
    }
}
Add-Entry 'BNKRN-driver 驱动介绍.json' (Join-Path $pkg 'BNKRN-driver 驱动介绍.json')
Add-Entry '驱动加载器/' $null
Add-Entry '驱动加载器/BNKRN-drivers-load.sh' (Join-Path $pkg '驱动加载器\BNKRN-drivers-load.sh')
Add-Entry '驱动对接文档/' $null
Add-Entry '驱动对接文档/BNKRN-对接头文件.h' (Join-Path $pkg '驱动对接文档\BNKRN-对接头文件.h')
$za.Dispose(); $fs.Dispose()

"`n[OK] {0}  ({1:N0} 字节)" -f $zip, (Get-Item -LiteralPath $zip).Length
Write-Host "  频道: $Channel   版本: $Version" -ForegroundColor Green
