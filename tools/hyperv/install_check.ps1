# Runs install.ps1, the copy beside this file, unmodified and unelevated, into a folder of its
# own, against a fake Hyper-V module and a fake task scheduler, whose tasks run the runner that
# was installed. A manual check, for Windows PowerShell, of about a minute.
#
#   powershell -ExecutionPolicy Bypass -File install_check.ps1 -Folder C:\a\new\folder
#
# Nothing here changes the real scheduler or the real Hyper-V. The real scheduler reads the
# tasks' texts, and says whether it would take them. What this does not show: that Hyper-V
# takes orders from the system's account, and that Windows gives the folders their rights (who
# is not an administrator cannot make such folders, and a folder of WSL has no rights).
# Exit status: the number of checks that failed.
param([Parameter(Mandatory)][string]$Folder) # new or empty
$ErrorActionPreference = 'Stop'

if ((Test-Path -LiteralPath $Folder) -and (Get-ChildItem -LiteralPath $Folder -Force)) { throw "$Folder is not empty" }
[void](New-Item -ItemType Directory -Force -Path $Folder)
$Folder = (Resolve-Path -LiteralPath $Folder).ProviderPath
$mark = 'made by vtr hyperv-runner; deleted after each run'
$me = [Security.Principal.WindowsIdentity]::GetCurrent()
# As install_line.py copies them.
$from = Join-Path $Folder 'files'
[void](New-Item -ItemType Directory -Path $from)
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Destination $from
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\perf\counters\runner.ps1') -Destination "$from\counters-runner.ps1"
$sha = (Get-FileHash -LiteralPath "$from\runner.ps1" -Algorithm SHA256).Hash
$counters_sha = (Get-FileHash -LiteralPath "$from\counters-runner.ps1" -Algorithm SHA256).Hash
$real = New-Object -ComObject Schedule.Service
$real.Connect()

# tasks by name; vms by name, each with its mark and its folder.
$global:fake = @{ tasks = @{}; vms = @{} }
# What goes wrong in a case: no_switch, Hyper-V has no Default Switch; refuse, the task that the
# scheduler does not take; more_rights, what it adds to each task's; answers, a task that says
# no; keeps, a new task that cannot be deleted.
function nothing_wrong { foreach ($name in 'no_switch', 'refuse', 'more_rights', 'answers', 'keeps') { $global:fake[$name] = '' } }

function global:fake_task($name) {
  $its = $global:fake.tasks[$name]
  if (-not $its) { throw 'The system cannot find the file specified.' }
  $task = [pscustomobject]@{ Xml = $its.xml; name = $name }
  $task | Add-Member ScriptProperty Enabled { $global:fake.tasks[$this.name].enabled } { $global:fake.tasks[$this.name].enabled = $args[0] }
  $task | Add-Member ScriptMethod GetSecurityDescriptor { "O:BA$($global:fake.tasks[$this.name].rights -replace '\AO:BAG:BA')" }
  $task | Add-Member ScriptMethod GetInstances { [pscustomobject]@{ Count = $global:fake.tasks[$this.name].running } }
  $task | Add-Member ScriptMethod Stop { $global:fake.tasks[$this.name].running = 0 }
  $task | Add-Member ScriptMethod Run {
    $its = $global:fake.tasks[$this.name]
    if (-not $its.enabled) { throw 'The task is disabled.' }
    $script = ([xml]$its.xml).Task.Actions.Exec.Arguments -replace '\A.*-File "(.*)"\z', '$1'
    if ($global:fake.answers -ne $this.name) { & $script | Out-Null; return }
    '{"ok": false, "ended": "", "error": "access denied"}' | Set-Content -LiteralPath "$(Split-Path $script)\out\result.json"
  }
  $task
}
$tasks = New-Object psobject
$tasks | Add-Member ScriptMethod GetTask { fake_task $args[0] }
$tasks | Add-Member ScriptMethod SetSecurityDescriptor { $global:fake.folder = $args[0] }
$tasks | Add-Member ScriptMethod DeleteTask {
  if ($global:fake.keeps -eq $args[0] -and $global:fake.tasks[$args[0]].xml -match 'S-1-5-18') { throw 'the scheduler keeps it' }
  $global:fake.tasks.Remove($args[0])
}
$tasks | Add-Member ScriptMethod RegisterTask {
  $name, $xml, $flags, $user, $password, $logon, $rights = $args
  if ($global:fake.refuse -eq $name -and $xml -match 'S-1-5-18') { throw 'the scheduler said no' }
  if ($flags -ne 2) { throw 'not to be made anew' }
  if ($global:fake.tasks[$name]) { throw 'the task exists' }
  $global:fake.tasks[$name] = @{ xml = $xml; rights = "$rights$(if ($xml -match 'S-1-5-18') { $global:fake.more_rights })"; enabled = $true; running = 0; as = "$user $logon" }
}
$top = New-Object psobject
$top | Add-Member ScriptMethod CreateFolder { $global:fake.folder = $args[1]; $global:fake.scheduler_folder }
$top | Add-Member ScriptMethod DeleteFolder { if ($global:fake.tasks.Count) { throw 'not empty' }; $global:fake.folder = '' }
$global:fake.scheduler_folder = $tasks
$global:fake.scheduler_top = $top
$scheduler = New-Object psobject
$scheduler | Add-Member ScriptMethod Connect { }
$scheduler | Add-Member ScriptMethod GetFolder {
  # By names of its own: a plain name here would be install.ps1's variable.
  if ($args[0] -eq '\') { return $global:fake.scheduler_top }
  if (-not $global:fake.folder) { throw 'no such folder' }
  $global:fake.scheduler_folder
}
function global:New-Object {
  [CmdletBinding()] param([Parameter(Position = 0)][string]$TypeName, [Parameter(Position = 1)][object[]]$ArgumentList, [string]$ComObject)
  if ($ComObject) { $PSCmdlet.WriteObject($scheduler, $false); return }
  $PSCmdlet.WriteObject((Microsoft.PowerShell.Utility\New-Object @PSBoundParameters), $false)
}
New-Module -Name 'Hyper-V' -ScriptBlock {
  function Get-VM {
    param($Id)
    foreach ($name in @($global:fake.vms.Keys)) {
      $its = $global:fake.vms[$name]
      if (-not $Id -or $Id -eq $name) { [pscustomobject]@{ Name = $name; Id = $name; Notes = $its.mark; Path = $its.path; State = 'Off' } }
    }
  }
  function Get-VMSwitch { param($Name) if (-not $global:fake.no_switch) { $Name } }
  function Stop-VM { param($VM, [switch]$TurnOff, [switch]$Force) }
  function Remove-VM { param($VM, [switch]$Force) $global:fake.vms.Remove($VM.Name) }
  Export-ModuleMember -Function *-*
} | Import-Module -Global
function global:Get-WinEvent { }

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
  $global:fake.folder = 'as Windows made it'
  nothing_wrong
  "$name"
}
# What stood there before there were two: another runner.ps1, no vm in its config, two results.
# Like the real one it takes one word, and with another that it doesn't know it runs.
$old_text = 'param([switch]$CheckOnly) throw "the old one ran"'
$old_task = '<Task><Principals><Principal><UserId>S-1-5-21-1</UserId></Principal></Principals></Task>'
function old_one($root = "$into\vtr-hyperv") {
  [void](New-Item -ItemType Directory -Path $root, "$root\work", "$root\out\r1", "$root\out\r2")
  Set-Content -LiteralPath "$root\runner.ps1" -Value $old_text
  Set-Content -LiteralPath "$root\config.json" -Value '{"inbox":"C:\\in"}'
  Set-Content -LiteralPath "$root\out\r1\console.txt" -Value 'said long ago'
  $global:fake.tasks['hyperv-runner'] = @{ xml = $old_task; rights = 'D:old'; enabled = $true; running = 0; as = '' }
}
function run_install($words = @{}) {
  $all = @{ User = $me.Name; HyperV = $sha; Counters = $counters_sha; From = $from; Into = $into }
  if ($words.ContainsKey('Remove')) { $all = @{ Into = $into } }
  foreach ($key in $words.Keys) { $all[$key] = $words[$key] }
  $said = @()
  try { & (Join-Path $PSScriptRoot 'install.ps1') @all | ForEach-Object { $said += $_ } } catch { $said += "threw: $($_.Exception.Message)" }
  $script:said = $said -join "`n"
  $said | ForEach-Object { "       $_" }
  $script:names = @(Get-ChildItem -LiteralPath $into -Force | ForEach-Object { $_.Name } | Sort-Object) -join ' '
}
# Its folder, its name, and the hash of its runner.
$three = @('vtr-hyperv', 'vtr-test', $sha), @('vtr-hyperv-databases', 'vtr-databases', $sha), @('vtr-counters', 'vtr-counters', $counters_sha)
function check_installed {
  check 'it says so' ($said -match 'done: all three')
  check 'three folders and no other' ($names -eq 'vtr-counters vtr-hyperv vtr-hyperv-databases')
  foreach ($its in $three) {
    $one = $its[0]
    check "$one has the reviewed runner" ((Get-FileHash -LiteralPath "$into\$one\runner.ps1" -Algorithm SHA256).Hash -eq $its[2])
    $config = Get-Content -LiteralPath "$into\$one\config.json" -Raw | ConvertFrom-Json
    check 'its name, and its own folder for requests' ("$($config.vm) $($config.inbox)" -eq "$($its[1]) $into\$one\in")
    check "$one was tried, and keeps nothing of that but the answer" (@(Get-ChildItem "$into\$one\in").Name -eq 'keep' -and @(Get-ChildItem "$into\$one\out" -Filter 'install-*').Count -ge 1)
  }
  $its = $global:fake.tasks
  check 'three tasks' ((@($its.Keys | Sort-Object) -join ' ') -eq 'counters-runner hyperv-databases hyperv-runner')
  foreach ($pair in @('hyperv-runner', 'vtr-hyperv', 75), @('hyperv-databases', 'vtr-hyperv-databases', 735), @('counters-runner', 'vtr-counters', 20)) {
    $task = $its[$pair[0]]
    $xml = [xml]$task.xml
    check "$($pair[0]): the system runs its own copy, for its time" ($task.as -eq 'SYSTEM 5' -and $task.enabled -and $xml.Task.Actions.Exec.Arguments.EndsWith("-File `"$into\$($pair[1])\runner.ps1`"") -and $xml.Task.Settings.ExecutionTimeLimit -eq "PT$($pair[2])M")
    check 'the user may read and start it, and no other' ($task.rights -eq "O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;$($me.User.Value))")
    # 1: it only reads the text, and says whether it is right.
    $why = 'yes'
    try { [void]$real.GetFolder('\').RegisterTask('vtr-is-this-right', $task.xml, 1, 'SYSTEM', $null, 5, $task.rights) } catch { $why = $_.Exception.Message }
    check "the real scheduler would take it: $why" ($why -eq 'yes')
  }
  check 'nobody else may put tasks beside them' ($global:fake.folder -match 'D:P\(A;;FA;;;SY\)\(A;;FA;;;BA\)\(A;;0x1200a9;;;AU\)\z')
}
function check_old_stays {
  check 'the old one is as it was, and nothing beside it' ($names -eq 'vtr-hyperv' -and (Get-Content -LiteralPath "$into\vtr-hyperv\runner.ps1") -eq $old_text)
  $task = $global:fake.tasks['hyperv-runner']
  check 'with its results and its task' ((Test-Path "$into\vtr-hyperv\out\r1\console.txt") -and (@($global:fake.tasks.Keys) -join ' ') -eq 'hyperv-runner' -and $task.xml -eq $old_task -and $task.rights -match 'D:old\z' -and $task.enabled)
}
function has_results { (Test-Path "$into\vtr-hyperv\out\r2") -and (Get-Content -LiteralPath "$into\vtr-hyperv\out\r1\console.txt") -eq 'said long ago' }

# As in runner_check.ps1: what is looked for in the user's folders before the system's is named.
foreach ($name in 'install.ps1', 'files\runner.ps1', 'files\counters-runner.ps1') {
  $path = $(if ($name -match 'files') { Join-Path $Folder $name } else { Join-Path $PSScriptRoot $name })
  $tree = [Management.Automation.Language.Parser]::ParseFile($path, [ref]$null, [ref]$null)
  $set = $tree.Find({ $args[0] -is [Management.Automation.Language.AssignmentStatementAst] -and $args[0].Left.Extent.Text -eq '$env:PSModulePath' }, $true)
  $before = @($tree.FindAll({ $args[0] -is [Management.Automation.Language.CommandAst] -and $args[0].Extent.StartOffset -lt $set.Extent.EndOffset }, $true))
  check "$name`: no command before the folder of its modules is set" ($set -and -not $before.Count)
}

place 'fresh'
$global:fake.folder = ''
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

place 'another runner than the reviewed one, after a cut-off installation'
old_one "$into\vtr-hyperv.old"
run_install @{ HyperV = 'ab' * 32 }
check 'it says so' ($said -match 'not the file that was reviewed. Nothing was changed')
check 'and that is true' ($names -eq 'vtr-hyperv.old' -and $global:fake.tasks['hyperv-runner'].enabled)
run_install @{ Counters = 'ab' * 32 }
check 'so for the counters'' runner' ($said -match 'counters-runner.ps1 is not the file' -and $names -eq 'vtr-hyperv.old')

place 'for everybody'
old_one
run_install @{ User = (New-Object Security.Principal.SecurityIdentifier 'S-1-1-0').Translate([Security.Principal.NTAccount]).Value }
check 'it says so' ($said -match "not a person's account")
check_old_stays

place 'while a run goes on'
old_one
$global:fake.tasks['hyperv-runner'].running = 1
run_install
check 'it says so' ($said -match 'a run of vtr-test goes on.*as it was')
check 'and leaves it alone' ($global:fake.tasks['hyperv-runner'].running -eq 1)
check_old_stays

place 'somebody else has a VM of this name'
old_one
$global:fake.vms['vtr-databases'] = @{ mark = 'mine'; path = 'C:\VMs\vtr-databases' }
run_install
check 'it says so, and the VM stays' ($said -match "not this script's" -and $global:fake.vms.Count -eq 1)
check_old_stays

place 'the runner could not run here'
old_one
$global:fake.no_switch = 'yes'
run_install
check 'it says so before anything is changed' ($said -match 'no Default Switch.*is as it was')
check_old_stays

foreach ($task in 'hyperv-runner', 'hyperv-databases', 'counters-runner') {
  place "the scheduler refuses $task"
  old_one
  $global:fake.refuse = $task
  run_install
  check 'it says so' ($said -match 'the scheduler said no.*is back')
  check_old_stays
  place "$task cannot do its work"
  old_one
  $global:fake.answers = $task
  run_install
  check 'it says so' ($said -match 'its task answered: access denied.*is back')
  check_old_stays
}

place 'the scheduler gives others a right'
old_one
$global:fake.more_rights = '(A;;FA;;;AU)'
run_install
check 'it says so' ($said -match 'S-1-5-11 has other rights.*is back')
check_old_stays

place 'the first of three that were installed is refused'
run_install
$global:fake.more_rights = '(A;;FA;;;AU)'
run_install
check 'it says so' ($said -match 'S-1-5-11 has other rights.*is back')
check 'all three tasks can be started again' (@($global:fake.tasks.Values | Where-Object { $_.enabled }).Count -eq 3)

place 'a step back fails'
old_one
$global:fake.answers = $global:fake.keeps = 'hyperv-databases'
run_install
check 'it says which' ($said -match 'NOT all .* is back: the new task hyperv-databases is still there')
check 'and does the others' ($names -eq 'vtr-hyperv' -and $global:fake.tasks['hyperv-runner'].xml -eq $old_task)
nothing_wrong
run_install
'  and again'
check_installed

place 'somebody was there first with a task'
$global:fake.tasks['hyperv-databases'] = @{ xml = '<Task><Principals><Principal><UserId>S-1-5-21-2</UserId></Principal></Principals></Task>'; rights = 'D:(A;;FA;;;AU)'; enabled = $true; running = 0; as = '' }
run_install
check_installed

place 'a run was cut off'
old_one
$global:fake.vms = @{ 'vtr-test' = @{ mark = ''; path = "$into\vtr-hyperv\work\vtr-test" }; 'vtr-databases' = @{ mark = $mark; path = 'C:\' }; 'mine' = @{ mark = 'mine'; path = 'C:\' } }
run_install
check_installed
check 'its VMs are gone, also one without a mark, and no other' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')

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
$global:fake.vms = @{ 'vtr-databases' = @{ mark = $mark; path = '' }; 'mine' = @{ mark = 'mine'; path = '' } }
$global:fake.tasks['hyperv-databases'].running = 1
Remove-Item -LiteralPath "$into\vtr-hyperv-databases\config.json"
run_install @{ Remove = $true }
check 'nothing is left' (-not $names -and -not $global:fake.tasks.Count -and -not $global:fake.folder -and $said -match 'nothing of the runners is left')
check 'but what is not ours' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')
run_install @{ Remove = $true }
check 'and once more does no harm' ($said -match 'nothing of the runners is left')

place 'the old one removed'
old_one
run_install @{ Remove = $true }
check 'nothing is left, and it did not run' (-not $names -and -not $global:fake.tasks.Count -and $said -match 'was not looked for' -and $said -notmatch 'the old one ran')

"failures: $failures"
exit $failures
