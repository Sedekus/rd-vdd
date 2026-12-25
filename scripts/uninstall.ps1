# Removes the device, the driver package and the certificates that install.ps1 added.
#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$hw = 'Root\ReachRD\VDD'
$subject = 'CN=rd-vdd local build'
$failed = $false

foreach ($device in @(Get-PnpDevice | Where-Object { $_.HardwareID -contains $hw })) {
    pnputil /remove-device "$($device.InstanceId)"
    if ($LASTEXITCODE -notin 0, 3010) { $failed = $true }
}
foreach ($driver in @(Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like '*\rd_vdd.inf' })) {
    pnputil /delete-driver $driver.Driver /uninstall /force
    if ($LASTEXITCODE -notin 0, 3010) { $failed = $true }
}
# Monitors that Windows remembers from this driver.
foreach ($monitor in @(Get-PnpDevice -Class Monitor -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like 'DISPLAY\RDD0041\*' -and -not $_.Present })) {
    pnputil /remove-device "$($monitor.InstanceId)" | Out-Null
}
foreach ($store in 'My', 'CA', 'Root', 'TrustedPublisher') {
    Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Subject -eq $subject | Remove-Item
}
$key = 'HKLM:\SOFTWARE\ReachRD\VDD'
if (Test-Path -LiteralPath $key) {
    foreach ($name in 'PermanentCount','Watchdog','Modes','Name','Gpu','Edid','Hdr') {
        if ((Get-Item -LiteralPath $key).GetValueNames() -contains $name) {
            Remove-ItemProperty -LiteralPath $key -Name $name
        }
    }
    $remaining = Get-Item -LiteralPath $key
    if (!$remaining.ValueCount -and !$remaining.SubKeyCount) { Remove-Item -LiteralPath $key }
}
if ($failed) { throw 'Some parts were not removed, see the messages above' }
'Removed.'
