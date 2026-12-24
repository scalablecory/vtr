# Installs the Hyper-V test runner, or with -Remove takes it out again. Needs elevation once.
#
# It copies runner.ps1 to C:\Program Files\vtr-hyperv, where only administrators can change
# it, and registers one scheduled task that runs it elevated, on demand only. The user it is
# for can then start that task, and nothing else, without a prompt.
param(
  [Parameter(Mandatory)][string]$User,   # DOMAIN\name, who may start it
  [Parameter(Mandatory)][string]$Inbox,  # that user's folder for requests and images
  [Parameter(Mandatory)][string]$Sha256, # of runner.ps1, as it was reviewed
  [switch]$Remove
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Folders by the system's calls, not by variables that the user's settings can replace.
$system = [Environment]::SystemDirectory
$env:PSModulePath = "$system\WindowsPowerShell\v1.0\Modules"
$root = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'vtr-hyperv'
$task = @{ TaskPath = '\vtr\'; TaskName = 'hyperv-runner' }

if ($Remove) {
  Unregister-ScheduledTask @task -Confirm:$false -ErrorAction SilentlyContinue
  if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
  exit 0
}
if (Test-Path -LiteralPath $root) { throw "$root exists already: remove it first" }
$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
if ($me -ne $User) { throw "elevated as $me, not as $User" }

# A failure from here on leaves nothing behind.
trap { if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }; break }
[void](New-Item -ItemType Directory -Path $root, "$root\work", "$root\out")
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Destination "$root\runner.ps1"
# The copy, which nobody can change now, is what is checked.
if ((Get-FileHash -LiteralPath "$root\runner.ps1" -Algorithm SHA256).Hash -ne $Sha256) {
  throw 'runner.ps1 is not the file that was reviewed'
}
@{ inbox = $Inbox } | ConvertTo-Json | Set-Content -LiteralPath "$root\config.json" -Encoding UTF8

# A console without a window: powershell.exe's own -WindowStyle Hidden hides one that is on the
# screen already, a flicker at each run. conhost.exe ends with the script, but not its status.
$powershell = "$system\WindowsPowerShell\v1.0\powershell.exe"
$action = New-ScheduledTaskAction -Execute "$system\conhost.exe" `
  -Argument "--headless `"$powershell`" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$root\runner.ps1`"" `
  -WorkingDirectory $root
$principal = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -MultipleInstances IgnoreNew -AllowStartIfOnBatteries `
  -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 75)
[void](Register-ScheduledTask @task -Action $action -Principal $principal -Settings $settings `
  -Description 'Runs a vtr test image in the Hyper-V VM vtr-test and deletes the VM. On demand only.')
