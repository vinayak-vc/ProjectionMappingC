<#
.SYNOPSIS  Kiosk supervisor: starts PMTrackService and the Unity app and keeps them running (plan section 8).
.PARAMETER Config  Path of kiosk.json (see kiosk.sample.json). Default: kiosk.json next to this script.
Exit code: 0 stopped on request, 1 gave up (fatal configuration error or too many restarts), 2 bad config.
Run it at logon with Install-PMTrackKiosk.ps1. Windows auto-login is an OS setting (see README.md).
#>
param([string]$Config = (Join-Path $PSScriptRoot 'kiosk.json'))
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'PMTrackKiosk.psm1') -Force
try { $cfg = Read-KioskConfig -Path $Config } catch { Write-Error $_.Exception.Message; exit 2 }
exit (Invoke-PMTrackSupervisor -Config $cfg)
