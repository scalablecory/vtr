# Installs the two copies of the Hyper-V runner, or with -Remove takes all of it out again.
# Needs elevation once.
#
# It copies runner.ps1 into two folders of C:\Program Files, where only administrators can
# change it, and registers a scheduled task for each that runs it elevated, on demand only. The
# user it is for can then start these two tasks, and nothing else, without a prompt.
#
# What was installed before stays as it is until the new copies are there and could run; when a
# later step fails it is put back. Its results are kept. Starting this again does no harm.
param(
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$User,   # DOMAIN\name, who may start them
  # That user's folder for requests and images; the databases' machine has the one with
  # "-databases" behind its name.
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$Inbox,
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$Sha256, # of runner.ps1, as it was reviewed
  [Parameter(Mandatory, ParameterSetName = 'remove')][switch]$Remove,  # results too
  [string]$Into = [Environment]::GetFolderPath('ProgramFiles')         # another for install_check.ps1 alone
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Folders by the system's calls, not by variables that the user's settings can replace.
$system = [Environment]::SystemDirectory
$env:PSModulePath = "$system\WindowsPowerShell\v1.0\Modules"

# minutes: the longest run that runner.ps1's $machines allows, and time to delete the machine.
$copies = @(
  @{ vm = 'vtr-test'; root = "$Into\vtr-hyperv"; task = 'hyperv-runner'; inbox = "$Inbox"; minutes = 75 },
  @{ vm = 'vtr-databases'; root = "$Into\vtr-hyperv-databases"; task = 'hyperv-databases'; inbox = "$Inbox-databases"; minutes = 735 }
)

function delete($folder) { if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force } }
function task_of($copy) { Get-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task -ErrorAction SilentlyContinue }

# The results of an earlier installation, next to those that are there already.
function keep_results($from, $to) {
  if (-not (Test-Path -LiteralPath "$from\out")) { return }
  $kept = @(Get-ChildItem -LiteralPath "$from\out" -Force | Where-Object { -not (Test-Path -LiteralPath "$to\out\$($_.Name)") })
  $kept | ForEach-Object { Move-Item -LiteralPath $_.FullName -Destination "$to\out\$($_.Name)" }
  if ($kept.Count) { "  kept $($kept.Count) earlier results in $to\out" }
}

# What an installation that was cut off left: ROOT.new is not in use, ROOT.old was in use.
function tidy($copy) {
  $root = $copy.root
  delete "$root.new"
  if (-not (Test-Path -LiteralPath "$root.old")) { return }
  if (Test-Path -LiteralPath $root) {
    keep_results "$root.old" $root
    delete "$root.old"
  } else {
    Move-Item -LiteralPath "$root.old" -Destination $root
    "  put back $root, which an earlier start left aside"
  }
}

function register($copy) {
  # A console without a window: powershell.exe's own -WindowStyle Hidden hides one that is on the
  # screen already, a flicker at each run. conhost.exe ends with the script, but not its status.
  $powershell = "$system\WindowsPowerShell\v1.0\powershell.exe"
  $action = New-ScheduledTaskAction -Execute "$system\conhost.exe" `
    -Argument "--headless `"$powershell`" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$($copy.root)\runner.ps1`"" `
    -WorkingDirectory $copy.root
  $principal = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Highest
  $settings = New-ScheduledTaskSettingsSet -MultipleInstances IgnoreNew -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes $copy.minutes)
  [void](Register-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task -Action $action -Principal $principal `
    -Settings $settings -Force `
    -Description "Runs a vtr image in the Hyper-V VM $($copy.vm) and deletes the VM. On demand only.")
}

if ($Remove) {
  $failed = 0
  foreach ($copy in $copies) {
    try {
      if ($task = task_of $copy) {
        if ($task.State -eq 'Running') { Stop-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task }
        Unregister-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task -Confirm:$false
        "removed the task \vtr\$($copy.task)"
      }
      $runner = "$($copy.root)\runner.ps1"
      if (Test-Path -LiteralPath $runner) {
        # Its VM, if a run was cut off. A runner from before there were two does not know the word,
        # and would start a run: PowerShell does not refuse a word that such a script does not name.
        if ((Get-Command -Name $runner).Parameters.ContainsKey('Clear')) { & $runner -Clear }
        else { "  a VM named $($copy.vm) was not looked for: this runner is an older one" }
      }
      foreach ($folder in $copy.root, "$($copy.root).new", "$($copy.root).old") {
        if (Test-Path -LiteralPath $folder) { delete $folder; "removed $folder" }
      }
    } catch { ++$failed; "NOT removed: $($copy.vm): $($_.Exception.Message)" }
  }
  if (-not $failed) { 'nothing of the runner is left' }
  exit $failed
}

$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
if ($me -ne $User) { throw "elevated as $me, not as $User" }
foreach ($copy in $copies) {
  $copy.before = task_of $copy
  if ($copy.before -and $copy.before.State -eq 'Running') { throw "a run of $($copy.vm) goes on: start this again when it has ended. Nothing was changed." }
}

# 1. The new copies beside the old ones, and whether they could run.
$copies | ForEach-Object { tidy $_ }
try {
  foreach ($copy in $copies) {
    $new = "$($copy.root).new"
    [void](New-Item -ItemType Directory -Path $new, "$new\work", "$new\out")
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Destination "$new\runner.ps1"
    # The copy, which nobody can change now, is what is checked.
    if ((Get-FileHash -LiteralPath "$new\runner.ps1" -Algorithm SHA256).Hash -ne $Sha256) { throw 'runner.ps1 is not the file that was reviewed' }
    @{ inbox = $copy.inbox; vm = $copy.vm } | ConvertTo-Json | Set-Content -LiteralPath "$new\config.json" -Encoding UTF8
    & "$new\runner.ps1" -Clear # a VM of ours that a run left, since none goes on
    & "$new\runner.ps1" -Ready
  }
} catch {
  $why = $_.Exception.Message
  $copies | ForEach-Object { delete "$($_.root).new" }
  throw "$why. What was installed before is as it was."
}
'the new copies are there, and could run'

# 2. They take the old ones' place. Whatever fails puts these back.
foreach ($copy in $copies) { $copy.xml = $(if ($copy.before) { Export-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task }); $copy.placed = $false }
try {
  foreach ($copy in $copies) {
    if (Test-Path -LiteralPath $copy.root) { Move-Item -LiteralPath $copy.root -Destination "$($copy.root).old" }
    Move-Item -LiteralPath "$($copy.root).new" -Destination $copy.root
    $copy.placed = $true
    register $copy
  }
  foreach ($copy in $copies) {
    $task = task_of $copy
    if (-not $task -or -not $task.Actions[0].Arguments.Contains("$($copy.root)\runner.ps1")) { throw "the task \vtr\$($copy.task) is not as it should be" }
    & "$($copy.root)\runner.ps1" -Ready
  }
} catch {
  $why = $_.Exception.Message
  foreach ($copy in $copies) {
    if ($copy.placed) { delete $copy.root }
    if (Test-Path -LiteralPath "$($copy.root).old") { Move-Item -LiteralPath "$($copy.root).old" -Destination $copy.root }
    delete "$($copy.root).new"
    if ($copy.xml) {
      [void](Register-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task -Xml $copy.xml -User $User -Force)
    } elseif (task_of $copy) { Unregister-ScheduledTask -TaskPath '\vtr\' -TaskName $copy.task -Confirm:$false }
  }
  throw "$why. What was installed before is back."
}

# 3. The old results go to the new copy. This is not worth a way back: the runner works already.
foreach ($copy in $copies) {
  "$($copy.vm): installed in $($copy.root), started by \vtr\$($copy.task), at most $($copy.minutes) minutes a run"
  "  takes its requests from $($copy.inbox)"
  try { tidy $copy } catch { "  $($copy.root).old is still there ($($_.Exception.Message)); starting this again tidies it" }
}
'done. install.ps1 -Remove, elevated, takes all of it away.'
