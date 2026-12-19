<#
.SYNOPSIS  Registers (or removes with -Remove) a per-user scheduled task that starts the kiosk supervisor at logon.
Changes this user's scheduled tasks only (no admin rights, no service). The task restarts the supervisor if it exits
with an error (it gives up on fatal configuration errors, so check the supervisor log in logDir).
#>
param([string]$Config = (Join-Path $PSScriptRoot 'kiosk.json'), [string]$TaskName = 'PMTrackKiosk', [switch]$Remove)
$ErrorActionPreference = 'Stop'
if ($Remove) {
    if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) { Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false; "removed task $TaskName" } else { "task $TaskName not found" }
    return
}
Import-Module (Join-Path $PSScriptRoot 'PMTrackKiosk.psm1') -Force
$null = Read-KioskConfig -Path $Config   # refuse to install a broken config
$script = Join-Path $PSScriptRoot 'Start-PMTrackKiosk.ps1'
$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument ('-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "{0}" -Config "{1}"' -f $script, (Resolve-Path $Config))
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$settings = New-ScheduledTaskSettingsSet -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) -ExecutionTimeLimit ([TimeSpan]::Zero) -StartWhenAvailable
Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Settings $settings -Description 'PMTrack kiosk supervisor' -Force | Out-Null
"registered task $TaskName (runs at logon of $env:USERNAME)"
