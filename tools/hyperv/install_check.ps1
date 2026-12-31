# Runs install.ps1, the copy beside this file, unmodified and unelevated, into a folder of its
# own, against a fake Hyper-V module and a fake task scheduler, whose tasks run the runner that
# was installed. A manual check, for Windows PowerShell, of about two minutes.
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

# tasks by name; vms by name, each with its mark and its folder; log, what was run and what was
# opened to the user, in order; states, if not $null, what stood there before each step.
$global:fake = @{ tasks = @{}; vms = @{}; me = $me.User.Value; log = @(); states = $null }
# What goes wrong in a case: no_switch, Hyper-V has no Default Switch; refuse, the task that the
# scheduler does not take; more_rights, what it adds to each task's; answers, a task that says
# no; keeps, a task that cannot be deleted; hidden, one that nobody may read; owned, one whose
# file is not the administrators' own; link, one whose file is a link; lingers, how often a
# stopped task still says that it runs.
function nothing_wrong {
  foreach ($name in 'no_switch', 'refuse', 'more_rights', 'answers', 'keeps', 'hidden', 'owned', 'link') { $global:fake[$name] = '' }
  $global:fake.lingers = 0
}

# What a window that is closed here would leave.
function global:step($what) {
  if ($null -eq $global:fake.states) { return }
  $kept = "$($global:fake.kept)\$($global:fake.states.Count)"
  Copy-Item -LiteralPath $global:fake.into -Destination $kept -Recurse -Force
  $tasks = @{}
  foreach ($name in $global:fake.tasks.Keys) { $tasks[$name] = $global:fake.tasks[$name].Clone() }
  $global:fake.states += @{ what = $what; files = $kept; tasks = $tasks; vms = $global:fake.vms.Clone(); folder = $global:fake.folder }
}
# As the scheduler does with one whose file names the user alone.
function global:refuse_closed($name) { if ($global:fake.tasks[$name].closed) { throw 'Access is denied.' } }
# The file of a task, which the installer asks for by its path. Never the real one.
function global:fake_file($path) {
  $name = Split-Path $path -Leaf
  $global:fake.paths += @($path)
  $file = [pscustomobject]@{
    FullName = $path; name = $name; Exists = [bool]$global:fake.tasks[$name]
    Attributes = $(if ($global:fake.link -eq $name) { [IO.FileAttributes]::ReparsePoint } else { [IO.FileAttributes]::Archive })
    Directory = [pscustomobject]@{ FullName = (Split-Path $path); Attributes = [IO.FileAttributes]::Directory }
  }
  $file | Add-Member ScriptMethod GetAccessControl {
    $rights = Microsoft.PowerShell.Utility\New-Object Security.AccessControl.FileSecurity
    $rights.SetSecurityDescriptorSddlForm("D:P(A;;0x1200a9;;;$($global:fake.me))", 'Access')
    $rights
  }
  $file | Add-Member ScriptMethod SetAccessControl {
    step "grant $($this.name)"
    if ($global:fake.owned -eq $this.name) { throw 'Attempted to perform an unauthorized operation.' }
    $sddl = $args[0].GetSecurityDescriptorSddlForm('Access')
    if ($sddl -match '\(A;;FA;;;BA\)' -and $sddl -match $global:fake.me) { $global:fake.tasks[$this.name].closed = $false }
  }
  $file
}
function global:not_there { throw (Microsoft.PowerShell.Utility\New-Object IO.FileNotFoundException 'The system cannot find the file specified.') }

function global:fake_task($name) {
  if ($global:fake.hidden -eq $name) { throw 'Access is denied.' }
  $its = $global:fake.tasks[$name]
  if (-not $its) { not_there }
  $task = [pscustomobject]@{ Xml = $its.xml; name = $name }
  $task | Add-Member ScriptProperty Enabled { $global:fake.tasks[$this.name].enabled } { step "disable $($this.name)"; refuse_closed $this.name; $global:fake.tasks[$this.name].enabled = $args[0] }
  $task | Add-Member ScriptMethod GetSecurityDescriptor { "O:BA$($global:fake.tasks[$this.name].rights -replace '\AO:BAG:BA')" }
  $task | Add-Member ScriptMethod SetSecurityDescriptor {
    step "open $($this.name)"
    $global:fake.log += "open $($this.name)"
    $global:fake.tasks[$this.name].rights = "$($args[0])$($global:fake.more_rights)"
  }
  $task | Add-Member ScriptMethod GetInstances {
    $its = $global:fake.tasks[$this.name]
    [pscustomobject]@{ Count = [int]($its.running -gt 0) }
    if ($its.stopped -and $its.running) { --$its.running }
  }
  $task | Add-Member ScriptMethod Stop {
    step "stop $($this.name)"
    $its = $global:fake.tasks[$this.name]
    $its.stopped = $true
    if ($its.running) { $its.running = $global:fake.lingers }
  }
  $task | Add-Member ScriptMethod Run {
    step "run $($this.name)"
    $its = $global:fake.tasks[$this.name]
    $global:fake.log += "run $($this.name)$(if ($its.rights -match $global:fake.me) { ', which the user may start' })"
    if (-not $its.enabled) { throw 'The task is disabled.' }
    $script = ([xml]$its.xml).Task.Actions.Exec.Arguments -replace '\A.*-File "(.*)"\z', '$1'
    if ($global:fake.answers -ne $this.name) { & $script | Out-Null; return }
    '{"ok": false, "ended": "", "error": "access denied"}' | Set-Content -LiteralPath "$(Split-Path $script)\out\result.json"
  }
  $task
}
$tasks = New-Object psobject
$tasks | Add-Member ScriptMethod GetTask { fake_task $args[0] }
$tasks | Add-Member ScriptMethod SetSecurityDescriptor { step 'close the folder'; $global:fake.folder = $args[0] }
$tasks | Add-Member ScriptMethod DeleteTask {
  step "delete $($args[0])"
  refuse_closed $args[0]
  if ($global:fake.keeps -eq $args[0]) { throw 'the scheduler keeps it' }
  if ($global:fake.tasks[$args[0]].running) { throw 'it runs' }
  if ($global:fake.folder -eq 'as Windows made it') { throw 'anybody could make it again' }
  $global:fake.tasks.Remove($args[0])
}
$tasks | Add-Member ScriptMethod RegisterTask {
  $name, $xml, $flags, $user, $password, $logon, $rights = $args
  step "register $name"
  $global:fake.log += "register $name"
  if ($global:fake.refuse -eq $name) { throw 'the scheduler said no' }
  if ($flags -ne 2) { throw 'not to be made anew' }
  if ($global:fake.tasks[$name]) { throw 'the task exists' }
  $global:fake.tasks[$name] = @{ xml = $xml; rights = "$rights$($global:fake.more_rights)"; enabled = $true; running = 0; stopped = $false; closed = $false; as = "$user $logon" }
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
  if (-not $global:fake.folder) { not_there }
  $global:fake.scheduler_folder
}
# A folder whose rights are changed: WSL's have none.
$global:fake.changed = New-Object psobject
$global:fake.changed | Add-Member ScriptMethod SetAccessControl {
  step 'open a folder'
  $global:fake.log += "open $($global:fake.path): $($args[0].GetSecurityDescriptorSddlForm('Access'))"
}
function global:New-Object {
  [CmdletBinding()] param([Parameter(Position = 0)][string]$TypeName, [Parameter(Position = 1)][object[]]$ArgumentList, [string]$ComObject)
  if ($ComObject) { $PSCmdlet.WriteObject($scheduler, $false); return }
  if ($TypeName -eq 'IO.FileInfo') { $PSCmdlet.WriteObject((fake_file $ArgumentList[0]), $false); return }
  if ($TypeName -eq 'IO.DirectoryInfo') { $global:fake.path = $ArgumentList[0]; $PSCmdlet.WriteObject($global:fake.changed, $false); return }
  if ($TypeName -match 'AccessControl.(Directory|File)Security') { step 'make a folder or a file' }
  $made = Microsoft.PowerShell.Utility\New-Object @PSBoundParameters
  if ($TypeName -match 'AccessControl.(Directory|File)Security') { $global:fake.made += @($made) }
  $PSCmdlet.WriteObject($made, $false)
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
  function Remove-VM { param($VM, [switch]$Force) step "delete the VM $($VM.Name)"; $global:fake.vms.Remove($VM.Name) }
  Export-ModuleMember -Function *-*
} | Import-Module -Global
function global:Get-WinEvent { }

$failures = 0
$quiet = $false # only what failed is told
function check($what, $good) {
  if (-not $good) { "  FAIL $what"; ++$script:failures } elseif (-not $quiet) { "  ok   $what" }
}

# A new place for each case: $into. $names has all that is in it, one level deep.
function place($name, $files) {
  $script:into = Join-Path $Folder $name
  if ($files) { Move-Item -LiteralPath $files -Destination $into } else { [void](New-Item -ItemType Directory -Path $into) }
  $global:fake.into = $into
  $global:fake.tasks = @{}
  $global:fake.vms = @{}
  $global:fake.folder = 'as Windows made it'
  nothing_wrong
  "$name"
}
function a_task($xml) { @{ xml = $xml; rights = 'D:(A;;FA;;;AU)'; enabled = $true; running = 0; stopped = $false; closed = $false; as = '' } }
# What stood there before there were two: another runner.ps1, no vm in its config, a result, and
# a task whose file gives the administrators, its owners, no right.
# Like the real one it takes one word, and with another that it doesn't know it runs.
$old_text = 'param([switch]$CheckOnly) throw "the old one ran"'
$old_task = '<Task><Principals><Principal><UserId>S-1-5-21-1</UserId></Principal></Principals></Task>'
function old_one {
  $root = "$into\vtr-hyperv"
  [void](New-Item -ItemType Directory -Path $root, "$root\work", "$root\out\r1")
  Set-Content -LiteralPath "$root\runner.ps1" -Value $old_text
  Set-Content -LiteralPath "$root\config.json" -Value '{"inbox":"C:\\in"}'
  Set-Content -LiteralPath "$root\out\r1\console.txt" -Value 'said long ago'
  $global:fake.tasks['hyperv-runner'] = a_task $old_task
  $global:fake.tasks['hyperv-runner'].closed = $true
}
function run_install($words = @{}, $script = (Join-Path $PSScriptRoot 'install.ps1')) {
  $all = @{ User = $me.Name; HyperV = $sha; Counters = $counters_sha; From = $from; Into = $into }
  foreach ($key in $words.Keys) { $all[$key] = $words[$key] }
  $global:fake.log = @()
  $global:fake.made = @()
  $global:fake.paths = @()
  $said = @()
  try { & $script @all | ForEach-Object { $said += $_ } } catch { $said += "threw: $($_.Exception.Message)" }
  $script:said = $said -join "`n"
  if (-not $quiet) { $said | ForEach-Object { "       $_" } }
  $script:names = @(Get-ChildItem -LiteralPath $into -Force | ForEach-Object { $_.Name } | Sort-Object) -join ' '
}
# Its folder, its name, the hash of its runner, its task, and that one's minutes.
$three = @('vtr-hyperv', 'vtr-test', $sha, 'hyperv-runner', 75), @('vtr-hyperv-databases', 'vtr-databases', $sha, 'hyperv-databases', 735), @('vtr-counters', 'vtr-counters', $counters_sha, 'counters-runner', 20)
$closed = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)'
$user = $me.User.Value
# Somebody who may not register a task of the system's made one that says it is one.
$planted = "<Task><RegistrationInfo><Description>x</Description></RegistrationInfo><Principals><Principal><UserId>$user</UserId></Principal></Principals><Data><![CDATA[<UserId>S-1-5-18</UserId>]]></Data><Actions><Exec><Command>planted</Command></Exec></Actions></Task>"
function check_installed {
  check 'it says so' ($said -match 'done: all three')
  check 'three folders and no other' ($names -eq 'vtr-counters vtr-hyperv vtr-hyperv-databases')
  $its = $global:fake.tasks
  check 'three tasks' ((@($its.Keys | Sort-Object) -join ' ') -eq 'counters-runner hyperv-databases hyperv-runner')
  if ($said -notmatch 'done: all three') { return }
  foreach ($one in $three) {
    $name, $machine, $hash, $task, $minutes = $one
    check "$name has the reviewed runner" ((Get-FileHash -LiteralPath "$into\$name\runner.ps1" -Algorithm SHA256).Hash -eq $hash)
    $config = Get-Content -LiteralPath "$into\$name\config.json" -Raw | ConvertFrom-Json
    check 'its name, and its own folder for requests' ("$($config.vm) $($config.inbox)" -eq "$machine $into\$name\in")
    check 'it was tried once, and keeps nothing but the answer to that' (@(Get-ChildItem "$into\$name\in").Name -eq 'keep' -and @(Get-ChildItem "$into\$name\out").Count -eq 1 -and @(Get-ChildItem "$into\$name\out" -Filter 'install-*').Count -eq 1)
    $task = $its[$task]
    $xml = [xml]$task.xml
    check 'the system runs its own copy, for its time' ($task.as -eq 'SYSTEM 5' -and $task.enabled -and $xml.Task.Actions.Exec.Arguments.EndsWith("-File `"$into\$name\runner.ps1`"") -and $xml.Task.Settings.ExecutionTimeLimit -eq "PT$($minutes)M")
    check 'the user may read and start it, and no other' ($task.rights -eq "$closed(A;;0x1200a9;;;$user)")
    # 1: it only reads the text, and says whether it is right.
    $why = 'yes'
    try { [void]$real.GetFolder('\').RegisterTask('vtr-is-this-right', $task.xml, 1, 'SYSTEM', $null, 5, $task.rights) } catch { $why = $_.Exception.Message }
    check "the real scheduler would take it: $why" ($why -eq 'yes')
  }
  # What the user may do before all have answered would be in the way of that, or lead what the
  # installer writes to another place.
  $steps = @($three | ForEach-Object { "register $($_[3])" }) + @($three | ForEach-Object { "run $($_[3])" })
  foreach ($one in $three) { $steps += "open $($one[3])", "open $into\$($one[0])\in: D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200ab;;;$user)(A;OIIO;0x1301bf;;;$user)" }
  check 'nothing was open to the user before all three had answered' (($global:fake.log -join "`n") -eq ($steps -join "`n"))
  # The last three were made to open the folders, and they are in the log.
  $before = @($global:fake.made | Select-Object -First ($global:fake.made.Count - 3) | ForEach-Object { $_.GetSecurityDescriptorSddlForm('All') })
  check 'nor to be written by them' ($before.Count -eq 15 -and -not @($before | Where-Object { $_ -match "0x1200a[^9][^;]*;;;$user|0x13[^;]*;;;$user" }).Count)
  check 'nobody else may put tasks beside them' ($global:fake.folder -eq "$closed(A;;0x1200a9;;;AU)")
}
function check_nothing {
  check 'nothing is there, and it says so' (-not $names -and -not $global:fake.tasks.Count -and -not $global:fake.folder -and $said -match 'Nothing is installed\. Tell Claude .* may be pasted again\.\z')
}
function check_old_stays {
  check 'and that nothing was changed is true' ($names -eq 'vtr-hyperv' -and (Get-Content -LiteralPath "$into\vtr-hyperv\runner.ps1") -eq $old_text -and $global:fake.tasks['hyperv-runner'].enabled -and $global:fake.folder -eq 'as Windows made it')
}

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
$files = @($three | ForEach-Object { "$([Environment]::SystemDirectory)\Tasks\vtr\$($_[3])" })
check 'it asked for rights to the file of the old task, and of no other' ($global:fake.paths.Count -eq 1 -and $global:fake.paths[0] -eq $files[0])
run_install
'  a second time'
check_installed
check 'then to those of our three' ((@($global:fake.paths | Sort-Object) -join ' ') -eq (@($files | Sort-Object) -join ' '))

place 'another runner than the reviewed one'
old_one
run_install @{ HyperV = 'ab' * 32 }
check 'it says so' ($said -match 'not the file that was reviewed. Nothing was changed')
check_old_stays
run_install @{ Counters = 'ab' * 32 }
check 'so for the counters'' runner' ($said -match 'counters-runner.ps1 is not the file')
check_old_stays

place 'for everybody'
old_one
run_install @{ User = (New-Object Security.Principal.SecurityIdentifier 'S-1-1-0').Translate([Security.Principal.NTAccount]).Value }
check 'it says so' ($said -match "not a person's account")
check_old_stays

place 'while a run goes on'
old_one
$global:fake.tasks['hyperv-runner'].running = 1
$global:fake.lingers = 3
run_install
check 'it waits until the run has stopped' ($said -notmatch 'it runs')
check_installed

place 'a run that does not stop'
old_one
$global:fake.tasks['hyperv-runner'].running = 1
$global:fake.lingers = 1000000
# The same, but for the time that it waits.
$text = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'install.ps1'))
$short = $text -replace '(?m)^\$seconds_max = 60\b', '$seconds_max = 1'
check 'its time could be cut' ($short -ne $text)
run_install @{} ([scriptblock]::Create($short))
check 'it gives up, and says which' ($said -match 'NOT deleted: the task \\vtr\\hyperv-runner \(it still runs after 1 s\)' -and $said -match 'not all of them is gone')
check 'the task cannot be started, nor does its runner stand there' (-not $global:fake.tasks['hyperv-runner'].enabled -and -not $names)
$global:fake.lingers = 0
run_install
check_installed

place 'somebody else has a VM of this name'
old_one
$global:fake.vms['vtr-databases'] = @{ mark = 'mine'; path = 'C:\VMs\vtr-databases' }
run_install
check 'it says so, and the VM stays' ($said -match "not this script's" -and $global:fake.vms.Count -eq 1)
check 'the runners are gone' (-not $names -and -not $global:fake.tasks.Count)
$global:fake.vms = @{}
run_install
check_installed

place 'the runner could not run here'
old_one
$global:fake.no_switch = 'yes'
run_install
check 'it says why' ($said -match 'no Default Switch')
check_nothing

foreach ($task in 'hyperv-runner', 'hyperv-databases', 'counters-runner') {
  place "the scheduler refuses $task"
  old_one
  $global:fake.refuse = $task
  run_install
  check 'it says so' ($said -match 'the scheduler said no')
  check_nothing
  place "$task cannot do its work"
  old_one
  $global:fake.answers = $task
  run_install
  check 'it says so' ($said -match 'its task answered: access denied')
  check_nothing
}
nothing_wrong
run_install
'  and again'
check_installed

place 'the scheduler gives others a right'
old_one
$global:fake.more_rights = '(A;;FA;;;AU)'
run_install
check 'it says so' ($said -match 'S-1-5-11 has other rights')
check_nothing

place 'a task cannot be deleted'
old_one
$global:fake.keeps = 'hyperv-runner'
run_install
check 'it says which, and does the others' ($said -match 'NOT deleted: the task \\vtr\\hyperv-runner \(.*keeps it' -and $said -match 'not all of them is gone' -and -not $names)
check 'it cannot be started, and nothing new was made' (-not $global:fake.tasks['hyperv-runner'].enabled -and -not $global:fake.log.Count)
nothing_wrong
run_install
check_installed

foreach ($fault in 'owned', 'link') {
  place "no rights to a task's file, $fault"
  old_one
  $global:fake.tasks['counters-runner'] = a_task $planted
  $global:fake[$fault] = 'hyperv-runner'
  run_install
  $words = @{ owned = 'Attempted to perform an unauthorized operation'; link = '\\Tasks\\vtr\\hyperv-runner is a link' }[$fault]
  check 'it says what the scheduler said, and why' ($said -match "NOT deleted: the task \\vtr\\hyperv-runner \(.*Access is denied.*; administrators got no rights to its file: .*$words" -and $said -match 'not all of them is gone')
  check 'it does the others' ((@($global:fake.tasks.Keys) -join ' ') -eq 'hyperv-runner' -and -not $names)
  # An older scheduler, or another right, may do without.
  $global:fake.tasks['hyperv-runner'].closed = $false
  run_install
  check_installed
}

place 'a file of the old one is held open'
old_one
$held = [IO.File]::Open("$into\vtr-hyperv\out\r1\console.txt", 'Open', 'Read', 'None')
run_install
$held.Dispose()
check 'it says which folder, and what is in the way' ($said -match 'NOT deleted: .*vtr-hyperv \(.*used by another process' -and $said -match 'not all of them is gone')
check 'nothing new was made, and no task is left' ($names -eq 'vtr-hyperv' -and -not $global:fake.tasks.Count -and -not $global:fake.log.Count)
run_install
check_installed
check 'nothing of the old one is in it' (-not @(Get-ChildItem -LiteralPath $into -Recurse -Filter 'console.txt').Count)

foreach ($fails in '', 'hyperv-runner', 'counters-runner') {
  place "somebody was there first with a task, and $(if ($fails) { "$fails fails" } else { 'nothing fails' })"
  $global:fake.tasks['hyperv-databases'] = a_task $planted
  $global:fake.answers = $fails
  run_install
  if ($fails) { check_nothing } else { check_installed }
  check 'theirs is nowhere' (-not @($global:fake.tasks.Values | Where-Object { $_.xml -match 'planted' }).Count)
}

place 'a task is there that nobody may read'
$global:fake.hidden = 'hyperv-databases'
run_install
check 'it says so' ($said -match 'the task \\vtr\\hyperv-databases \(.*Access is denied' -and $said -match 'not all of them is gone' -and -not $global:fake.log.Count)

place 'a run was cut off'
old_one
$global:fake.vms = @{ 'vtr-test' = @{ mark = ''; path = "$into\vtr-hyperv\work\vtr-test" }; 'vtr-databases' = @{ mark = $mark; path = 'C:\' }; 'mine' = @{ mark = 'mine'; path = 'C:\' } }
run_install
check_installed
check 'its VMs are gone, also one without a mark, and no other' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')

# A window that is closed in the middle, at each step of the longest way.
place 'the window is closed'
old_one
$global:fake.tasks['hyperv-databases'] = a_task $planted
$global:fake.vms = @{ 'vtr-test' = @{ mark = ''; path = "$into\vtr-hyperv\work\vtr-test" }; 'mine' = @{ mark = 'mine'; path = 'C:\' } }
$global:fake.kept = Join-Path $Folder 'states'
[void](New-Item -ItemType Directory -Path $global:fake.kept)
$global:fake.states = @()
$quiet = $true
run_install
check_installed
$states = $global:fake.states
$global:fake.states = $null
$from_all = $failures
$steps = @($states | ForEach-Object { $_.what -replace ' .*' } | Sort-Object -Unique) -join ' '
$quiet = $false
check "it was closed in $($states.Count) places: $steps" ($steps -eq 'close delete disable grant make open register run stop')
$quiet = $true
for ($i = 0; $i -lt $states.Count; ++$i) {
  $state = $states[$i]
  place "closed before step $($i + 1) - $($state.what)" $state.files
  $global:fake.tasks = $state.tasks
  $global:fake.vms = $state.vms
  if ($global:fake.vms['vtr-test']) { $global:fake.vms['vtr-test'].path = "$into\vtr-hyperv\work\vtr-test" }
  $global:fake.folder = $state.folder
  run_install
  check_installed
  check 'its VM is gone' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')
}
$quiet = $false
check 'the same line installed after each' ($failures -eq $from_all)

place 'removed'
old_one
run_install
$global:fake.vms = @{ 'vtr-databases' = @{ mark = $mark; path = '' }; 'mine' = @{ mark = 'mine'; path = '' } }
$global:fake.tasks['hyperv-databases'].running = 1
$global:fake.lingers = 2
Remove-Item -LiteralPath "$into\vtr-hyperv-databases\config.json"
run_install @{ Remove = $true }
check 'nothing is left' (-not $names -and -not $global:fake.tasks.Count -and -not $global:fake.folder -and $said -match 'nothing of the runners is left')
check 'but what is not ours' ((@($global:fake.vms.Keys) -join ' ') -eq 'mine')
run_install @{ Remove = $true }
check 'and once more does no harm' ($said -match 'nothing of the runners is left')

place 'the old one removed'
old_one
$global:fake.folder = "$closed(A;;0x1200a9;;;AU)"
$global:fake.vms = @{ 'vtr-test' = @{ mark = ''; path = "$into\vtr-hyperv\work\vtr-test" } }
run_install @{ Remove = $true }
check 'nothing is left, its VM neither, and it did not run' (-not $names -and -not $global:fake.tasks.Count -and -not $global:fake.vms.Count -and $said -match 'nothing of the runners is left' -and $said -notmatch 'the old one ran')

"failures: $failures"
exit $failures
