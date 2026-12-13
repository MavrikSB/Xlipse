# SPDX-License-Identifier: GPL-3.0-or-later
$ErrorActionPreference="Stop"
Add-Type -AssemblyName System.Runtime.WindowsRuntime
function Wait-BluetoothResult($operation,[type]$type) {
    $m=[System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {$_.Name -eq 'AsTask' -and $_.IsGenericMethod -and $_.GetParameters().Count -eq 1 -and $_.GetGenericArguments().Count -eq 1} | Select-Object -First 1
    $task=$m.MakeGenericMethod($type).Invoke($null,@($operation))
    $task.GetAwaiter().GetResult()
}
$t=[Windows.Devices.Bluetooth.BluetoothAdapter,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]
$adapter=Wait-BluetoothResult ($t::GetDefaultAsync()) $t
$adapter | Select-Object IsPeripheralRoleSupported,IsCentralRoleSupported,IsLowEnergySupported
$provider=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattServiceProvider,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]
$resultType=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattServiceProviderResult,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]
$res=Wait-BluetoothResult ($provider::CreateAsync([Guid]'55a1ba27-8d11-4049-9ec8-3c90631b563e')) $resultType
if ($res.Error -ne 'Success') {throw $res.Error}
$service=$res.ServiceProvider
$parameters=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattLocalCharacteristicParameters,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]::new()
$parameters.CharacteristicProperties=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattCharacteristicProperties,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]::Read
$parameters.ReadProtectionLevel=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattProtectionLevel,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]::Plain
$parameters.StaticValue=[System.Runtime.InteropServices.WindowsRuntime.WindowsRuntimeBufferExtensions]::AsBuffer([Text.Encoding]::UTF8.GetBytes("iDroid-Windows-42"))
$characteristicResult=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattLocalCharacteristicResult,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]
$characteristic=Wait-BluetoothResult ($service.Service.CreateCharacteristicAsync([Guid]'55a1ba28-8d11-4049-9ec8-3c90631b563e',$parameters)) $characteristicResult
if ($characteristic.Error -ne 'Success') {throw $characteristic.Error}
$options=[Windows.Devices.Bluetooth.GenericAttributeProfile.GattServiceProviderAdvertisingParameters,Windows.Devices.Bluetooth,ContentType=WindowsRuntime]::new()
$options.IsConnectable=$true
$options.IsDiscoverable=$true
try {
    $service.StartAdvertising($options)
    Start-Sleep -Seconds 2
    $service.AdvertisementStatus
    Start-Sleep -Seconds 115
} finally { $service.StopAdvertising() }
