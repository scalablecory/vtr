# Installs the runners that a user may start without a prompt, or with -Remove takes them out
# again. Needs elevation once. tools/hyperv/install_line.py prints the line that starts it.
#
# Each runner gets a folder of its own in C:\Program Files and a scheduled task that runs it as
# the system itself. The user may start the task, read the results, and put files into the
# folder "in", and no more. So nothing of theirs (a variable, a module, a link) is followed by
# what runs with more rights than they have.
#
# What was installed before stays until the new runners are there and could run. Each is then
# started once by its task with a request that asks for nothing but an answer. When a step
# fails, what was there before is put back. Results are kept. Starting this again does no harm.
param(
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$User,  # DOMAIN\name, who may start them
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$HyperV, # the sha256 of tools/hyperv/runner.ps1, as it was reviewed
  [Parameter(Mandatory, ParameterSetName = 'install')][string]$Counters, # that of tools/perf/counters/runner.ps1
  [Parameter(ParameterSetName = 'install')][string]$From = $PSScriptRoot, # has them as runner.ps1 and counters-runner.ps1
  [Parameter(Mandatory, ParameterSetName = 'remove')][switch]$Remove, # results too
  [string]$Into # another place than C:\Program Files, for install_check.ps1 alone
)
# Before any command, as in runner.ps1.
$env:PSModulePath = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\Modules"
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (-not $Into) { $Into = [Environment]::GetFolderPath('ProgramFiles') }
$powershell = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\powershell.exe"

# minutes: the longest run that the runner allows, and time to clean up. work: who may read that
# folder beside administrators: the machines of Hyper-V, whose disks lie there. A trace of
# vtr-counters has every program's threads and command lines. words: what its runner is told
# beside -Clear and -Ready.
$copies = @(
  @{ name = 'vtr-test'; file = 'runner.ps1'; words = @{ Machine = 'vtr-test' }; root = "$Into\vtr-hyperv"; task = 'hyperv-runner'; minutes = 75; work = '(A;OICI;0x1200a9;;;S-1-5-83-0)'
     does = 'Runs a vtr image in the Hyper-V VM vtr-test and deletes the VM. On demand only.' }
  @{ name = 'vtr-databases'; file = 'runner.ps1'; words = @{ Machine = 'vtr-databases' }; root = "$Into\vtr-hyperv-databases"; task = 'hyperv-databases'; minutes = 735; work = '(A;OICI;0x1200a9;;;S-1-5-83-0)'
     does = 'Runs a vtr image in the Hyper-V VM vtr-databases and deletes the VM. On demand only.' }
  @{ name = 'vtr-counters'; file = 'counters-runner.ps1'; words = @{}; root = "$Into\vtr-counters"; task = 'counters-runner'; minutes = 20; work = ''
     does = 'Counts hardware events of one vtr program with Windows tracing. On demand only.' }
)
foreach ($copy in $copies) { $copy.before = $null; $copy.placed = $false; $copy.aside = $false }

# The scheduler itself, since its cmdlets cannot say who may start a task.
$scheduler = New-Object -ComObject Schedule.Service
$scheduler.Connect()
$tasks = $null # its folder \vtr
try { $tasks = $scheduler.GetFolder('\vtr') } catch { } # not there yet

$administrators = '(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'
function delete($folder) { if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force } }
function task_of($copy) { if ($tasks) { try { $tasks.GetTask($copy.task) } catch { } } }

# Its state would not say so: a disabled task has the state "disabled" while it runs.
function goes_on($copy) { (task_of $copy).GetInstances(0).Count -gt 0 }

function make_folder($path, $rights) {
  $security = New-Object Security.AccessControl.DirectorySecurity
  $security.SetSecurityDescriptorSddlForm("O:BAG:BAD:PAI$administrators$rights")
  [void][IO.Directory]::CreateDirectory($path, $security)
}

# The user may add files to "in", and change those that they added. One file there is not
# theirs: while a folder has one, Windows lets nobody turn it into a link to another place.
function make_root($root, $copy, $text) {
  make_folder $root "(A;OICI;0x1200a9;;;$sid)"
  make_folder "$root\out" "(A;OICI;0x1200a9;;;$sid)"
  make_folder "$root\work" $copy.work
  make_folder "$root\in" "(A;;0x1200ab;;;$sid)(A;OIIO;0x1301bf;;;$sid)"
  $security = New-Object Security.AccessControl.FileSecurity
  $security.SetSecurityDescriptorSddlForm("O:BAG:BAD:PAI(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;$sid)")
  (New-Object IO.FileStream "$root\in\keep", 'CreateNew', 'Write', 'None', 4096, 'None', $security).Dispose()
  [IO.File]::WriteAllBytes("$root\runner.ps1", $text)
  # Where the half in WSL looks for the folder.
  @{ inbox = "$($copy.root)\in"; vm = $copy.name } | ConvertTo-Json | Set-Content -LiteralPath "$root\config.json" -Encoding UTF8
}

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

function xml_of($copy) {
  $escaped = @("$($copy.root)\runner.ps1", $copy.root, $copy.does, $powershell | ForEach-Object { [Security.SecurityElement]::Escape($_) })
  @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo><Description>$($escaped[2])</Description></RegistrationInfo>
  <Principals><Principal id="Author"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT$($copy.minutes)M</ExecutionTimeLimit>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>$($escaped[3])</Command>
      <Arguments>-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$($escaped[0])"</Arguments>
      <WorkingDirectory>$($escaped[1])</WorkingDirectory>
    </Exec>
  </Actions>
</Task>
"@
}

# Registers a task that is not there, with its rights in the same step. 2: it is an error if it
# is there. 5: an account of the system's; 3: the user who is logged on.
function register($copy, $xml, $rights) {
  $logon = $(if ($xml -match '<UserId>S-1-5-18</UserId>') { 5 } else { 3 })
  [void]$tasks.RegisterTask($copy.task, $xml, 2, $(if ($logon -eq 5) { 'SYSTEM' }), $null, $logon, $rights)
}

# Throws unless the scheduler has the task as it was asked for: another may have been first.
function verify($copy) {
  $task = task_of $copy
  $xml = [xml]$task.Xml
  $exec = @($xml.Task.Actions.ChildNodes)
  if ($exec.Count -ne 1 -or $exec[0].Command -ne $powershell -or -not $exec[0].Arguments.EndsWith("-File `"$($copy.root)\runner.ps1`"")) { throw "the task $($copy.task) does something else" }
  if ($xml.Task.Principals.Principal.UserId -ne 'S-1-5-18') { throw "the task $($copy.task) runs as somebody else" }
  $rights = New-Object Security.AccessControl.RawSecurityDescriptor ($task.GetSecurityDescriptor(5)) # its owner, and who may do what
  $allowed = 'S-1-5-18', 'S-1-5-32-544'
  if ($allowed -notcontains $rights.Owner.Value) { throw "the task $($copy.task) belongs to $($rights.Owner)" }
  foreach ($one in $rights.DiscretionaryAcl) {
    $who = $one.SecurityIdentifier.Value
    if ($allowed -contains $who) { continue }
    if ($who -ne $sid -or ($one.AccessMask -band -bnot 0x1200a9)) { throw "$who has other rights to the task $($copy.task) than it should" }
  }
}

# One start by the task, as the user will do it, with a request for an answer alone.
function try_it($copy) {
  $id = "install-$([DateTime]::UtcNow.Ticks)"
  @{ id = $id; check = $true } | ConvertTo-Json | Set-Content -LiteralPath "$($copy.root)\in\request.json" -Encoding UTF8
  [void](task_of $copy).Run($null)
  $waited = [Diagnostics.Stopwatch]::StartNew()
  $answers = "$($copy.root)\out\$id\result.json", "$($copy.root)\out\result.json" # the second when it was refused
  while (-not ($answer = @($answers | Where-Object { Test-Path -LiteralPath $_ })).Count) {
    if ($waited.Elapsed.TotalSeconds -gt 90) { throw "$($copy.name): its task gave no answer in 90 s" }
    Start-Sleep -Milliseconds 200
  }
  $said = Get-Content -LiteralPath $answer[0] -Raw | ConvertFrom-Json
  if (-not $said.ok -or $said.ended -ne 'checked') { throw "$($copy.name): its task answered: $($said.error)" }
  # Its last step is the answer, and then it ends.
  while ((goes_on $copy) -and $waited.Elapsed.TotalSeconds -le 90) { Start-Sleep -Milliseconds 200 }
  Remove-Item -LiteralPath "$($copy.root)\in\request.json" -Force
}

if ($Remove) {
  $failed = 0
  foreach ($copy in $copies) {
    try {
      if ($task = task_of $copy) {
        $task.Enabled = $false
        $task.Stop(0)
        $tasks.DeleteTask($copy.task, 0)
        "removed the task \vtr\$($copy.task)"
      }
      $runner = "$($copy.root)\runner.ps1"
      if (Test-Path -LiteralPath $runner) {
        # Its VM or its recording, if a run was cut off. A runner of an earlier kind does not
        # know the words, and would start a run: PowerShell does not refuse a word that such a
        # script does not name.
        $known = (Get-Command -Name $runner).Parameters
        $words = $copy.words
        if (@(@('Clear') + @($words.Keys) | Where-Object { -not $known.ContainsKey($_) }).Count) { "  $($copy.name): what a run may have left was not looked for: this runner is an older one" }
        else { & $runner -Clear @words }
      }
      foreach ($folder in $copy.root, "$($copy.root).new", "$($copy.root).old") {
        if (Test-Path -LiteralPath $folder) { delete $folder; "removed $folder" }
      }
    } catch { ++$failed; "NOT removed: $($copy.name): $($_.Exception.Message)" }
  }
  if ($tasks) { try { $scheduler.GetFolder('\').DeleteFolder('vtr', 0) } catch { } } # it stays while it has tasks of others
  # No exit: it would close the window in which somebody reads this.
  if ($failed) { throw "$failed of $($copies.Count) were not removed" }
  'nothing of the runners is left'
  return
}

# 1. What can be known before anything is changed.
$sid = (New-Object Security.Principal.NTAccount $User).Translate([Security.Principal.SecurityIdentifier]).Value
# An account of this computer, of a domain, or of the cloud: never a group like Everyone.
if ($sid -notmatch '\AS-1-(5-21|12-1)-') { throw "$User is not a person's account" }
$texts = @{}
foreach ($pair in @('runner.ps1', $HyperV), @('counters-runner.ps1', $Counters)) {
  $bytes = $texts[$pair[0]] = [IO.File]::ReadAllBytes((Join-Path $From $pair[0]))
  $hash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)) -replace '-'
  if ($hash -ne $pair[1]) { throw "$($pair[0]) is not the file that was reviewed. Nothing was changed." }
}

# 2. From here on nobody starts a run. One that goes on is not disturbed.
foreach ($copy in $copies) {
  if ($task = task_of $copy) { $copy.before = @{ xml = $task.Xml; rights = $task.GetSecurityDescriptor(4); enabled = $task.Enabled } }
}
function let_go {
  foreach ($copy in $copies) { if ($copy.before -and ($task = task_of $copy)) { $task.Enabled = $copy.before.enabled } }
}
try {
  foreach ($copy in $copies) { if ($copy.before) { (task_of $copy).Enabled = $false } }
  foreach ($copy in $copies) {
    if ($copy.before -and (goes_on $copy)) { throw "a run of $($copy.name) goes on: start this again when it has ended" }
  }

  # 3. The new runners beside the old ones, and whether they could run.
  foreach ($copy in $copies) { tidy $copy }
  foreach ($copy in $copies) {
    $new = "$($copy.root).new"
    make_root $new $copy $texts[$copy.file]
    $words = $copy.words
    & "$new\runner.ps1" -Clear @words # what a run left, since none goes on
    & "$new\runner.ps1" -Ready @words
  }
} catch {
  $why = $_.Exception.Message
  foreach ($copy in $copies) { try { delete "$($copy.root).new" } catch { "  $($copy.root).new is still there" } }
  let_go
  throw "$why. What was installed before is as it was."
}
'the new runners are there, and could run'

# 4. They take the old ones' place, and are tried. Whatever fails puts these back.
try {
  # Everybody may put tasks into a folder of the scheduler's that has no rights of its own.
  $rights = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;AU)'
  if ($tasks) { $tasks.SetSecurityDescriptor($rights, 0) } else { $tasks = $scheduler.GetFolder('\').CreateFolder('vtr', $rights) }
  foreach ($copy in $copies) {
    if (Test-Path -LiteralPath $copy.root) { Move-Item -LiteralPath $copy.root -Destination "$($copy.root).old"; $copy.aside = $true }
    Move-Item -LiteralPath "$($copy.root).new" -Destination $copy.root
    $copy.placed = $true
    if (task_of $copy) { $tasks.DeleteTask($copy.task, 0) } # also one that somebody else made
    register $copy (xml_of $copy) "O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;$sid)"
    verify $copy
  }
  foreach ($copy in $copies) { try_it $copy }
} catch {
  $why = $_.Exception.Message
  $left = @()
  foreach ($copy in $copies) {
    $root = $copy.root
    # Each step by itself: one that fails is no reason to leave out the others.
    foreach ($step in @(
        @("the new task $($copy.task) is still there", { if ($copy.placed -and ($task = task_of $copy)) { $task.Enabled = $false; $task.Stop(0); $tasks.DeleteTask($copy.task, 0) } }),
        @("$root is still the new one", { if ($copy.placed) { delete $root } }),
        @("the old one is in $root.old", { if ($copy.aside) { Move-Item -LiteralPath "$root.old" -Destination $root } }),
        @("$root.new is still there", { delete "$root.new" }),
        @("the old task $($copy.task) is not back", {
            if ($copy.before -and -not (task_of $copy)) { register $copy $copy.before.xml $copy.before.rights }
          }))) {
      try { & $step[1] } catch { $left += "$($step[0]) ($($_.Exception.Message))" }
    }
  }
  try { let_go } catch { $left += "a task is still disabled ($($_.Exception.Message))" }
  if ($left.Count) { throw "$why. NOT all that was installed before is back: $($left -join '; '). Starting this again tidies it." }
  throw "$why. What was installed before is back."
}

# 5. The old results go to the new one. This is not worth a way back: the runner works already.
foreach ($copy in $copies) {
  "$($copy.name): installed in $($copy.root), started by \vtr\$($copy.task), at most $($copy.minutes) minutes a run"
  try { tidy $copy } catch { "  $($copy.root).old is still there ($($_.Exception.Message)); starting this again tidies it" }
}
'done: all three were started by their tasks, and answered'
