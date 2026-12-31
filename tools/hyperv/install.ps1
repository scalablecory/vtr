# Installs the runners that a user may start without a prompt, or with -Remove takes them out
# again. Needs elevation once. tools/hyperv/install_line.py prints the line that starts it.
#
# Each runner gets a folder of its own in C:\Program Files and a scheduled task that runs it as
# the system itself. The user may start the task, read the results, and put files into the
# folder "in", and no more. So nothing of theirs (a variable, a module, a link) is followed by
# what runs with more rights than they have.
#
# It begins by deleting every task and folder that has one of these names, whoever made it, and
# the results of earlier runs with them. Then it installs, and starts each runner once by its
# task with a request that asks for nothing but an answer. When a step fails, all is deleted
# again. So whatever it finds, it ends with these runners or with none, and may be started again.
param(
  [Parameter(Mandatory)][string]$User,     # DOMAIN\name, who may start them
  [Parameter(Mandatory)][string]$HyperV,   # the sha256 of tools/hyperv/runner.ps1, as it was reviewed
  [Parameter(Mandatory)][string]$Counters, # that of tools/perf/counters/runner.ps1
  [Parameter(Mandatory)][string]$From,     # has them as runner.ps1 and counters-runner.ps1
  [switch]$Remove, # no more than the beginning
  [string]$Into # another place than C:\Program Files, for install_check.ps1 alone
)
# Before any command, as in runner.ps1.
$env:PSModulePath = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\Modules"
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (-not $Into) { $Into = [Environment]::GetFolderPath('ProgramFiles') }
$powershell = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\powershell.exe"
$seconds_max = 60 # that a task may take to stop, and to answer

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

# The scheduler itself, since its cmdlets cannot say who may start a task.
$scheduler = New-Object -ComObject Schedule.Service
$scheduler.Connect()
# Nothing when it is not there. Any other error is told: something may be there.
function or_nothing($ask) {
  try { & $ask } catch { if ($_.Exception.GetBaseException() -isnot [IO.FileNotFoundException]) { throw } }
}
function folder_of_tasks { or_nothing { $scheduler.GetFolder('\vtr') } }
function task_of($copy) { if ($folder = folder_of_tasks) { or_nothing { $folder.GetTask($copy.task) } } }

# Its state would not say so: a disabled task has the state "disabled" while it runs.
function wait_for_end($copy) {
  $waited = [Diagnostics.Stopwatch]::StartNew()
  while (($task = task_of $copy) -and $task.GetInstances(0).Count) {
    if ($waited.Elapsed.TotalSeconds -gt $seconds_max) { throw "it still runs after $seconds_max s" }
    Start-Sleep -Milliseconds 200
  }
}

# The file of an older task can name the user alone and belong to the administrators. Then the
# scheduler tells an administrator "Access is denied" (2026-12-30), until the file gives them
# rights. The owner of a file may always give them.
function take_rights($copy) {
  $file = New-Object IO.FileInfo "$([Environment]::SystemDirectory)\Tasks\vtr\$($copy.task)"
  if (-not $file.Exists) { return }
  foreach ($one in $file, $file.Directory) {
    if ($one.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "$($one.FullName) is a link" }
  }
  $rights = $file.GetAccessControl('Access')
  $us = New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-544' # administrators
  $rights.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule $us, 'FullControl', 'Allow'))
  $file.SetAccessControl($rights)
}

# Deletes every task and folder of these names. What a cut-off run left, a VM or a recording,
# is ended by the reviewed runner in the old one's place, which nobody can start any more. Each
# step by itself: one that fails is no reason to leave out the others. Throws what is left.
function take_out {
  $left = @()
  foreach ($copy in $copies) {
    $root = $copy.root
    $words = $copy.words
    foreach ($step in @(
        @("the task \vtr\$($copy.task)", { task_of $copy }, {
            # Without them the scheduler decides: it may still do what follows.
            $why = ''
            try { take_rights $copy } catch { $why = "; administrators got no rights to its file: $($_.Exception.Message)" }
            try {
              $task = task_of $copy
              $task.Enabled = $false
              $task.Stop(0)
              wait_for_end $copy
              (folder_of_tasks).DeleteTask($copy.task, 0)
            } catch { throw "$($_.Exception.Message)$why" }
          }),
        @("what a run of $($copy.name) may have left", { Test-Path -LiteralPath $root }, {
            [void][IO.Directory]::CreateDirectory("$root\work")
            [IO.File]::WriteAllBytes("$root\runner.ps1", $texts[$copy.file])
            & "$root\runner.ps1" -Clear @words
          }),
        @($root, { Test-Path -LiteralPath $root }, { Remove-Item -LiteralPath $root -Recurse -Force }))) {
      try { if (& $step[1]) { & $step[2]; "  deleted $($step[0])" } } catch { $left += "$($step[0]) ($($_.Exception.Message))" }
    }
  }
  if ($left.Count) { throw "NOT deleted: $($left -join '; ')" }
}
function drop_folder { if (folder_of_tasks) { try { $scheduler.GetFolder('\').DeleteFolder('vtr', 0) } catch { } } } # it stays while it has tasks of others

$task_rights = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)'
$administrators = '(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'
function make_folder($path, $rights) {
  $security = New-Object Security.AccessControl.DirectorySecurity
  $security.SetSecurityDescriptorSddlForm("O:BAG:BAD:PAI$administrators$rights")
  [void][IO.Directory]::CreateDirectory($path, $security)
}

# "in" is closed to the user, and so is the task, until let_in: nothing that they do meanwhile
# is in the way of the tries, or leads what these write to another place. One file there is
# never theirs: while a folder has one, Windows lets nobody turn it into a link.
function make_root($copy) {
  $root = $copy.root
  make_folder $root "(A;OICI;0x1200a9;;;$sid)"
  make_folder "$root\out" "(A;OICI;0x1200a9;;;$sid)"
  make_folder "$root\work" $copy.work
  make_folder "$root\in" ''
  $security = New-Object Security.AccessControl.FileSecurity
  $security.SetSecurityDescriptorSddlForm("O:BAG:BAD:PAI(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;$sid)")
  (New-Object IO.FileStream "$root\in\keep", 'CreateNew', 'Write', 'None', 4096, 'None', $security).Dispose()
  [IO.File]::WriteAllBytes("$root\runner.ps1", $texts[$copy.file])
  # Where the half in WSL looks for the folder.
  @{ inbox = "$root\in"; vm = $copy.name } | ConvertTo-Json | Set-Content -LiteralPath "$root\config.json" -Encoding UTF8
}

# From here on the user may start the task, add files to "in", and change those that they added.
function let_in($copy) {
  (task_of $copy).SetSecurityDescriptor("$task_rights(A;;0x1200a9;;;$sid)", 0)
  verify $copy
  $security = New-Object Security.AccessControl.DirectorySecurity
  $security.SetSecurityDescriptorSddlForm("D:PAI$administrators(A;;0x1200ab;;;$sid)(A;OIIO;0x1301bf;;;$sid)", 'Access')
  (New-Object IO.DirectoryInfo "$($copy.root)\in").SetAccessControl($security)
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

# One start by the task, with a request for an answer alone.
function try_it($copy) {
  $id = "install-$([DateTime]::UtcNow.Ticks)"
  @{ id = $id; check = $true } | ConvertTo-Json | Set-Content -LiteralPath "$($copy.root)\in\request.json" -Encoding UTF8
  [void](task_of $copy).Run($null)
  $waited = [Diagnostics.Stopwatch]::StartNew()
  $answers = "$($copy.root)\out\$id\result.json", "$($copy.root)\out\result.json" # the second when it was refused
  while (-not ($answer = @($answers | Where-Object { Test-Path -LiteralPath $_ })).Count) {
    if ($waited.Elapsed.TotalSeconds -gt $seconds_max) { throw "$($copy.name): its task gave no answer in $seconds_max s" }
    Start-Sleep -Milliseconds 200
  }
  wait_for_end $copy # its last step is the answer
  $said = Get-Content -LiteralPath $answer[0] -Raw | ConvertFrom-Json
  if (-not $said.ok -or $said.ended -ne 'checked') { throw "$($copy.name): its task answered: $($said.error)" }
  Remove-Item -LiteralPath "$($copy.root)\in\request.json" -Force
}

# What can be known before anything is changed.
$sid = (New-Object Security.Principal.NTAccount $User).Translate([Security.Principal.SecurityIdentifier]).Value
# An account of this computer, of a domain, or of the cloud, and none of Windows' own groups,
# like Everyone. A group that somebody made there would pass: install_line.py names a person.
if ($sid -notmatch '\AS-1-(5-21|12-1)-') { throw "$User is not a person's account" }
$texts = @{}
foreach ($pair in @('runner.ps1', $HyperV), @('counters-runner.ps1', $Counters)) {
  $bytes = $texts[$pair[0]] = [IO.File]::ReadAllBytes((Join-Path $From $pair[0]))
  $hash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)) -replace '-'
  if ($hash -ne $pair[1]) { throw "$($pair[0]) is not the file that was reviewed. Nothing was changed." }
}

if ($Remove) {
  take_out
  drop_folder
  'nothing of the runners is left'
  return
}
try {
  # Everybody may put tasks into a folder of the scheduler's that has no rights of its own. So
  # this comes first: what is deleted then cannot be made again by them.
  $rights = "$task_rights(A;;0x1200a9;;;AU)"
  if ($folder = folder_of_tasks) { $folder.SetSecurityDescriptor($rights, 0) } else { $folder = $scheduler.GetFolder('\').CreateFolder('vtr', $rights) }
  'what is there already goes first'
  take_out
  foreach ($copy in $copies) {
    make_root $copy
    $words = $copy.words
    & "$($copy.root)\runner.ps1" -Clear @words # a VM with our mark, whose folder is gone
    & "$($copy.root)\runner.ps1" -Ready @words
    # With its rights in the same step. 2: it is an error if it is there. 5: the system's account.
    [void]$folder.RegisterTask($copy.task, (xml_of $copy), 2, 'SYSTEM', $null, 5, $task_rights)
    verify $copy
  }
  foreach ($copy in $copies) { try_it $copy }
  foreach ($copy in $copies) { let_in $copy }
} catch {
  $why = $_.Exception.Message
  "it failed: $why"
  'so all of it goes again'
  $left = ''
  try { take_out; drop_folder } catch { $left = "`n$($_.Exception.Message)" }
  throw "$why$left`n$(if ($left) { 'The runners are not installed, and not all of them is gone.' } else { 'Nothing is installed.' }) Tell Claude all that this window says. The same line may be pasted again."
}
foreach ($copy in $copies) { "$($copy.name): installed in $($copy.root), started by \vtr\$($copy.task), at most $($copy.minutes) minutes a run" }
'done: all three were started by their tasks, and answered'
