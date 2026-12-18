# PMTrackKiosk: supervisor logic for kiosk mode (plan section 8): start PMTrackService and the Unity app, restart
# them with backoff when they exit, and stop (instead of looping) on errors a restart cannot fix.
# Windows PowerShell 5.1 compatible. The decision functions are pure so Test-PMTrackKiosk.ps1 can test them.

Set-StrictMode -Version 2.0

# PMTrackService exit codes (pmtrack/service/ServiceConfig.h).
$script:FatalServiceExit = @{
    2 = 'bad command line arguments (check serviceArgs)'
    3 = 'security policy: a non-loopback address needs --allow-remote and --allow-ip'
    4 = 'the rig profile could not be loaded (check --rig, recalibrate if the file is damaged)'
    5 = 'the object catalogue could not be loaded (check --catalog)'
}

function Read-KioskConfig {
    param([Parameter(Mandatory)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "kiosk config not found: $Path" }
    try { $raw = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json }
    catch { throw "kiosk config is not valid JSON: $($_.Exception.Message)" }
    $cfg = [ordered]@{
        serviceExe = ''; serviceArgs = @(); appExe = ''; appArgs = @(); logDir = ''
        readyTimeoutSec = 30; restartBaseSec = 1.0; restartMaxSec = 30.0; maxRestartsPerHour = 20; backoffResetSec = 120
    }
    $known = @($cfg.Keys)
    foreach ($p in $raw.PSObject.Properties) {
        if ($known -notcontains $p.Name) { Write-Warning "kiosk config: unknown key '$($p.Name)' ignored"; continue }
        $cfg[$p.Name] = $p.Value
    }
    $cfg.serviceArgs = @($cfg.serviceArgs)
    $cfg.appArgs = @($cfg.appArgs)
    if ([string]::IsNullOrWhiteSpace($cfg.serviceExe)) { throw 'kiosk config: serviceExe is required' }
    foreach ($n in 'readyTimeoutSec', 'restartBaseSec', 'restartMaxSec', 'maxRestartsPerHour', 'backoffResetSec') {
        $v = $cfg[$n]
        if (-not ($v -is [int] -or $v -is [long] -or $v -is [double] -or $v -is [decimal]) -or $v -le 0) {
            throw "kiosk config: $n must be a positive number"
        }
    }
    if ($cfg.restartMaxSec -lt $cfg.restartBaseSec) { throw 'kiosk config: restartMaxSec must be >= restartBaseSec' }
    return [pscustomobject]$cfg
}

# Decide what to do after a child exited. $RecentStarts: start times of that child (newest last).
# Returns Action = Restart | Stop, DelaySec, Reason.
function Get-RestartDecision {
    param(
        [Parameter(Mandatory)][ValidateSet('service', 'app')][string]$Child,
        [Parameter(Mandatory)][int]$ExitCode,
        [datetime[]]$RecentStarts = @(),
        [Parameter(Mandatory)][datetime]$Now,
        [Parameter(Mandatory)]$Config
    )
    if ($Child -eq 'service' -and $script:FatalServiceExit.ContainsKey($ExitCode)) {
        return [pscustomobject]@{ Action = 'Stop'; DelaySec = 0; Reason = "service exit $ExitCode (fatal): $($script:FatalServiceExit[$ExitCode])" }
    }
    $hour = @($RecentStarts | Where-Object { ($Now - $_).TotalSeconds -le 3600 })
    if ($hour.Count -ge $Config.maxRestartsPerHour) {
        return [pscustomobject]@{ Action = 'Stop'; DelaySec = 0; Reason = "$Child restarted $($hour.Count) times in the last hour (limit $($Config.maxRestartsPerHour)); giving up so the problem is visible" }
    }
    # Consecutive quick failures drive the backoff; a long healthy run resets it.
    $quick = @($RecentStarts | Where-Object { ($Now - $_).TotalSeconds -le $Config.backoffResetSec })
    $n = [math]::Max(0, $quick.Count - 1)
    $delay = [math]::Min([double]$Config.restartMaxSec, [double]$Config.restartBaseSec * [math]::Pow(2, [math]::Min($n, 16)))
    return [pscustomobject]@{ Action = 'Restart'; DelaySec = $delay; Reason = "$Child exited with code $ExitCode" }
}

# Quote one argument for a Windows command line (CommandLineToArgvW / MSVC rules). Windows PowerShell 5.1's
# Start-Process -ArgumentList joins an array with spaces WITHOUT quoting, which splits paths such as
# "C:\Program Files\..." into two arguments; every child argument goes through this instead.
function Format-CommandLineArgument {
    param([AllowEmptyString()][string]$Value)
    if ($Value.Length -gt 0 -and $Value -notmatch '[\s"]') { return $Value }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('"')
    $slashes = 0
    foreach ($ch in $Value.ToCharArray()) {
        if ($ch -eq [char]'\') { $slashes++; continue }
        if ($ch -eq [char]'"') { [void]$sb.Append('\' * (2 * $slashes + 1)); [void]$sb.Append('"') }
        else { [void]$sb.Append('\' * $slashes); [void]$sb.Append($ch) }
        $slashes = 0
    }
    [void]$sb.Append('\' * (2 * $slashes))   # backslashes before the closing quote must be doubled
    [void]$sb.Append('"')
    return $sb.ToString()
}

function Join-CommandLine {
    param([string[]]$Arguments = @())
    return (@($Arguments | ForEach-Object { Format-CommandLineArgument $_ }) -join ' ')
}

function Write-KioskLog {
    param([string]$LogFile, [string]$Message)
    $line = '{0:yyyy-MM-dd HH:mm:ss} {1}' -f (Get-Date), $Message
    Write-Host $line
    if ($LogFile) { Add-Content -LiteralPath $LogFile -Value $line -Encoding UTF8 }
}

function Start-KioskChild {
    param([string]$Exe, [string[]]$Arguments, [string]$LogDir, [string]$Tag)
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $out = Join-Path $LogDir "$Tag-$stamp.out.log"
    $err = Join-Path $LogDir "$Tag-$stamp.err.log"
    $sp = @{ FilePath = $Exe; PassThru = $true; RedirectStandardOutput = $out; RedirectStandardError = $err; WindowStyle = 'Hidden' }
    if ($Arguments.Count -gt 0) { $sp.ArgumentList = Join-CommandLine -Arguments $Arguments }
    $proc = Start-Process @sp
    # Windows PowerShell 5.1: without a held handle ExitCode may read as 0/null after the process exits.
    $null = $proc.Handle
    return [pscustomobject]@{ Process = $proc; Out = $out; Err = $err; Started = Get-Date }
}

# Wait until the service reports that the tracker is running (its log says "tracker started").
function Wait-ServiceReady {
    param($Child, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ($Child.Process.HasExited) { return $false }
        foreach ($f in $Child.Out, $Child.Err) {
            if ((Test-Path -LiteralPath $f) -and (Select-String -LiteralPath $f -Pattern 'tracker started' -Quiet)) { return $true }
        }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

# Main loop. $MaxIterations (tests) limits the polling loop; 0 = run until a fatal condition or Stop-Process.
# Returns 0 when asked to stop, 1 when it gave up.
function Invoke-PMTrackSupervisor {
    param([Parameter(Mandatory)]$Config, [int]$MaxIterations = 0, [int]$PollMs = 1000)
    $logDir = $Config.logDir
    if ([string]::IsNullOrWhiteSpace($logDir)) { $logDir = Join-Path $env:LOCALAPPDATA 'PMTrack\kiosk' }
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null
    $log = Join-Path $logDir ('supervisor-{0:yyyyMMdd}.log' -f (Get-Date))
    $state = @{ service = @{ Child = $null; Starts = @(); NextStart = Get-Date }; app = @{ Child = $null; Starts = @(); NextStart = Get-Date } }
    $iter = 0
    try {
        while ($true) {
            $now = Get-Date
            foreach ($which in 'service', 'app') {
                if ($which -eq 'app' -and [string]::IsNullOrWhiteSpace($Config.appExe)) { continue }
                $s = $state[$which]
                if ($null -ne $s.Child -and $s.Child.Process.HasExited) {
                    $s.Child.Process.WaitForExit()
                    $code = $s.Child.Process.ExitCode
                    $d = Get-RestartDecision -Child $which -ExitCode $code -RecentStarts $s.Starts -Now $now -Config $Config
                    Write-KioskLog $log "$($d.Reason); $($d.Action)$(if ($d.Action -eq 'Restart') { " in $($d.DelaySec) s" })"
                    $s.Child = $null
                    if ($d.Action -eq 'Stop') { return 1 }
                    $s.NextStart = $now.AddSeconds($d.DelaySec)
                }
                if ($null -eq $s.Child -and $now -ge $s.NextStart) {
                    $exe = if ($which -eq 'service') { $Config.serviceExe } else { $Config.appExe }
                    $args_ = if ($which -eq 'service') { $Config.serviceArgs } else { $Config.appArgs }
                    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { Write-KioskLog $log "$which executable not found: $exe"; return 1 }
                    $s.Child = Start-KioskChild -Exe $exe -Arguments $args_ -LogDir $logDir -Tag $which
                    $s.Starts = @($s.Starts | Where-Object { ($now - $_).TotalSeconds -le 3600 }) + $now
                    Write-KioskLog $log "started $which (pid $($s.Child.Process.Id))"
                    if ($which -eq 'service') {
                        if (Wait-ServiceReady -Child $s.Child -TimeoutSec $Config.readyTimeoutSec) { Write-KioskLog $log 'service ready (tracker started)' }
                        elseif (-not $s.Child.Process.HasExited) { Write-KioskLog $log "service not ready after $($Config.readyTimeoutSec) s; continuing (the app retries its connection)" }
                    }
                }
            }
            $iter++
            if ($MaxIterations -gt 0 -and $iter -ge $MaxIterations) { return 0 }
            Start-Sleep -Milliseconds $PollMs
        }
    }
    finally {
        foreach ($which in 'app', 'service') {
            $c = $state[$which].Child
            if ($null -ne $c -and -not $c.Process.HasExited) {
                try { $c.Process.Kill() } catch { }
                Write-KioskLog $log "stopped $which"
            }
        }
    }
}

Export-ModuleMember -Function Read-KioskConfig, Get-RestartDecision, Invoke-PMTrackSupervisor, Format-CommandLineArgument, Join-CommandLine
