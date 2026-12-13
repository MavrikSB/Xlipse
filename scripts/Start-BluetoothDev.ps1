# SPDX-License-Identifier: GPL-3.0-or-later
# Resume a provisioned development phone without replacing the installed APK.
param([string]$Serial=$env:ANDROID_SERIAL, [switch]$TraceBluetooth, [switch]$Wifi, [switch]$IncomingIap, [switch]$WinPlay, [switch]$UsbBluetooth, [switch]$RestoreOriginal, [int]$DisplayId=0)
$ErrorActionPreference='Stop'
$adb=(Get-Command adb.exe -ErrorAction SilentlyContinue).Source
if (!$adb) { $adb="$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe" }
function Invoke-PhoneAdb {
    $selection=@()
    if ($Serial) { $selection=@('-s',$Serial) }
    & $adb @selection @args
    if ($LASTEXITCODE) { throw "ADB failed ($LASTEXITCODE)" }
}
$phoneId = "none"
if ($WinPlay -and !$RestoreOriginal) {
    if ($UsbBluetooth) { throw "WinPlay uses the paired Android controller" }
    $platform = Join-Path $env:LOCALAPPDATA 'Programs/WinPlay/resources/native/WinPlay.Platform.exe'
    $device = (Invoke-PhoneAdb shell settings get global device_name).Trim()
    if (!$device -or $device -eq "null") { throw "No Android device name" }
    $targets = @(((& $platform list) | ConvertFrom-Json).devices | Where-Object {
        $_.name -and $_.name.EndsWith($device, [StringComparison]::OrdinalIgnoreCase)
    })
    if ($targets.Count -ne 1) { throw "WinPlay needs exactly one paired phone matching this Android device" }
    $phoneId = $targets[0].address -replace '[:-]', ''
    if ($phoneId -notmatch '^[0-9a-fA-F]{12}$') { throw "Invalid paired phone address" }
    $IncomingIap = $true
    $Wifi = $true
}
$package='dev.idroid.panel'
$lib=((Invoke-PhoneAdb shell pm path $package | Select-Object -First 1).Trim() -replace '^package:', '') -replace 'base.apk$', 'lib/arm64'
if ($lib -notmatch '^/data/app/[a-zA-Z0-9_./~+=-]+/lib/arm64$') { throw 'Unexpected panel installation path' }
foreach ($path in @("$lib/libgpuhost.so",'files/dev/bt/btkernel','files/ble.key','files/dev/bt/start.sh')) {
    Invoke-PhoneAdb shell run-as $package test -s $path
}
if ($Wifi -and !$RestoreOriginal) {
    Invoke-PhoneAdb shell run-as $package test -x files/dev/bt/accessory-route
}
if ($DisplayId -lt 0) { throw 'Invalid display id' }
if ($DisplayId -gt 0) {
    $displays=Invoke-PhoneAdb shell dumpsys display
    if (!($displays -match "mBaseDisplayInfo=.*displayId $DisplayId,")) { throw 'Virtual display unavailable' }
}
Invoke-PhoneAdb shell am force-stop $package
if ($RestoreOriginal) {
    Invoke-PhoneAdb shell am force-stop dev.idroid.ble
    Invoke-PhoneAdb shell run-as $package sh files/dev/bt/start.sh $lib stop
    Invoke-PhoneAdb shell am start --display $DisplayId -n dev.idroid.panel/.MainActivity
    return
}
try {
    Invoke-PhoneAdb shell am force-stop dev.idroid.ble
    $controller=if ($UsbBluetooth) { 'usb' } else { 'android' }
    if ($UsbBluetooth) {
        Invoke-PhoneAdb shell am start --display $DisplayId -n dev.idroid.ble/dev.idroid.panel.BleSetup --ez usb true
        Start-Sleep -Seconds 1
    } elseif ($Wifi) {
        # The companion publishes the first Wi-Fi snapshot before wifid probes en0.
        Invoke-PhoneAdb shell am start --display $DisplayId -n dev.idroid.ble/dev.idroid.panel.BleSetup
    }
    $mode = if ($TraceBluetooth) { 'trace' } else { 'normal' }
    $wireless=if ($Wifi) { "wifi" } else { "ethernet" }
    $region = "unknown"
    if ($Wifi) {
        try {
            $line = (Invoke-PhoneAdb shell cmd wifi get-country-code) -join ""
            if ($line -cmatch '^Wifi Country Code = ([A-Z]{2})$') { $region = $Matches[1] }
        } catch { Write-Verbose "Android did not expose the Wi-Fi country code" }
    }
    $inbound=if ($IncomingIap) { "iap" } else { "off" }
    $boot=Invoke-PhoneAdb shell run-as $package sh files/dev/bt/start.sh $lib $mode $controller $wireless $region $inbound $phoneId
    if ($boot -notmatch '^[1-9][0-9]*$') { throw 'Invalid development kernel PID' }
    # Opening the panel before its server is up starts a second, stock kernel.
    $ready=$false
    for ($i=0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 500
        Invoke-PhoneAdb shell run-as $package test -d "/proc/$boot"
        $first=Invoke-PhoneAdb shell "run-as $package grep -a -m1 '^ikernel: panel link on ' files/dev/bt/boot.log || true"
        if ($first -match 'ikernel: panel link on ') { $ready=$true; break }
    }
    if (!$ready) { throw 'Development panel did not start' }
    Start-Sleep -Seconds 2
    Invoke-PhoneAdb shell run-as $package test -d "/proc/$boot"
    if ($Wifi) {
        $helper=Invoke-PhoneAdb shell run-as $package cat files/dev/bt/accessory.pid
        if ($helper -notmatch '^[1-9][0-9]*$') { throw 'Invalid Wi-Fi helper PID' }
        Invoke-PhoneAdb shell run-as $package test -d "/proc/$helper"
    }
} catch {
    Invoke-PhoneAdb shell run-as $package sh files/dev/bt/start.sh $lib stop
    throw
}
Invoke-PhoneAdb shell am start --display $DisplayId -n dev.idroid.panel/.MainActivity

# Start after the panel. On hosts with background freezing the radio can
# otherwise be suspended before bluetoothd even opens the first session.
if (!$UsbBluetooth) {
    Start-Sleep -Seconds 2
    Invoke-PhoneAdb shell am start --display $DisplayId -n dev.idroid.ble/dev.idroid.panel.BleSetup
}
