# Self-test of the kiosk supervisor (no camera, no Unity): decision logic, config validation, and the loop with
# fake child processes. Run: powershell -NoProfile -ExecutionPolicy Bypass -File Test-PMTrackKiosk.ps1
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'PMTrackKiosk.psm1') -Force
$script:fail = 0; $script:pass = 0
function Check($name, $cond) { if ($cond) { $script:pass++; Write-Host "  ok   $name" } else { $script:fail++; Write-Host "  FAIL $name" -ForegroundColor Red } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("pmtrack_kiosk_test_" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
$cmd = Join-Path $env:SystemRoot 'System32\cmd.exe'
function Merge($a, $b) { $r = @{}; foreach ($k in $a.Keys) { $r[$k] = $a[$k] }; foreach ($k in $b.Keys) { $r[$k] = $b[$k] }; return $r }
function WriteCfg($obj) { $p = Join-Path $tmp ([Guid]::NewGuid().ToString('N') + '.json'); ($obj | ConvertTo-Json -Depth 5) | Set-Content -LiteralPath $p -Encoding UTF8; return $p }
try {
    Write-Host 'config'
    $good = WriteCfg @{ serviceExe = $cmd; serviceArgs = @('/c', 'exit', '0'); logDir = $tmp }
    $c = Read-KioskConfig -Path $good
    Check 'defaults filled' ($c.restartBaseSec -eq 1 -and $c.maxRestartsPerHour -eq 20 -and $c.readyTimeoutSec -eq 30)
    Check 'args stay an array' ($c.serviceArgs.Count -eq 3)
    $threw = $false; try { Read-KioskConfig -Path (Join-Path $tmp 'missing.json') | Out-Null } catch { $threw = $true }
    Check 'missing file throws' $threw
    $bad = Join-Path $tmp 'bad.json'; Set-Content -LiteralPath $bad -Value '{ not json'
    $threw = $false; try { Read-KioskConfig -Path $bad | Out-Null } catch { $threw = $true }
    Check 'invalid JSON throws' $threw
    $threw = $false; try { Read-KioskConfig -Path (WriteCfg @{ appExe = 'x' }) | Out-Null } catch { $threw = $true }
    Check 'serviceExe required' $threw
    $threw = $false; try { Read-KioskConfig -Path (WriteCfg @{ serviceExe = $cmd; restartBaseSec = 5; restartMaxSec = 1 }) | Out-Null } catch { $threw = $true }
    Check 'max < base rejected' $threw
    $threw = $false; try { Read-KioskConfig -Path (WriteCfg @{ serviceExe = $cmd; maxRestartsPerHour = 'many' }) | Out-Null } catch { $threw = $true }
    Check 'non-numeric limit rejected' $threw
    $w = $null; Read-KioskConfig -Path (WriteCfg @{ serviceExe = $cmd; surprise = 1 }) -WarningVariable w -WarningAction SilentlyContinue | Out-Null
    Check 'unknown key warns' ($w -and ($w -join ' ') -match 'surprise')

    Write-Host 'decisions'
    $cfg = [pscustomobject]@{ restartBaseSec = 1.0; restartMaxSec = 30.0; maxRestartsPerHour = 5; backoffResetSec = 120 }
    $now = Get-Date
    foreach ($code in 2, 3, 4, 5) {
        $d = Get-RestartDecision -Child service -ExitCode $code -RecentStarts @($now) -Now $now -Config $cfg
        Check "service exit $code stops" ($d.Action -eq 'Stop' -and $d.Reason -match "exit $code")
    }
    foreach ($code in 0, 1, 6, 7, 8, -1) {
        $d = Get-RestartDecision -Child service -ExitCode $code -RecentStarts @($now) -Now $now -Config $cfg
        Check "service exit $code restarts" ($d.Action -eq 'Restart')
    }
    $d = Get-RestartDecision -Child app -ExitCode 4 -RecentStarts @($now) -Now $now -Config $cfg
    Check 'app exit 4 is not fatal' ($d.Action -eq 'Restart')
    $cfg2 = [pscustomobject]@{ restartBaseSec = 1.0; restartMaxSec = 10.0; maxRestartsPerHour = 100; backoffResetSec = 120 }
    $delays = @(); $starts = @()
    for ($i = 1; $i -le 7; $i++) { $starts += $now.AddSeconds($i); $delays += (Get-RestartDecision -Child service -ExitCode 6 -RecentStarts $starts -Now $now.AddSeconds($i) -Config $cfg2).DelaySec }
    Check 'backoff doubles and caps' (($delays -join ',') -eq '1,2,4,8,10,10,10')
    $d = Get-RestartDecision -Child service -ExitCode 6 -RecentStarts @($now.AddMinutes(-30), $now.AddMinutes(-20), $now) -Now $now -Config $cfg2
    Check 'backoff resets after a quiet period' ($d.DelaySec -eq 1)
    $five = 1..5 | ForEach-Object { $now.AddMinutes(-$_) }
    $d = Get-RestartDecision -Child service -ExitCode 6 -RecentStarts $five -Now $now -Config $cfg
    Check 'hourly restart limit stops' ($d.Action -eq 'Stop' -and $d.Reason -match 'giving up')
    $old = 1..5 | ForEach-Object { $now.AddMinutes(-(61 + $_)) }
    $d = Get-RestartDecision -Child service -ExitCode 6 -RecentStarts $old -Now $now -Config $cfg
    Check 'starts older than an hour do not count' ($d.Action -eq 'Restart')

    Write-Host 'argument quoting'
    Check 'plain stays plain' ((Format-CommandLineArgument 'C:\PMTrack\rig.json') -eq 'C:\PMTrack\rig.json')
    Check 'spaces are quoted' ((Format-CommandLineArgument 'C:\Program Files\rig.json') -eq '"C:\Program Files\rig.json"')
    Check 'empty becomes ""' ((Format-CommandLineArgument '') -eq '""')
    Check 'trailing backslash doubled inside quotes' ((Format-CommandLineArgument 'C:\My Dir\') -eq '"C:\My Dir\\"')
    Check 'embedded quote escaped' ((Format-CommandLineArgument 'a"b') -eq '"a\"b"')
    Check 'joined with spaces' ((Join-CommandLine @('--rig', 'C:\A B\r.json')) -eq '--rig "C:\A B\r.json"')
    # End to end through a real child that parses its command line with the standard Windows rules (PowerShell -File):
    # exit 0 only if it received exactly one argument and that path exists.
    $spaced = Join-Path $tmp 'dir with space\'
    New-Item -ItemType Directory -Path $spaced | Out-Null
    $probe = Join-Path $tmp 'probe.ps1'
    Set-Content -LiteralPath $probe -Value 'if ($args.Count -eq 1 -and (Test-Path -LiteralPath $args[0])) { exit 0 } else { exit 9 }'
    $ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $cfgQ = Read-KioskConfig -Path (WriteCfg @{ serviceExe = $ps; serviceArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $probe, $spaced); logDir = $tmp; readyTimeoutSec = 1; restartBaseSec = 5; restartMaxSec = 5; maxRestartsPerHour = 50 })
    Remove-Item (Join-Path $tmp 'supervisor-*.log') -ErrorAction SilentlyContinue
    $null = Invoke-PMTrackSupervisor -Config $cfgQ -MaxIterations 30 -PollMs 200
    $logText = (Get-ChildItem $tmp -Filter 'supervisor-*.log' | Get-Content -Raw)
    Check 'a path with spaces (and a trailing backslash) reaches the child as one argument' ($logText -match 'exited with code 0' -and $logText -notmatch 'code 9')
    Remove-Item (Join-Path $tmp 'supervisor-*.log') -ErrorAction SilentlyContinue

    Write-Host 'supervisor loop with fake children'
    $fast = @{ serviceExe = $cmd; logDir = $tmp; readyTimeoutSec = 1; restartBaseSec = 0.1; restartMaxSec = 0.2; maxRestartsPerHour = 3; backoffResetSec = 120 }
    # 1. a service that keeps failing with a transient code: restarted, then the supervisor gives up at the limit.
    $cfgA = Read-KioskConfig -Path (WriteCfg (Merge $fast @{ serviceArgs = @('/c', 'exit', '6') }))
    $rc = Invoke-PMTrackSupervisor -Config $cfgA -PollMs 100
    Check 'repeated exit 6 ends with give-up (1)' ($rc -eq 1)
    $logText = (Get-ChildItem $tmp -Filter 'supervisor-*.log' | Get-Content -Raw)
    Check 'log says giving up' ($logText -match 'giving up')
    Check 'service was started 3 times' (([regex]::Matches($logText, 'started service')).Count -eq 3)
    # 2. a fatal code stops at once.
    Remove-Item (Join-Path $tmp 'supervisor-*.log')
    $cfgB = Read-KioskConfig -Path (WriteCfg (Merge $fast @{ serviceArgs = @('/c', 'exit', '4') }))
    $rc = Invoke-PMTrackSupervisor -Config $cfgB -PollMs 100
    $logText = (Get-ChildItem $tmp -Filter 'supervisor-*.log' | Get-Content -Raw)
    Check 'exit 4 stops immediately' ($rc -eq 1 -and $logText -match 'fatal' -and ([regex]::Matches($logText, 'started service')).Count -eq 1)
    # 3. a healthy long-running service and an app that exits: the app is restarted, the service is left alone, and
    #    everything is stopped at the end.
    Remove-Item (Join-Path $tmp 'supervisor-*.log')
    $cfgC = Read-KioskConfig -Path (WriteCfg (Merge $fast @{ maxRestartsPerHour = 50; serviceArgs = @('/c', 'ping', '-n', '60', '127.0.0.1', '>', 'nul'); appExe = $cmd; appArgs = @('/c', 'exit', '0') }))
    $rc = Invoke-PMTrackSupervisor -Config $cfgC -MaxIterations 15 -PollMs 200
    $logText = (Get-ChildItem $tmp -Filter 'supervisor-*.log' | Get-Content -Raw)
    Check 'stop on request returns 0' ($rc -eq 0)
    Check 'service started once' (([regex]::Matches($logText, 'started service')).Count -eq 1)
    Check 'app restarted several times' (([regex]::Matches($logText, 'started app')).Count -ge 2)
    Check 'children stopped at the end' ($logText -match 'stopped service')
    # 4. missing executable.
    $cfgD = Read-KioskConfig -Path (WriteCfg @{ serviceExe = $cmd; logDir = $tmp })
    $cfgD.serviceExe = Join-Path $tmp 'nope.exe'
    $rc = Invoke-PMTrackSupervisor -Config $cfgD -PollMs 100
    Check 'missing service exe gives up' ($rc -eq 1)
}
finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host ("`n{0} passed, {1} failed" -f $script:pass, $script:fail)
exit $script:fail
