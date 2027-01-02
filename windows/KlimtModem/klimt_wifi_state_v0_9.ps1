# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2027 Ko_KO_CHICKEN
# klimt_wifi_state_v0_9.ps1 - read only: why is Wi-Fi not connected? Network names and hardware addresses are removed.
$ErrorActionPreference = 'SilentlyContinue'
function Hide([string]$t) {
    $t = $t -replace '(?i)\b[0-9a-f]{2}([:-][0-9a-f]{2}){5}\b', '<mac>'
    $t = $t -replace '(\d{1,3}\.){3}\d{1,3}', '<ip>'
    return $t
}
'== Wi-Fi state (names removed)'
Get-NetAdapter -IncludeHidden:$false | ForEach-Object { '{0} | {1} | {2} | {3} | {4}' -f $_.Name, $_.InterfaceDescription, $_.Status, $_.MediaConnectionState, $_.LinkSpeed }
Get-PnpDevice -Class Net -PresentOnly | ForEach-Object { '{0} | {1} | problem {2}' -f $_.FriendlyName, $_.Status, $_.Problem }
foreach ($n in 'WlanSvc', 'Wcmsvc', 'KlimtWifiCx') { $s = Get-Service -Name $n; '{0}: {1}' -f $n, $(if ($s) { $s.Status } else { 'missing' }) }
$p = Get-ItemProperty 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy'
'policy fMinimizeConnections: {0}' -f $(if ($null -ne $p.fMinimizeConnections) { $p.fMinimizeConnections } else { 'not set' })
'== last Wi-Fi events'
Get-WinEvent -LogName 'Microsoft-Windows-WLAN-AutoConfig/Operational' -MaxEvents 40 | ForEach-Object {
    $x = [xml]$_.ToXml()
    $d = @($x.Event.EventData.Data | Where-Object { $_.Name -match '(?i)reason|phy|failure|errorcode|status|authentication|cipher' } | ForEach-Object { '{0}={1}' -f $_.Name, $_.'#text' }) -join '; '
    Hide ('{0:MM-dd HH:mm:ss} id {1} {2}' -f $_.TimeCreated, $_.Id, $d)
}
'== Wi-Fi driver counters'
$k = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtWifiCx\Parameters'
foreach ($n in 'Sess', 'PKlogSess', 'Conn5gDiag', 'Conn5gDiag2', 'SpeedDiag', 'DeauthWhy', 'ConnState', 'MbmcLast', 'KwhFlags') {
    if ($null -ne $k.$n) { Hide ('{0}: {1}' -f $n, ($k.$n -join ' ')) }
}
