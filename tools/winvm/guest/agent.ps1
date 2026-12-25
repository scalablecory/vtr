# What the virtual machine does at each start: the job on its USB stick, and then it switches
# itself off. For the machine of tools/winvm only. Windows PowerShell 5.1.
#
#   agent.ps1 -Install    once, at the first logon: from then on at each logon
param([switch]$Install)
$ErrorActionPreference = 'Stop'

function Say($text) {
  # Lines on COM1 are for a person who watches; the results go to the stick.
  try {
    $port = New-Object System.IO.Ports.SerialPort 'COM1', 115200
    $port.Open()
    $port.WriteLine("vtr: $text")
    $port.Close()
  } catch { }
}

if ($Install) {
  New-Item -ItemType Directory -Force C:\vtr | Out-Null
  Copy-Item $PSCommandPath C:\vtr\agent.ps1
  # A display, a disk or a machine that sleeps would end a recording.
  powercfg.exe /change monitor-timeout-ac 0
  powercfg.exe /change standby-timeout-ac 0
  powercfg.exe /hibernate off
  $run = New-ScheduledTaskAction -Execute powershell.exe -Argument `
    '-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\vtr\agent.ps1'
  $when = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
  $who = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Highest
  $how = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Hours 1)
  Register-ScheduledTask -TaskName 'vtr agent' -Action $run -Trigger $when -Principal $who `
    -Settings $how -Force | Out-Null
  Say 'the agent is installed'
}

$stick = $null
for ($i = 0; $i -lt 60 -and -not $stick; $i++) {
  $volume = Get-Volume -FileSystemLabel VTRFILES -ErrorAction SilentlyContinue
  if ($volume.DriveLetter) { $stick = "$($volume.DriveLetter):" } else { Start-Sleep 1 }
}
if ($stick) {
  try {
    & "$stick\guest\job.ps1" -Stick $stick
    Set-Content "$stick\out\done.txt" 'yes'
    Say 'done'
  } catch {
    $_ | Format-List * -Force | Out-String | Set-Content "$stick\out\error.txt"
    Say "failed: $_"
  }
  Write-VolumeCache -DriveLetter $stick[0]
} else {
  Say 'no stick'
}
Stop-Computer -Force
