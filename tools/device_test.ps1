# 设备侧一键加载 / 验证 (v3)

> 用法（Windows 主机侧，设备已 root、adb 已连）：
>
> ```powershell
> # 1) 把 CI 产出的 ko 放到这个路径（或 -Ko 指定）
> .\tools\device_test.ps1 -Ko E:\dsh\tmp\Bnkrn_drivers\user\bnkrn.ko
>
> # 2) 指定目标 pid 时顺便跑写校验 / 快照 / 指针反查
> .\tools\device_test.ps1 -Ko …\bnkrn.ko -Cli …\bnkrn_test_ext -TargetPid 12345
>
> # 3) 只卸载
> .\tools\device_test.ps1 -Unload
> ```
>
> 说明：**ko 与 bnkrn_test_ext 都必须先在 Linux/CI 上交叉编译**。
> 本仓库的 `build-bnkrn-ko` workflow 直接产出 ko；`bnkrn_test_ext` 用
> `aarch64-linux-gnu-gcc -O2 -static` 或 NDK clang 编。

param(
    [string]$Ko = "",
    [string]$Cli = "",
    [int]$TargetPid = 0,
    [switch]$Unload,
    [string]$DeviceSerial = ""
)

$ErrorActionPreference = "Continue"

# ---- adb 定位 -------------------------------------------------------
$adb = (Get-Command adb -ErrorAction SilentlyContinue).Source
if (-not $adb) {
    $cand = Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Packages"
    $found = Get-ChildItem $cand -Recurse -Filter adb.exe -ErrorAction SilentlyContinue |
             Select-Object -First 1
    if ($found) { $adb = $found.FullName }
}
if (-not $adb) { throw "找不到 adb.exe" }

$adbArgs = @()
if ($DeviceSerial) { $adbArgs += @("-s", $DeviceSerial) }

function Adb {
    param([Parameter(ValueFromRemainingArguments = $true)]$Args)
    & $adb @adbArgs @Args 2>&1
}

function Step($msg) { Write-Host "`n== $msg ==" -ForegroundColor Cyan }
function Ok($msg)   { Write-Host "  [+] $msg" -ForegroundColor Green }
function Bad($msg)  { Write-Host "  [-] $msg" -ForegroundColor Red }
function Info($msg) { Write-Host "      $msg" -ForegroundColor DarkGray }

# ---- 0. 通道自检：shell 都起不来就什么都别谈 ------------------------
Step "通道自检"
$id = (Adb shell "id") -join "`n"
if ($id -notmatch "uid=") {
    Bad "设备执行不了 shell：$($id.Trim())"
    Write-Host @"

  这通常意味着 system 的 libc 被写坏（/apex/com.android.runtime/lib64/bionic/libc.so
  首 4 字节变成 00 00 00 00），任何新进程都无法链接。
  处理：长按电源键 10 秒强制重启（只读 erofs 镜像本身没坏，重启即恢复）。
  adb reboot 走 sh 回退会失败；adb root 会让 adbd 重启失败直接失联，不要用。

"@ -ForegroundColor Yellow
    exit 2
}
Ok "shell 正常：$($id.Trim())"
$kver = (Adb shell "uname -r") -join ""
Info "kernel: $kver"

# ---- 1. 卸载 ---------------------------------------------------------
if ($Unload) {
    Step "卸载 bnkrn"
    Adb shell "su -c 'rmmod bnkrn'" | Out-Null
    $ls = (Adb shell "su -c 'lsmod | grep -w bnkrn'") -join ""
    if ($ls) { Bad "仍在内核里：$ls" } else { Ok "已卸载" }
    exit 0
}

if (-not $Ko) {
    Bad "没有指定 -Ko（CI 产出的 bnkrn.ko）"
    Write-Host "  GitHub Actions: Actions -> build-bnkrn-ko -> 选内核版本 -> 下载 artifact" -ForegroundColor Yellow
    exit 1
}
if (-not (Test-Path $Ko)) { Bad "ko 不存在：$Ko"; exit 1 }

# ---- 2. 推包 + 加载 --------------------------------------------------
Step "推包"
Adb push $Ko /data/local/tmp/bnkrn.ko | ForEach-Object { Info $_ }
if ($Cli -and (Test-Path $Cli)) {
    Adb push $Cli /data/local/tmp/bnkrn_test_ext | ForEach-Object { Info $_ }
    Adb shell "su -c 'chmod 755 /data/local/tmp/bnkrn_test_ext'" | Out-Null
}

Step "加载前状态"
$before = (Adb shell "su -c 'lsmod | grep -w bnkrn'") -join ""
if ($before) { Info "已加载：$before（先卸载再装）"; Adb shell "su -c 'rmmod bnkrn'" | Out-Null }

Step "insmod"
$ins = (Adb shell "su -c 'insmod /data/local/tmp/bnkrn.ko'") -join "`n"
if ($ins.Trim()) { Info $ins.Trim() }
Start-Sleep -Milliseconds 800
$lsmod = (Adb shell "su -c 'lsmod | grep -w bnkrn'") -join ""
if ($lsmod) { Ok "已加载：$lsmod" } else {
    Bad "没加载上，看 dmesg"
    (Adb shell "su -c 'dmesg | tail -40'") | ForEach-Object { Info $_ }
    exit 3
}

Step "加载日志（符号解析 / 探针 / generation 监视）"
(Adb shell "su -c 'dmesg | grep -iE ""bnkrn|mmu|clonebp|hide"" | tail -40'") |
    ForEach-Object { Info $_ }

# ---- 3. 功能验证 -----------------------------------------------------
if (-not ($Cli -and (Test-Path $Cli))) {
    Write-Host "`n没给 -Cli，跳过 v3 功能验证" -ForegroundColor Yellow
    exit 0
}

function RunCli($args) {
    Step "bnkrn_test_ext $args"
    (Adb shell "su -c '/data/local/tmp/bnkrn_test_ext $args'") | ForEach-Object { Info $_ }
}

RunCli "diag"
if ($TargetPid -gt 0) {
    RunCli "writeprobe $TargetPid 0x10"                    # 期望 -14 EFAULT
    RunCli "hidecfg 48 200"
    RunCli "ptrscan $TargetPid 0x1000 0x1000"
    RunCli "batch $TargetPid 0x10 4"                       # 两项都非法 -> 都能看到 errno
    RunCli "snap $TargetPid 0x0 4096 3"                    # 参数非法时会明确报错
} else {
    Info "没给 -TargetPid，跳过需要绑定进程的用例（writeprobe / snap / ptrscan / batch）"
}

RunCli "dump /data/local/tmp/bnkrn_trace"
Adb pull /data/local/tmp/bnkrn_trace (Join-Path $env:TEMP "bnkrn_trace") | ForEach-Object { Info $_ }
Write-Host "`n诊断文件：$(Join-Path $env:TEMP 'bnkrn_trace')" -ForegroundColor Green

Step "收尾"
Adb shell "su -c 'dmesg | tail -15'" | ForEach-Object { Info $_ }
Write-Host "`n完成。卸载：.\tools\device_test.ps1 -Unload" -ForegroundColor Green
