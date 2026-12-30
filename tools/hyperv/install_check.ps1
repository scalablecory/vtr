# Runs install.ps1, the copy beside this file, unmodified and unelevated, into a folder of its
# own, against a fake Hyper-V module and a fake task scheduler. A manual check, for Windows
# PowerShell, of some seconds.
#
#   powershell -ExecutionPolicy Bypass -File install_check.ps1 -Folder C:\a\new\folder
#
# Nothing here reaches the real scheduler or the real Hyper-V, so it does not show whether they
# accept what is asked. Exit status: the number of checks that failed.
param([Parameter(Mandatory)][string]$Folder) # new or empty
$ErrorActionPreference = 'Stop'

if ((Test-Path -LiteralPath $Folder) -and (Get-ChildItem -LiteralPath $Folder -Force)) { throw "$Folder is not empty" }
[void](New-Item -ItemType Directory -Force -Path $Folder)
$Folder = (Resolve-Path -LiteralPath $Folder).ProviderPath
$mark = 'made by vtr hyperv-runner; deleted after each run'
$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
$sha = (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Algorithm SHA256).Hash

# tasks by name; vms by name, each with its mark; fail: the task that cannot be registered.
$global:fake = @{ tasks = @{}; vms = @{}; fail = '' }

function global:New-ScheduledTaskAction { param($Execute, $Argument, $WorkingDirectory) [pscustomobject]@{ Execute = $Execute; Arguments = $Argument } }
function global:New-ScheduledTaskPrincipal { param($UserId, $LogonType, $RunLevel) "$UserId $LogonType $RunLevel" }
function global:New-ScheduledTaskSettingsSet {
  param($MultipleInstances, [switch]$AllowStartIfOnBatteries, [switch]$DontStopIfGoingOnBatteries, $ExecutionTimeLimit)
  "$MultipleInstances $($ExecutionTimeLimit.TotalMinutes)"
}
function global:Register-ScheduledTask {
  param($TaskPath, $TaskName, $Action, $Principal, $Settings, $Description, $Xml, $User, [switch]$Force)
  if ($TaskName -eq $global:fake.fail -and -not $Xml) { throw 'the scheduler said no' }
  if ($global:fake.tasks[$TaskName] -and -not $Force) { throw 'the task exists' }
  $global:fake.tasks[$TaskName] = $(if ($Xml) { $Xml } else {
      [pscustomobject]@{ State = 'Ready'; Actions = @($Action); Principal = $Principal; Settings = $Settings } })
}
function global:Get-ScheduledTask { [CmdletBinding()] param($TaskPath, $TaskName) $global:fake.tasks[$TaskName] }
function global:Export-ScheduledTask { param($TaskPath, $TaskName) $global:fake.tasks[$TaskName] }
function global:Stop-ScheduledTask { param($TaskPath, $TaskName) $global:fake.tasks[$TaskName].State = 'Ready' }
function global:Unregister-ScheduledTask { [CmdletBinding(SupportsShouldProcess)] param($TaskPath, $TaskName) $global:fake.tasks.Remove($TaskName) }
New-Module -Name 'Hyper-V' -ScriptBlock {
  function Get-VM {
    param($Id)
    foreach ($name in @($global:fake.vms.Keys)) {
      if (-not $Id -or $Id -eq $name) { [pscustomobject]@{ Name = $name; Id = $name; Notes = $global:fake.vms[$name]; State = 'Off' } }
    }
  }
  function Get-VMSwitch { param($Name) $Name }
  function Stop-VM { param($VM, [switch]$TurnOff, [switch]$Force) }
  function Remove-VM { param($VM, [switch]$Force) $global:fake.vms.Remove($VM.Name) }
  Export-ModuleMember -Function *-*
} | Import-Module -Global

$failures = 0
function check($what, $good) {
  if ($good) { "  ok   $what" } else { "  FAIL $what"; ++$script:failures }
}

# A new place for each case: $into. $names has all that is in it, one level deep.
function place($name) {
  $script:into = Join-Path $Folder $name
  [void](New-Item -ItemType Directory -Path $into)
  $global:fake.tasks = @{}
  $global:fake.vms = @{}
  $global:fake.fail = ''
  "$name"
}
# What stood there before there were two: another runner.ps1, no vm in its config, two results.
# Like the real one it takes one word, and with another that it doesn't know it runs.
$old_text = 'param([switch]$CheckOnly) throw "the old one ran"'
function old_one($root = "$into\vtr-hyperv") {
  [void](New-Item -ItemType Directory -Path $root, "$root\work", "$root\out\r1", "$root\out\r2")
  Set-Content -LiteralPath "$root\runner.ps1" -Value $old_text
  Set-Content -LiteralPath "$root\config.json" -Value '{"inbox":"C:\\in"}'
  Set-Content -LiteralPath "$root\out\r1\console.txt" -Value 'said long ago'
  $global:fake.tasks['hyperv-runner'] = [pscustomobject]@{ State = 'Ready'; Actions = @(); Principal = 'old' }
}
function run_install($words = @{}) {
  $all = @{ User = $me; Inbox = 'C:\in'; Sha256 = $sha; Into = $into }
  if ($words.ContainsKey('Remove')) { $all = @{ Into = $into } }
  foreach ($key in $words.Keys) { $all[$key] = $words[$key] }
  try { $said = @(& (Join-Path $PSScriptRoot 'install.ps1') @all) } catch { $said = @("threw: $($_.Exception.Message)") }
  $script:said = $said -join "`n"
  $said | ForEach-Object { "       $_" }
  $script:names = @(Get-ChildItem -LiteralPath $into -Force | ForEach-Object { $_.Name } | Sort-Object) -join ' '
}
function is_new($folder) { (Get-FileHash -LiteralPath "$into\$folder\runner.ps1" -Algorithm SHA256).Hash -eq $sha }
function check_installed {
  check 'both folders and no other' ($names -eq 'vtr-hyperv vtr-hyperv-databases')
  check 'with the reviewed runner' ((is_new 'vtr-hyperv') -and (is_new 'vtr-hyperv-databases'))
  $first = Get-Content -LiteralPath "$into\vtr-hyperv\config.json" -Raw | ConvertFrom-Json
  $second = Get-Content -LiteralPath "$into\vtr-hyperv-databases\config.json" -Raw | ConvertFrom-Json
  check 'each with its machine and its inbox' ("$($first.vm) $($first.inbox) $($second.vm) $($second.inbox)" -eq 'vtr-test C:\in vtr-databases C:\in-databases')
  $tasks = $global:fake.tasks
  check 'two tasks' ((@($tasks.Keys | Sort-Object) -join ' ') -eq 'hyperv-databases hyperv-runner')
  check 'each starts its own copy' ($tasks['hyperv-runner'].Actions[0].Arguments.Contains("`"$into\vtr-hyperv\runner.ps1`"") -and $tasks['hyperv-databases'].Actions[0].Arguments.Contains("`"$into\vtr-hyperv-databases\runner.ps1`""))
  check 'for this user, elevated, with its time' ("$($tasks['hyperv-runner'].Principal) $($tasks['hyperv-runner'].Settings) $($tasks['hyperv-databases'].Settings)" -eq "$me Interactive Highest IgnoreNew 75 IgnoreNew 735")
}
function check_old_stays {
  check 'the old one is as it was, and nothing beside it' ($names -eq 'vtr-hyperv' -and (Get-Content -LiteralPath "$into\vtr-hyperv\runner.ps1") -eq $old_text)
  check 'with its results and its task' ((Test-Path "$into\vtr-hyperv\out\r1\console.txt") -and (@($global:fake.tasks.Keys) -join ' ') -eq 'hyperv-runner' -and $global:fake.tasks['hyperv-runner'].Principal -eq 'old')
}
function has_results { (Get-Content -LiteralPath "$into\vtr-hyperv\out\r1\console.txt") -eq 'said long ago' -and (Test-Path "$into\vtr-hyperv\out\r2") }

place 'fresh'
run_install
check_installed

place 'over the old one'
old_one
run_install
check_installed
check 'its results are kept' (has_results)
run_install
'  a second time'
check_installed
check 'its results are still there' (has_results)

place 'another runner than the reviewed one'
old_one
run_install @{ Sha256 = 'ab' * 32 }
check 'it says so' ($said -match 'not the file that was reviewed')
check_old_stays

place 'another user'
old_one
run_install @{ User = 'SOMEBODY\else' }
check 'it says so' ($said -match 'not as SOMEBODY')
check_old_stays

place 'while a run goes on'
old_one
$global:fake.tasks['hyperv-runner'].State = 'Running'
run_install
check 'it says so' ($said -match 'a run of vtr-test goes on')
check_old_stays

place 'somebody else has a VM of this name'
old_one
$global:fake.vms['vtr-databases'] = 'mine'
run_install
check 'it says so, and the VM stays' ($said -match "not this script's" -and $global:fake.vms['vtr-databases'] -eq 'mine')
check_old_stays

foreach ($task in 'hyperv-runner', 'hyperv-databases') {
  place "the scheduler refuses $task"
  old_one
  $global:fake.fail = $task
  run_install
  check 'it says so' ($said -match 'the scheduler said no.*is back')
  check_old_stays
}

place 'a run was cut off'
old_one
$global:fake.vms = @{ 'vtr-test' = $mark; 'mine' = 'mine' }
run_install
check_installed
check 'its VM is gone, and no other' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')

place 'an installation was cut off before the new one stood there'
old_one "$into\vtr-hyperv.old"
[void](New-Item -ItemType Directory -Path "$into\vtr-hyperv.new\out")
run_install
check_installed
check 'its results are kept' (has_results)

place 'an installation was cut off after that'
run_install
old_one "$into\vtr-hyperv.old"
run_install
check_installed
check 'its results are kept' (has_results)

place 'removed'
old_one
run_install
$global:fake.vms = @{ 'vtr-databases' = $mark; 'mine' = 'mine' }
$global:fake.tasks['hyperv-databases'].State = 'Running'
run_install @{ Remove = $true }
check 'nothing is left' (-not $names -and -not $global:fake.tasks.Count -and $said -match 'nothing of the runner is left')
check 'but what is not ours' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')
run_install @{ Remove = $true }
check 'and once more does no harm' ($said -match 'nothing of the runner is left')

place 'the old one removed'
old_one
run_install @{ Remove = $true }
check 'nothing is left, and it did not run' (-not $names -and -not $global:fake.tasks.Count -and $said -match 'was not looked for' -and $said -notmatch 'the old one ran')

"failures: $failures"
exit $failures
