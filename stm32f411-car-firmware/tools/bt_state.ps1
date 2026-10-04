# bt_state.ps1 -- check Bluetooth device connection status via WinRT (ASCII output only)
#
# 为什么需要它：Windows 的 Get-PnpDevice / WMI 在沙箱里被拒（拒绝访问），
#   而"配对/连接状态"是判断蓝牙链路通不通的唯一可靠依据。
#   配套：python tools\bd_test.py COM10 COM12 （真正验数据能不能到车）
#
# 2026-10-05 实测结论（别重复踩）：
#   两个 JDY-31-SPP 配对记录（0C7DEB856B8F→COM10、14673DA7A13A→COM12）都是
#   paired=False / conn=Disconnected ⇒ SPP 链路建不起来，COM10 能打开但写进去没反应。
#   ⚠️ 用 API 主动配对（DeviceInformation.Pairing.PairAsync）返回 **AccessDenied** ——
#      配对这种操作必须有交互式确认，后台进程做不了 ⇒ **只能人在 Windows 设置里点**。
#   ⚠️ COM7 不是蓝牙！它是烧录器的 CDC 串口（VID_FAED&PID_4873 Horco CMSIS-DAP）。
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Runtime.WindowsRuntime | Out-Null
[void][Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType = WindowsRuntime]
[void][Windows.Devices.Bluetooth.BluetoothDevice, Windows.Devices.Bluetooth, ContentType = WindowsRuntime]

$asTaskGeneric = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
        $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, $type) {
    $t = $asTaskGeneric.MakeGenericMethod($type).Invoke($null, @($op))
    $t.Wait(8000) | Out-Null
    if ($t.IsCompleted) { return $t.Result } else { return $null }
}

Write-Output '=== known/paired Bluetooth devices ==='
$sel = [Windows.Devices.Bluetooth.BluetoothDevice]::GetDeviceSelector()
$devs = Await ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync($sel)) ([Windows.Devices.Enumeration.DeviceInformationCollection])
if (-not $devs) { Write-Output '  (enumeration failed or empty)' }
$addrOfInterest = @{}
foreach ($d in $devs) {
    $bt = Await ([Windows.Devices.Bluetooth.BluetoothDevice]::FromIdAsync($d.Id)) ([Windows.Devices.Bluetooth.BluetoothDevice])
    $st = 'n/a'
    $addr = ''
    if ($bt) {
        $st = $bt.ConnectionStatus.ToString()
        $addr = ('{0:X12}' -f $bt.BluetoothAddress)
        $bt.Dispose()
    }
    Write-Output ('  {0,-20} paired={1,-6} conn={2,-10} addr={3}' -f $d.Name, $d.Pairing.IsPaired, $st, $addr)
}

Write-Output ''
Write-Output '=== probe the two JDY-31 MACs (ACL connection status) ==='
foreach ($mac in @('0C7DEB856B8F', '14673DA7A13A')) {
    $a = [Convert]::ToUInt64($mac, 16)
    $bt = Await ([Windows.Devices.Bluetooth.BluetoothDevice]::FromBluetoothAddressAsync($a)) ([Windows.Devices.Bluetooth.BluetoothDevice])
    if ($bt) {
        Write-Output ('  {0}: name={1} conn={2} canPair={3}' -f $mac, $bt.Name, $bt.ConnectionStatus.ToString(), $bt.DeviceInformation.Pairing.CanPair)
        $bt.Dispose()
    } else {
        Write-Output ("  {0}: FromBluetoothAddressAsync returned null (not reachable / not known)" -f $mac)
    }
}
