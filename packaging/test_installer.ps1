# Installs, updates and removes SimpleAVShow silently for the current user and checks each step.
# Refuses to run where SimpleAVShow is already installed.
param([Parameter(Mandatory)][string]$Setup)
$ErrorActionPreference = 'Stop'
$classes = 'HKCU:\Software\Classes'
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{49FCD5AD-F1C0-485F-8FDD-A2D64B2B7DB0}_is1'
if (Test-Path $uninstallKey) { throw 'SimpleAVShow is already installed for this user.' }
$work = Join-Path ([IO.Path]::GetTempPath()) "savshow-installer-$PID"
New-Item -ItemType Directory $work | Out-Null
$app = Join-Path $work 'app folder'
$exe = Join-Path $app 'bin\simpleavshow.exe'
$setupPath = (Resolve-Path $Setup).Path

function Check($condition, $message) { if (!$condition) { throw $message } }
function RunSetup([string[]]$extra) {
    $arguments = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$work\setup.log`"") + $extra
    # -Wait would also wait for the app that an update opens again.
    $process = Start-Process $setupPath -ArgumentList $arguments -PassThru
    $null = $process.Handle # Keeps the exit code readable.
    if (!$process.WaitForExit(300000)) { throw 'Setup did not finish.' }
    if ($process.ExitCode -ne 0 -and (Test-Path "$work\setup.log")) { Get-Content "$work\setup.log" -Tail 40 | Write-Host }
    $process.ExitCode
}

Check ((RunSetup "/DIR=`"$app`"") -eq 0) 'Installation failed.'
Check (Test-Path $exe) 'The app was not installed.'
Check (Test-Path "$app\unins000.exe") 'The app recognizes an installed copy by unins000.exe, which is missing.'
Check (!(Test-Path "$app\SimpleAVShow.exe")) 'The portable starter does not belong in the installed app.'
Check (Test-Path "$([Environment]::GetFolderPath('Programs'))\SimpleAVShow.lnk") 'The Start menu entry is missing.'
$command = (Get-Item "$classes\SimpleAVShow.Show\shell\open\command").GetValue('')
Check ($command -eq "`"$exe`" `"%1`"") "Unexpected .savshow command: $command"

$env:QT_QPA_PLATFORM = 'offscreen'
$process = Start-Process $exe -ArgumentList '--demo', '--screenshot', "`"$work\installed.png`"" -Wait -PassThru
Check ($process.ExitCode -eq 0 -and (Test-Path "$work\installed.png")) 'The installed app did not start.'

# While SimpleAVShow runs, an update must refuse instead of closing it.
$running = Start-Process $exe -ArgumentList '--demo' -PassThru
Start-Sleep 5
Check ((RunSetup @()) -ne 0) 'Setup did not refuse to run next to a running SimpleAVShow.'
Check (!$running.HasExited) 'Setup closed a running SimpleAVShow.'
Stop-Process $running; $running.WaitForExit()

# An update finds the folder by itself, removes files the new version no longer has, and opens the app again.
$stale = "$app\bin\old-library.dll", "$app\plugins\old-plugin.dll"
$stale | ForEach-Object { Set-Content $_ 'stale' }
Set-Content "$app\bin\my show.savshow" 'mine'
Check ((RunSetup '/RELAUNCH=1') -eq 0) 'Update failed.'
$stale | ForEach-Object { Check (!(Test-Path $_)) "The update left $_ behind." }
Check (Test-Path $exe) 'The update did not install the app.'
Check (Test-Path "$app\bin\my show.savshow") 'The update deleted a file of the user.'
Start-Sleep 5
$relaunched = Get-Process simpleavshow -ErrorAction SilentlyContinue | Where-Object Path -eq $exe
Check $relaunched 'The update did not open SimpleAVShow again.'
$relaunched | Stop-Process; $relaunched | Wait-Process

Start-Process "$app\unins000.exe" -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait
for ($i = 0; $i -lt 30 -and (Test-Path $exe); $i++) { Start-Sleep 1 }
Check (!(Test-Path $exe)) 'The app was not removed.'
Check (!(Test-Path $uninstallKey)) 'The uninstall entry was not removed.'
Check (!(Test-Path "$classes\SimpleAVShow.Show")) 'The file type was not removed.'
Remove-Item $work -Recurse -Force
Write-Host 'Installer test passed.'
