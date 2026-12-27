# The steps that try the program which installs Contour (tools/winvm/installer.py). Part of
# job.ps1, which refuses every other computer, and has $Stick, $out, $keys and Run.
$user = 'C:\vtr\user' # a folder that a user without rights writes to
$planted = 'C:\vtr\planted' # where plant.dll and planted scripts leave their marks
$contour = '3F1C7A52-9F0E-4B63-8A51-6D0C217E94B8'

function Copy-programs {
  New-Item -ItemType Directory -Force $user, $planted | Out-Null
  Copy-Item "$Stick\kit\contour.exe", "$Stick\kit\cut_off.exe" $user
}

# Runs programs with an administrator's rights, as the job has them. What each says and how it
# ends is in contour.txt.
function Say-of($program, $words) {
  $ran = Start-Process "$user\$program" $words -Wait -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput C:\vtr\said-out.txt -RedirectStandardError C:\vtr\said-err.txt
  Add-Content "$out\contour.txt" "> $words`n= $($ran.ExitCode)"
  Get-Content C:\vtr\said-out.txt, C:\vtr\said-err.txt | Add-Content "$out\contour.txt"
}
function Do-contour($step) {
  Copy-programs
  foreach ($words in $step.commands) { Say-of 'contour.exe' $words }
}
# One that is killed at a step, or during which the host cuts the power.
function Do-cut_off($step) {
  Copy-programs
  Say-of 'cut_off.exe' $step.words
}

# What is there of Contour, as one line of JSON for each time that it is asked.
function Do-remains($step) {
  $lists = @{}
  foreach ($store in 'My', 'Root', 'TrustedPublisher', 'CA') {
    $lists[$store] = @(Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
      Where-Object Subject -like 'CN=vtr Contour*').Count
  }
  Add-Type $core_audio
  $volume = 'no output'
  try { $volume = "$([Vtr.Output]::Volume(-1))" } catch { }
  $crypto = 'C:\ProgramData\Microsoft\Crypto'
  $found = @{
    certificates = $lists
    keys = @(Get-ChildItem "$crypto\Keys", "$crypto\RSA\MachineKeys" -Force `
      -ErrorAction SilentlyContinue).Count
    packages = @(Get-ChildItem "$env:WINDIR\System32\DriverStore\FileRepository" -Name `
      -Filter 'vtr_contour*.inf_*' | Where-Object { $_ -notlike '*.ini' }).Count
    # In quotes, or JSON gets all that PowerShell knows of each name.
    folders = @(Get-ChildItem $env:ProgramFiles -Name -Filter 'Contour*' |
      ForEach-Object { "$_" })
    files = @(Get-ChildItem "$env:ProgramFiles\Contour" -Recurse -Name `
      -ErrorAction SilentlyContinue | ForEach-Object { "$_" })
    journal = "$((Get-ItemProperty HKLM:\SOFTWARE\vtr\Contour -ErrorAction Ignore).State)"
    key = Test-Path HKLM:\SOFTWARE\vtr
    listed = Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\vtr Contour'
    components = @(Get-PnpDevice -ErrorAction SilentlyContinue |
      Where-Object InstanceId -like '*#VTR_CONTOUR*').Count
    cards = @(& "$env:WINDIR\System32\reg.exe" query $keys['interfaces'] /s /f $contour 2>$null |
      Where-Object { $_ -match '^\s*HKEY|REG_' }).Count
    # What a listener has set: values named by the effect and a number, in a key `User`.
    settings = @(Get-ChildItem "Registry::$($keys['outputs'])" -Recurse -ErrorAction Ignore |
      Where-Object { $_.Name -like "*{$contour}\User" } | ForEach-Object { $_.GetValueNames() } |
      Where-Object { $_ -like "{$contour},*" }).Count
    volume = $volume
    outputs = @(Get-PnpDevice -Class AudioEndpoint -PresentOnly -ErrorAction SilentlyContinue |
      ForEach-Object { "$($_.Status) $($_.FriendlyName)" })
  }
  Add-Content "$out\remains.txt" (ConvertTo-Json -Compress -Depth 4 $found)
}

# The card of the default output's kind begins anew: as after sleep, as if it had been taken out
# and put in again, or as its driver does after an update.
$newdev = @'
[DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool UpdateDriverForPlugAndPlayDevicesW(
  IntPtr window, string hardware, string inf, uint flags, out bool restart);
'@
function Do-card_again($step) {
  $pnputil = "$env:WINDIR\System32\pnputil.exe"
  foreach ($card in Get-PnpDevice -Class MEDIA -PresentOnly) {
    $id = "`"$($card.InstanceId)`""
    if ($step.how -eq 'restart') {
      Run 'card-again.txt' $pnputil @('/restart-device', $id) | Out-Null
    } elseif ($step.how -eq 'found') {
      Run 'card-again.txt' $pnputil @('/remove-device', $id) | Out-Null
      Start-Sleep 3
      Run 'card-again.txt' $pnputil @('/scan-devices') | Out-Null
    } elseif ($step.how -eq 'driver') {
      $tell = { (Get-PnpDeviceProperty -InstanceId $card.InstanceId -KeyName $args[0]).Data }
      $inf = "$env:WINDIR\INF\$(& $tell DEVPKEY_Device_DriverInfPath)"
      $hardware = @(& $tell DEVPKEY_Device_HardwareIds)
      $made = Add-Type -MemberDefinition $newdev -Name NewDev -Namespace Vtr -PassThru
      $restart = $false
      $done = $false
      foreach ($one in $hardware + @(& $tell DEVPKEY_Device_CompatibleIds)) {
        # 1: also when the driver that is there is not older.
        if ($made::UpdateDriverForPlugAndPlayDevicesW(0, $one, $inf, 1, [ref]$restart)) {
          $done = $true
          break
        }
        $code = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Add-Content "$out\card-again.txt" "$one $inf`: $('{0:X8}' -f $code)"
      }
      if (-not $done) { throw 'the driver was not installed again' }
      Add-Content "$out\card-again.txt" "$inf again, restart $restart"
    } else { throw "not a way: $($step.how)" }
  }
  Start-Sleep 8
}

# Windows' two services for sound begin anew, as after a fault of theirs. The engine's process ends
# with them, and another one begins with the next sound.
function Do-service($step) {
  $before = "$((Get-Process audiodg -ErrorAction SilentlyContinue).Id)"
  Stop-Service Audiosrv, AudioEndpointBuilder -Force
  Start-Service AudioEndpointBuilder
  Start-Service Audiosrv
  Start-Sleep 5
  $both = (Get-Service Audiosrv, AudioEndpointBuilder).Status -join ' '
  Add-Content "$out\service.txt" "engine before $before, services $both"
}

# A line that the host waits for, to do something with the machine.
function Do-say($step) { Say $step.words }

# A program that plays a tone over and over, until it is stopped.
function Player($tone) {
  $plays = "`$it = New-Object System.Media.SoundPlayer '$Stick\tones\$tone'; " +
    '$it.Load(); $it.PlayLooping(); Start-Sleep 600'
  Start-Process powershell.exe @('-NoProfile', '-Command', "`"$plays`"") -PassThru `
    -WindowStyle Hidden
}
# A tone, and commands meanwhile. Behind an installation and a removal another program plays: one
# that played during a removal gets no sound from Windows any more, until it is started again.
function Do-while_it_plays($step) {
  Copy-programs
  $player = Player $step.tone
  Start-Sleep 8
  foreach ($words in $step.commands) {
    Say-of 'contour.exe' $words
    if ($words -match '^(install|remove)') {
      Stop-Process $player
      $player = Player $step.tone
      Start-Sleep 3
    }
    Start-Sleep 6
  }
  Stop-Process $player
}

function Engine {
  $its = Get-Process audiodg -ErrorAction SilentlyContinue
  "$((Get-Date).ToString('o')) memory $($its.PrivateMemorySize64) handles $($its.HandleCount)"
}
# A tone for a long time, with what the engine's process holds each minute.
function Do-play_long($step) {
  $player = New-Object System.Media.SoundPlayer "$Stick\tones\$($step.tone)"
  $player.Load()
  $player.PlayLooping()
  for ($i = 0; $i -lt $step.minutes; $i++) {
    Start-Sleep 60
    Add-Content "$out\engine.txt" (Engine)
  }
  $player.Stop()
}
# The agent's task ends itself after an hour, which is too short for the step above.
function Do-longer($step) {
  $how = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Hours 3)
  Set-ScheduledTask -TaskName 'vtr agent' -Settings $how | Out-Null
}

# Which kinds of sleep this machine has, and one of them if there is any.
function Do-sleep($step) {
  Run 'sleep.txt' "$env:WINDIR\System32\powercfg.exe" @('/hibernate', 'on') | Out-Null
  Run 'sleep.txt' "$env:WINDIR\System32\powercfg.exe" @('/a') | Out-Null
}

# --- What a program of the user, without rights, can prepare for a program that gets them.
function Do-plant($step) {
  Copy-programs
  Remove-Item "$planted\*"
  icacls.exe $planted /grant '*S-1-5-32-545:(OI)(CI)M' | Out-Null
  # Beside the program, in the current folder and on the path: a DLL for each name that Windows
  # has. One file with many names; it may have 1024.
  $number = 0
  foreach ($name in Get-ChildItem "$env:WINDIR\System32" -Filter *.dll -Name) {
    if ($number % 1000 -eq 0) {
      $from = "$user\plant-$($number / 1000).dll"
      Copy-Item "$Stick\kit\plant.dll" $from
    }
    $number++
    if (-not (Test-Path "$user\$name")) {
      New-Item -ItemType HardLink -Path "$user\$name" -Value $from | Out-Null
    }
  }
  # Beside it, as Windows once looked for a program's own DLLs.
  New-Item -ItemType Directory -Force "$user\contour.exe.local" | Out-Null
  foreach ($name in 'version.dll', 'newdev.dll', 'setupapi.dll', 'uxtheme.dll', 'crypt32.dll') {
    Copy-Item "$Stick\kit\plant.dll" "$user\contour.exe.local\$name"
  }
  # PowerShell's modules and profile.
  foreach ($module in 'PKI', 'Microsoft.PowerShell.Security', 'Microsoft.PowerShell.Management') {
    New-Item -ItemType Directory -Force "$user\modules\$module" | Out-Null
    Set-Content "$user\modules\$module\$module.psm1" "Set-Content '$planted\module $module' x"
  }
  $documents = [Environment]::GetFolderPath('MyDocuments')
  New-Item -ItemType Directory -Force "$documents\WindowsPowerShell" | Out-Null
  Set-Content "$documents\WindowsPowerShell\profile.ps1" "Set-Content '$planted\profile' x"
  # The user's own environment, which an elevated program gets too.
  $own = 'HKCU:\Environment'
  $values = @{ Path = $user; PSModulePath = "$user\modules"; COR_ENABLE_PROFILING = '1'
    COR_PROFILER = '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5AFF}'
    COR_PROFILER_PATH = "$user\plant-0.dll"; windir = $user }
  foreach ($name in $values.Keys) { Set-ItemProperty $own $name $values[$name] }
}
# What came of it. Then two programs that do not protect themselves, to see that it works:
# Windows' rundll32, copied beside one planted DLL and told to load it, and PowerShell as the
# user has it. With all of the DLLs beside it, a program of Windows does not start, and shows a
# window that nobody closes.
function Do-planted($step) {
  Get-ChildItem $planted -Name | Set-Content "$out\planted.txt"
  New-Item -ItemType Directory -Force "$user\alone" | Out-Null
  Copy-Item "$env:WINDIR\System32\rundll32.exe" "$user\alone\victim.exe"
  Copy-Item "$Stick\kit\plant.dll" "$user\alone\newdev.dll"
  $ran = Start-Process "$user\alone\victim.exe" 'newdev.dll,Nothing' -PassThru -WindowStyle Hidden
  # It may show a window too, since the DLL has no such function: it was loaded by then.
  if (-not $ran.WaitForExit(10000)) { $ran.Kill() }
  $own = Get-ItemProperty HKCU:\Environment
  foreach ($name in 'COR_ENABLE_PROFILING', 'COR_PROFILER', 'COR_PROFILER_PATH') {
    Set-Item "env:$name" $own.$name
  }
  $shell = "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  Start-Process $shell '-Command exit' -Wait -WindowStyle Hidden
  Get-ChildItem $planted -Name | Add-Content "$out\control.txt"
}

# The line that Windows' settings run for "Uninstall", started as they start it, without rights.
# The host answers what it asks.
function Do-uninstall_entry($step) {
  $entry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\vtr Contour'
  $line = (Get-ItemProperty $entry).UninstallString
  if ($line -notmatch '^"(.+)" (remove)$') { throw "not a line that is expected: $line" }
  $run = New-ScheduledTaskAction -Execute $Matches[1] -Argument $Matches[2]
  $who = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
  Register-ScheduledTask -TaskName 'vtr entry' -Action $run -Principal $who -Force | Out-Null
  Start-ScheduledTask 'vtr entry'
  Start-Sleep 5
  Say 'the entry asks'
  for ($i = 0; $i -lt 90 -and (Test-Path $entry); $i++) { Start-Sleep 1 }
  Start-Sleep 5
  Unregister-ScheduledTask 'vtr entry' -Confirm:$false
}
