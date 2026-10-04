# 阶跃响应测试 —— S4 速度环调参用
#
# 干的事（全自动，一条命令跑完）：
#   1. 关常规遥测（日志干净）+ 开调参模式
#   2. 给一个阶跃：V 0 -> V <mps>
#   3. 抓 5 秒
#   4. 停车、关调参模式、恢复遥测
#   5. 调 tools/tune.py 出指标（超调/上升时间/调节时间/稳态误差/两轮差）
#
# 用法：
#   powershell -File tools\steptest.ps1              # 默认 0.50 m/s
#   powershell -File tools\steptest.ps1 -Mps 0.80    # 换速度
#   powershell -File tools\steptest.ps1 -NoBrake     # 测完不停车（叠加速度用）
#
# ⚠️ 轮子必须架空！车会真的加速到目标速度。

param(
  [double]$Mps = 0.50,
  [int]$HoldSec = 5,
  [switch]$NoBrake
)

$ErrorActionPreference = "Stop"
$Bridge = "http://127.0.0.1:8000"
$Log = Join-Path $PSScriptRoot "web_debug.log"
$Tune = Join-Path $PSScriptRoot "tune.py"

function Cmd([string]$c) {
  try { Invoke-RestMethod -Uri "$Bridge/cmd" -Method Post -Body $c -ContentType "text/plain" -TimeoutSec 4 | Out-Null }
  catch { Write-Host "  ⚠ 发命令失败: $c" }
}

function Wait-Car([int]$timeoutSec = 120) {
  $t0 = Get-Date
  while (((Get-Date) - $t0).TotalSeconds -lt $timeoutSec) {
    # ⚠️ 2026-10-04 修：原来写死 "192.168.5." 过滤远端地址，换网络后（现在是 192.168.6.x）
    #    这个过滤永远匹配不上 ⇒ 脚本干等到超时，误报"等不到小车"。
    #    改成"8080 上有来自非本机地址的 ESTABLISHED" —— 跟网段无关，换网络不用再改。
    $c = netstat -ano | Select-String ":8080" | Select-String "ESTABLISHED" |
         Where-Object { $_ -notmatch "127\.0\.0\.1" }
    if ($c) {
      Start-Sleep -Seconds 3
      return $true
    }
    Start-Sleep -Seconds 2
  }
  return $false
}

# 🔴 光看 netstat 不够：烧录后小车会先建一次连接、随后又断开重连，
#    这期间发的命令会被吞掉（表现为 TX 有记录、RX 无应答）。
#    所以必须**靠应答本身**确认通道通了，一直重试到收到回执。
function Wait-CmdChannel([int]$timeoutSec = 150) {
  $t0 = Get-Date
  while (((Get-Date) - $t0).TotalSeconds -lt $timeoutSec) {
    $b = (Get-Content $Log).Count
    Cmd "Q"
    Start-Sleep -Seconds 3
    if ((Get-Content $Log | Select-Object -Skip $b) -match "OK") { return $true }
    Write-Host "  命令还没通（车在重连？），再等…"
    Start-Sleep -Seconds 5
  }
  return $false
}

Write-Host "=== 等小车在线 ==="
if (-not (Wait-Car)) { Write-Host "✗ 等不到小车，先检查桥接和 WiFi"; exit 1 }
Write-Host "  ✅ 有连接"

Write-Host "=== 等命令通道真的通（靠 Q 的回执确认）==="
if (-not (Wait-CmdChannel)) { Write-Host "✗ 命令通道不通"; exit 1 }
Write-Host "  ✅ 命令通道正常"

Write-Host "=== 开始阶跃测试：0 -> $Mps m/s，保持 $HoldSec s ==="

# 🔴 先停车静置 3 秒再开调参模式。
#    不静置的话，上一次测试的"减速尾巴"会混进这一段，
#    让 tune.py 把减速过程当成超调（实测踩过：同一组参数一会儿 1.0%、一会儿 51.5%）。
Cmd "V 0"
Start-Sleep -Seconds 3

$b0 = (Get-Content $Log).Count
Cmd "T"                                              # 关常规遥测
Start-Sleep -Milliseconds 900
Cmd "M 1"                                            # 开调参模式
Start-Sleep -Seconds 2                               # 先抓 2 秒"静止基线"，便于切段
Cmd ("V {0}" -f $Mps)                                # ★ 阶跃
Start-Sleep -Seconds $HoldSec
if (-not $NoBrake) { Cmd "V 0" }
Start-Sleep -Milliseconds 600
Cmd "M 0"
Cmd "T"                                              # 恢复遥测
Start-Sleep -Seconds 2

Write-Host "=== 分析 ==="
$tmp = Join-Path $env:TEMP "steplog.txt"
Get-Content $Log | Select-Object -Skip $b0 | Set-Content -Path $tmp -Encoding UTF8
python $Tune --log $tmp --tail 100000
Remove-Item $tmp -Force -ErrorAction SilentlyContinue
