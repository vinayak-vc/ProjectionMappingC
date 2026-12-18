# PMTrack kiosk supervisor (M7-02 / M7-03, service side)

Power on -> tracker and app running, no keyboard. Plan section 8.

**Boot chain:** Windows auto-login -> scheduled task at logon -> `Start-PMTrackKiosk.ps1` -> starts `PMTrackService.exe`
(waits for "tracker started" in its log), then the Unity player; restarts whichever exits.

## Set up
1. Copy `kiosk.sample.json` to `kiosk.json` and edit the paths (rig, catalogue, player, log folder).
2. Optional: `powershell -File Test-PMTrackKiosk.ps1` (self-test, no camera or Unity needed).
3. Register at logon (current user only, no admin): `powershell -File Install-PMTrackKiosk.ps1`. Remove with `-Remove`.
4. Windows auto-login is an OS setting you choose yourself (`netplwiz`, or the Autologon tool from Sysinternals). The
   supervisor does not touch passwords or system settings.

## Behaviour
| Event | Reaction |
|---|---|
| Service exits with 2, 3, 4 or 5 (bad arguments, security policy, rig or catalogue not loadable) | **Stops** and logs why: restarting cannot fix it |
| Service exits with 6 (no camera), 7 (port busy), 8 (internal) or anything else | Restarts with backoff `restartBaseSec` doubling up to `restartMaxSec`; a quiet `backoffResetSec` resets it |
| More than `maxRestartsPerHour` starts of one child in an hour | **Stops** (exit code 1) so the fault is visible instead of looping |
| App exits | Restarts the app only; the service keeps tracking, the app reconnects and gets the next snapshot |
| Service restarts | The app shows "tracking restarting" and resumes (Unity side, card M7-03u) |
| Ctrl+C / task stopped | Stops both children |

Child arguments are quoted with the standard Windows rules (Windows PowerShell 5.1's `Start-Process -ArgumentList`
would split a path such as `C:\Program Files\...` into two arguments), so install paths may contain spaces.

Logs: `<logDir>\supervisor-YYYYMMDD.log` plus one `service-*.out/err.log` and `app-*.out/err.log` per start.
The service itself rotates its own log (`--log-dir`). The supervisor gives up with exit code 1 on fatal errors; the
scheduled task retries three times a minute apart, so check the supervisor log.

## Tracker-side flags (plan section 8)
The service sends `/pm/v1/status i` with every stats message: bit 1 calibration drift, bit 2 low depth coverage
(under 60 % of the play area has depth: sunlight or IR flooding), bit 4 overload (perception p95 over 28 ms: glyph
detection then runs on every second frame). Camera loss shows as `deviceState` 3 while the tracker reconnects.
