# Runs runner.ps1, the copy beside this file, unmodified and unelevated, against a fake Hyper-V
# module and a fake COM1 pipe, under both names that it can have: 24 runs, about 85 s. A
# manual check, for Windows PowerShell. The machine of the other name runs all the while.
# In a folder of WSL (\\wsl.localhost\...) it also tries files that are links, which only an
# administrator can make elsewhere; on a drive of Windows, a folder that is one.
#
#   powershell -ExecutionPolicy Bypass -File runner_check.ps1 -Folder C:\a\new\folder
#
# Nothing here reaches the real Hyper-V: every Hyper-V\ command is a function below, and so is
# Get-WmiObject, by which the runner asks Hyper-V's management interface. So it
# shows what the runner asks for and how it treats the console, and not whether Hyper-V
# accepts it. Exit status: the number of checks that failed.
param([Parameter(Mandatory)][string]$Folder) # new or empty: the runs' files are left in it
$ErrorActionPreference = 'Stop'

if (Test-Path -LiteralPath $Folder) {
  if (Get-ChildItem -LiteralPath $Folder -Force) { throw "$Folder is not empty" }
}
[void](New-Item -ItemType Directory -Force -Path $Folder)
$everything = (Resolve-Path -LiteralPath $Folder).ProviderPath

# From here on $Folder is one copy of the runner, and $inbox its requests.
function use_copy($vm) {
  $script:Folder = Join-Path $everything $vm
  $script:inbox = Join-Path $Folder 'in'
  foreach ($name in 'in', 'work', 'out') { [void](New-Item -ItemType Directory -Force -Path (Join-Path $Folder $name)) }
  Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Destination $Folder
  @{ inbox = $inbox; vm = $vm } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Folder 'config.json') -Encoding UTF8
  put_image
  $global:fake.name = $vm
}

# A fake image, as far as the runner reads one itself, with one byte that is not 0.
function put_image($at = 9, $length = 192KB) {
  $bytes = New-Object byte[] $length
  [Text.Encoding]::ASCII.GetBytes('vhdxfile').CopyTo($bytes, 0)
  $bytes[$at] = 7
  [IO.File]::WriteAllBytes((Join-Path $inbox 'i.vhdx'), $bytes)
}

# What the fake VM is, and what was asked of it. unheard, stalled and left count what its
# console met: 20 ms with nobody connected, 20 ms with a full pipe, a reader that went.
$global:fake = [hashtable]::Synchronized(@{
    name = ''; free = 100GB; harmed = 0 # of the drive; and how often the other machine was touched
    vhd = @{ VhdType = 'Fixed'; ParentPath = $null; Size = 64MB; FileSize = 68MB }
    path = ''; set_fails = 0 # the VM's folder; which call of Set-VM fails, none if 0
    state = 'None'; boots = 0; notes = ''; disk = $null; mac = $null; macs = 0
    calls = New-Object Collections.ArrayList
    sizes = New-Object Collections.ArrayList
    stop = $false; off_at = 0; unheard = 0; stalled = 0; left = 0
    stopping = 0 }) # how many more times a VM that turns off says that it still does

New-Module -Name 'Hyper-V' -ScriptBlock {
  function vm { [pscustomobject]@{ Name = $global:fake.name; Id = 'id'; Notes = $global:fake.notes; Path = $global:fake.path; State = $global:fake.state } }
  # The other machine: it carries the same mark, and runs.
  function other_vm {
    $name = $(if ($global:fake.name -eq 'vtr-test') { 'vtr-databases' } else { 'vtr-test' })
    [pscustomobject]@{ Name = $name; Id = 'other'; Notes = 'made by vtr hyperv-runner; deleted after each run'; Path = ''; State = 'Running' }
  }
  function not_other($vm) { if ($vm -and $vm.Id -ne 'id') { ++$global:fake.harmed; throw 'the other machine was touched' } }
  function log($text) { [void]$global:fake.calls.Add($text) }
  function leaf($path) { Split-Path $path -Leaf }

  # What a VM that is turning off refuses, and says.
  function refuse_stopping {
    if ($global:fake.state -eq 'Stopping') { throw 'The operation cannot be performed while the virtual machine is in its current state.' }
  }
  function Get-VM {
    param($Id)
    if ($global:fake.state -eq 'Stopping' -and --$global:fake.stopping -le 0) { $global:fake.state = 'Off' }
    if (-not $Id) { other_vm }
    if ($global:fake.state -ne 'None') { vm }
  }
  function Get-VMSwitch { param($Name) if (-not $global:fake.no_switch) { $Name } }
  function New-VM {
    param($Name, $Generation, $MemoryStartupBytes, [switch]$NoVHD, $Path)
    if ($Name -cne $global:fake.name) { ++$global:fake.harmed }
    log "New-VM $Name"
    $global:fake.state = 'Off'
    $global:fake.mac = 'first'
    $global:fake.path = "$Path\$Name"
    $global:fake.notes = ''
    vm
  }
  function Set-VM {
    param($VM, $Notes, [switch]$StaticMemory, $ProcessorCount, $CheckpointType, $AutomaticStartAction, $AutomaticStopAction)
    log "Set-VM $(@($PSBoundParameters.Keys | Sort-Object) -join ' ')"
    if ($global:fake.set_fails -and --$global:fake.set_fails -eq 0) { throw 'Hyper-V sets nothing' }
    if ($Notes) { $global:fake.notes = $Notes }
  }
  function Remove-VM {
    param($VM, [switch]$Force)
    not_other $VM
    refuse_stopping
    $global:fake.state = 'None'
    log 'Remove-VM'
  }
  function Stop-VM {
    param($VM, [switch]$TurnOff, [switch]$Force)
    not_other $VM
    log 'Stop-VM'
    refuse_stopping
    $global:fake.state = 'Off'
  }
  function Start-VM { param($VM) ++$global:fake.boots; $global:fake.state = 'Running' }
  function Restart-VM { param($VM, [switch]$Force) ++$global:fake.boots; log 'Restart-VM' }
  function Suspend-VM { param($VM) log 'Suspend-VM' }
  function Resume-VM { param($VM) log 'Resume-VM' }
  function Set-VMComPort { param($VM, $Number, $Path) log "com $Path" }
  function Set-VMFirmware { param($VM, $EnableSecureBoot, $FirstBootDevice) }

  function Get-VMNetworkAdapter {
    param($VM)
    if ($global:fake.mac) { [pscustomobject]@{ MacAddress = $global:fake.mac } }
  }
  function Remove-VMNetworkAdapter {
    param([Parameter(ValueFromPipeline)]$Adapter)
    process { if ($Adapter) { $global:fake.mac = $null; log 'Remove-Adapter' } }
  }
  function Add-VMNetworkAdapter {
    param($VM, $SwitchName, $StaticMacAddress)
    $global:fake.mac = $StaticMacAddress
    if (-not $StaticMacAddress) {
      ++$global:fake.macs
      $global:fake.mac = "new-$($global:fake.macs)"
    }
    log "Add-Adapter $($global:fake.mac)"
  }
  function Disconnect-VMNetworkAdapter { param([Parameter(ValueFromPipeline)]$Adapter) process { log 'Disconnect' } }
  function Connect-VMNetworkAdapter { param([Parameter(ValueFromPipeline)]$Adapter, $SwitchName) process { log 'Connect' } }
  function Set-VMNetworkAdapterVlan {
    param([Parameter(ValueFromPipeline)]$Adapter, [switch]$Access, $VlanId, [switch]$Trunk, $AllowedVlanIdList, $NativeVlanId, [switch]$Untagged)
    process { log "Vlan access=$Access $VlanId trunk=$Trunk $AllowedVlanIdList untagged=$Untagged" }
  }

  function Get-VHD { param($Path) [pscustomobject]$global:fake.vhd }
  function New-VHD {
    param($Path, $SizeBytes, [switch]$Fixed, [switch]$Dynamic)
    [IO.File]::WriteAllText($Path, 'x')
    log "New-VHD $(leaf $Path) $SizeBytes$(if ($Dynamic) { ' dynamic' })"
  }
  function Resize-VHD { param($Path, $SizeBytes) log "Resize-VHD $(leaf $Path) $SizeBytes" }
  function Add-VMHardDiskDrive {
    param($VM, $ControllerType, $ControllerNumber, $ControllerLocation, $Path)
    if ($ControllerLocation -eq 5) { $global:fake.disk = $Path }
    log "Add-Disk $ControllerLocation $(leaf $Path)"
  }
  function Get-VMHardDiskDrive {
    param($VM, $ControllerType, $ControllerNumber, $ControllerLocation)
    if ($ControllerLocation -ne 5) { return 'boot' }
    if ($global:fake.disk) { [pscustomobject]@{ Path = $global:fake.disk } }
  }
  function Set-VMHardDiskDrive { param($VMHardDiskDrive, $Path) $global:fake.disk = $Path; log "Swap $(leaf $Path)" }
  function Remove-VMHardDiskDrive {
    param($VMName, $ControllerType, $ControllerNumber, $ControllerLocation)
    $global:fake.disk = $null
    log 'Remove-Disk'
  }
  function Add-VMDvdDrive { param($VM, $ControllerNumber, $ControllerLocation) log 'Add-Dvd' }
  function Remove-VMDvdDrive { param($VMName, $ControllerNumber, $ControllerLocation) log 'Remove-Dvd' }
  Export-ModuleMember -Function *-*
} | Import-Module -Global
function global:Get-WinEvent { }
function global:Get-Volume { param($FilePath) [pscustomobject]@{ SizeRemaining = $global:fake.free } }

# The management interface, of which the runner asks one thing: a picture of the screen. The
# fake's has its whole length in four bytes before its pixels, as the real Hyper-V's has, and
# starts with four pixels of 0x1234. `sizes` has the length of each picture of the run
# instead, -1 for none at all. What was asked for goes to `calls`.
function global:Get-WmiObject {
  param($Namespace, $Class, $Filter)
  if ($Class -eq 'Msvm_ComputerSystem') {
    [void]$global:fake.calls.Add("machine $Filter")
    $machine = New-Object psobject
    $machine | Add-Member ScriptMethod GetRelated {
      [pscustomobject]@{ Path = [pscustomobject]@{ Path = "$($args[0]) by $($args[1])" } }
    }
    return $machine
  }
  $service = New-Object psobject
  $service | Add-Member ScriptMethod GetMethodParameters {
    $ask = [pscustomobject]@{ asked = @{} }
    $ask | Add-Member ScriptMethod SetPropertyValue { $this.asked[$args[0]] = $args[1] }
    $ask
  }
  $service | Add-Member ScriptMethod InvokeMethod {
    $asked = $args[1].asked
    [void]$global:fake.calls.Add("$($args[0]) $($asked.TargetSystem) $($asked.WidthPixels)x$($asked.HeightPixels)")
    $size = 4 + 2 * $asked.WidthPixels * $asked.HeightPixels
    if ($global:fake.sizes.Count) {
      $size = $global:fake.sizes[0]
      $global:fake.sizes.RemoveAt(0)
    }
    if ($size -lt 0) { return [pscustomobject]@{ ReturnValue = 0; ImageData = $null } }
    $bytes = New-Object byte[] $size
    if ($size -gt 12) {
      $bytes[1] = 0x18; $bytes[3] = 0x04 # 1572868, the high byte first
      for ($i = 4; $i -lt 12; $i += 2) { $bytes[$i] = 0x34; $bytes[$i + 1] = 0x12 }
    }
    [pscustomobject]@{ ReturnValue = 0; ImageData = $bytes }
  }
  $service
}

# The fake machine's COM1: "boot N", a numbered tick every 50 ms, a broken pipe at each reset,
# and last words before it goes off (at tick off_at of a boot, if that is not 0).
$machine = [powershell]::Create()
[void]$machine.AddScript({
  param($fake)
  while (-not $fake.stop) {
    if ($fake.state -ne 'Running') { Start-Sleep -Milliseconds 20; continue }
    $boot = $fake.boots
    $server = New-Object IO.Pipes.NamedPipeServerStream($fake.name, 'InOut', 1, 'Byte', 'Asynchronous', 0, 512)
    $wait = $server.WaitForConnectionAsync()
    $said = $false
    $tick = 0
    $pending = $null
    try {
      while (-not $fake.stop -and $fake.boots -eq $boot -and $fake.state -eq 'Running') {
        if (-not $wait.IsCompleted) { Start-Sleep -Milliseconds 20; ++$fake.unheard; continue }
        if ($pending -and -not $pending.IsCompleted) { Start-Sleep -Milliseconds 20; ++$fake.stalled; continue }
        if ($pending -and $pending.IsFaulted) { throw 'the reader left' }
        ++$tick
        $last = $fake.off_at -and $tick -ge $fake.off_at
        $line = $(if ($last) { "last words`n" } elseif ($said) { "tick $boot.$tick`n" } else { "boot $boot`n" })
        $said = $true
        $bytes = [Text.Encoding]::ASCII.GetBytes($line)
        $pending = $server.WriteAsync($bytes, 0, $bytes.Length)
        if ($last) {
          $fake.state = $(if ($fake.stopping) { 'Stopping' } else { 'Off' })
          Start-Sleep -Milliseconds 100
        }
        Start-Sleep -Milliseconds 50
      }
    } catch { ++$fake.left } finally { $server.Dispose() }
  }
}).AddArgument($global:fake)
$running = $machine.BeginInvoke()

$failures = 0
function check($what, $good) {
  if ($good) { "  ok   $what" } else { "  FAIL $what"; ++$script:failures }
}
function event($at, $do) { @{ at = $at; do = $do } }

# One run of the runner: its request, result and console are $asked, $result and $console.
# $refused: how many of its events are not to be done.
function go($id, $request, $off_at = 0, $stopping = 0, $refused = 0) {
  $fake.stopping = $stopping
  $fake.calls.Clear()
  $fake.boots = 0
  $fake.off_at = $off_at
  foreach ($name in 'unheard', 'stalled', 'left', 'macs') { $fake[$name] = 0 }
  $script:asked = $request
  $request.id = $id
  $request.image = 'i.vhdx'
  $request | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $inbox 'request.json') -Encoding UTF8
  & (Join-Path $Folder 'runner.ps1') | Out-Null
  $out = Join-Path $Folder "out\$id"
  $script:result = Get-Content -LiteralPath (Join-Path $out 'result.json') -Raw | ConvertFrom-Json
  $heard = Join-Path $out 'console.txt'
  $script:console = $(if (Test-Path -LiteralPath $heard) { Get-Content -LiteralPath $heard -Raw } else { '' })
  "$id`: ok=$($result.ok) ended='$($result.ended)' error='$($result.error)' unheard=$($fake.unheard) stalled=$($fake.stalled) left=$($fake.left)"
  check 'ran without an error' ($result.ok -and -not $result.error)
  check "every event done, but $refused" (@($result.events | Where-Object { $_.said -ne 'done' }).Count -eq $refused)
  check 'the VM is gone, the work folder empty' ($fake.state -eq 'None' -and -not (Get-ChildItem (Join-Path $Folder 'work') -Force))
  check "it was $($fake.name), and the other machine runs on" ($fake.calls -ccontains "New-VM $($fake.name)" -and -not $fake.harmed)
}

# Whether the runner refuses a request with these fields, and with which words. No VM is made.
function refuses($field, $value, $words) {
  $request = @{ id = 'x'; image = 'i.vhdx'; $field = $value }
  $request | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $inbox 'request.json') -Encoding UTF8
  $said = 'taken'
  try { & (Join-Path $Folder 'runner.ps1') -CheckOnly | Out-Null } catch { $said = $_.Exception.Message }
  check "$field = $value`: $said" ($said -match $words)
}

# The databases' machine first: what the other may, and it may not.
use_copy 'vtr-databases'
go 'data' @{ seconds = 3; network = $true }
check 'the boot was heard' ($console -match 'boot 1')
check 'it has a second disk that grows, and it is empty' ($fake.calls -ccontains 'New-VHD data.vhdx 17179869184 dynamic' -and $fake.calls -ccontains 'Add-Disk 1 data.vhdx')
go 'until' @{ seconds = 9; until = @('tick 1.10') }
check 'ended by the text' ($result.ended -match 'tick 1.10' -and $result.seconds -lt 5)
go 'last-words' @{ seconds = 43200; memory_mb = 4096; cores = 4 } 20
check 'the last words were heard' ($result.ended -eq 'the VM turned off' -and $console -match 'last words')
refuses 'seconds' 43201 'not in 1\.\.43200'
refuses 'seconds' 43200 'taken'
refuses 'memory_mb' 4098 'not in 64\.\.4096'
refuses 'cores' 5 'not in 1\.\.4'
refuses 'events' @(, (event 1 'reset')) 'no events'
refuses 'console_closed' $true 'no events'
refuses 'vm' 'vtr-test' 'unknown field'
refuses 'data' 1 'unknown field'

# A run that fails: what it says matches $words, and nothing of it is left. $request: its text.
# Returns through $result.
function fails($what, $request, $words, $id = '') {
  $fake.calls.Clear()
  if ($request -isnot [string]) { $id = $request.id; $request = $request | ConvertTo-Json }
  if ($request) { [IO.File]::WriteAllText("$inbox\request.json", $request) }
  & (Join-Path $Folder 'runner.ps1') | Out-Null
  $script:result = Get-Content -LiteralPath (Join-Path $Folder "out\$id\result.json") -Raw | ConvertFrom-Json
  check "$what`: $($result.error)" (-not $result.ok -and $result.error -cmatch $words -and $fake.state -eq 'None' -and -not (Get-ChildItem (Join-Path $Folder 'work') -Force))
}

# Without room for the data nothing starts, and all is deleted.
$fake.free = 31GB
fails 'a drive that is nearly full' @{ id = 'full'; image = 'i.vhdx' } '32 GB free'
check 'its VM was there and was deleted' ($fake.calls -ccontains 'Remove-VM')
$fake.free = 100GB

# An image says of itself what it is.
$good = $fake.vhd
$fake.vhd = $good + @{}; $fake.vhd.Size = 69MB # its file has 68
fails 'an image called fixed that can grow' @{ id = 'grows'; image = 'i.vhdx' } 'larger than its file'
$fake.vhd.Size = $fake.vhd.FileSize = 1GB + 2MB
fails 'an image that is larger than any may be' @{ id = 'large'; image = 'i.vhdx' } 'larger than its file'
$fake.vhd = $good + @{}; $fake.vhd.VhdType = 'Dynamic'
fails 'an image that grows' @{ id = 'dynamic'; image = 'i.vhdx' } 'not a fixed disk'
$fake.vhd = $good
# The first and the last byte of each header's name of a log, and those around them.
foreach ($header in 64KB, 128KB) {
  foreach ($at in 48, 63) {
    put_image ($header + $at)
    fails "an image with a log, by byte $at at $header" @{ id = "log-$header-$at"; image = 'i.vhdx' } 'a log that was not played'
  }
  foreach ($at in 47, 64) {
    put_image ($header + $at)
    go "no-log-$header-$at" @{ seconds = 1 }
  }
}
put_image 9 (128KB + 63)
fails 'an image that ends in its second header' @{ id = 'short'; image = 'i.vhdx' } 'ends in its headers'
put_image

# A VM whose mark or settings Hyper-V did not take: ours by its folder.
foreach ($call in 1, 2) {
  $fake.set_fails = $call
  fails "Hyper-V refuses setting $call" @{ id = "set-$call"; image = 'i.vhdx' } 'Hyper-V sets nothing \(line'
  check 'and the VM was deleted' ($fake.calls -ccontains 'Remove-VM')
}
check 'the mark was set alone, before the rest' (@($fake.calls -like 'Set-VM *')[0] -ceq 'Set-VM Notes VM')

# What a request holds is not told: this process can read more than who asks.
fails 'a request that is no JSON' 'root:secret' '\Athe request is not JSON \(line'
fails 'a request that is a list' '["secret"]' '\Athe request is not an object \(line'
fails 'a request that is too long' ('"' + 'x' * 65KB + '"') 'request.json is too long'
fails 'an image that is not there' @{ id = 'none'; image = 'none.vhdx' } 'none.vhdx cannot be opened'
$secret = Join-Path $everything 'secret'
[IO.File]::WriteAllText($secret, 'secret')
if ($everything -match '\A\\\\wsl(\.localhost|\$)\\[^\\]+(\\.*)\z') {
  $there = $Matches[2] -replace '\\', '/'
  function link($kind, $name) {
    & "$([Environment]::SystemDirectory)\wsl.exe" -e ln $kind "$there/secret" "$there/vtr-databases/in/$name"
    if ($LASTEXITCODE) { throw 'no link was made' }
  }
  link '-sf' 'l.vhdx'
  fails 'an image that is a link' @{ id = 'link'; image = 'l.vhdx' } 'l.vhdx is a link'
  link '-f' 'l.vhdx'
  fails 'an image that is another file too' @{ id = 'hard'; image = 'l.vhdx' } 'l.vhdx has another name too'
  link '-sf' 'request.json'
  fails 'a request that is a link' '' 'request.json is a link'
  link '-f' 'request.json'
  fails 'a request that is another file too' '' 'request.json has another name too'
  Remove-Item -LiteralPath "$inbox\request.json"
  '  --   not tried here: a folder that is a link'
} else {
  '  --   not tried here: files that are links'
  Rename-Item -LiteralPath $inbox 'elsewhere'
  [void](New-Item -ItemType Junction -Path $inbox -Value (Join-Path $Folder 'elsewhere'))
  fails 'a folder that is a link' @{ id = 'folder'; image = 'i.vhdx' } 'does not lie in'
  [IO.Directory]::Delete($inbox)
  Rename-Item -LiteralPath (Join-Path $Folder 'elsewhere') 'in'
}

# What the installer asks. Its request has no image and makes no VM.
$fake.calls.Clear()
@{ id = 'asked'; check = $true } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $inbox 'request.json') -Encoding UTF8
& (Join-Path $Folder 'runner.ps1') | Out-Null
$asked = Get-Content -LiteralPath (Join-Path $Folder 'out\asked\result.json') -Raw | ConvertFrom-Json
check 'a request for an answer gets one, and no VM' ($asked.ok -and $asked.ended -ceq 'checked' -and -not $fake.calls.Count)
$fake.no_switch = $true
fails 'nor a yes where a run could not begin' @{ id = 'no-switch'; check = $true } 'no Default Switch'
$fake.no_switch = $false
refuses 'check' 1 'not true or false'

# PowerShell looks for a command's module in the user's folder until the first line is done.
$tree = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'runner.ps1'), [ref]$null, [ref]$null)
$first = $tree.EndBlock.Statements[0]
check 'it names the folder of its modules before anything' ($first.Extent.Text -match '\A\$env:PSModulePath = ' -and -not $first.Find({ $args[0] -is [Management.Automation.Language.CommandAst] }, $true))

function says($word) {
  try { & (Join-Path $Folder 'runner.ps1') @word | Out-Null; 'nothing' } catch { $_.Exception.Message }
}
check 'a word it does not know starts nothing' ((says @{ Other = $true }) -match 'parameter')
check 'it is ready' ((says @{ Ready = $true }) -eq 'nothing')
$fake.state = 'Running'
$fake.notes = 'somebody''s own'
$fake.path = "$Folder\workshop\vtr-databases" # not in work, though its name begins so
check 'a VM of this name that is somebody else''s is refused' ((says @{ Ready = $true }) -match 'not this script')
check 'and not deleted' ((says @{ Clear = $true }) -match 'not this script' -and $fake.state -eq 'Running')
$fake.notes = 'made by vtr hyperv-runner; deleted after each run'
check 'one that was cut off is told' ((says @{ Ready = $true }) -match 'cut off')
check 'and deleted' ((says @{ Clear = $true }) -eq 'nothing' -and $fake.state -eq 'None' -and -not $fake.harmed)
foreach ($name in 'work', 'WORK') {
  $fake.state = 'Running'
  $fake.notes = ''
  $fake.path = "$Folder\$name\vtr-databases"
  check "one without a mark in $name too" ((says @{ Clear = $true }) -eq 'nothing' -and $fake.state -eq 'None')
}
Remove-Item -LiteralPath (Join-Path $Folder 'config.json')
check 'with its name it needs no config.json' ((says @{ Ready = $true; Machine = 'vtr-databases' }) -eq 'nothing')

use_copy 'mine'
check 'a copy for any other name starts nothing' ((says @{ Ready = $true }) -match 'names no machine')
use_copy 'VTR-TEST'
check 'nor in other letters' ((says @{ Ready = $true }) -match 'names no machine')

use_copy 'vtr-test'
refuses 'seconds' 3601 'not in 1\.\.3600'
refuses 'memory_mb' 4098 'not in 64\.\.4096'
refuses 'cores' 9 'not in 1\.\.8'
refuses 'events' @(, (event 3601 'reset')) 'not in 0\.\.3600'

go 'plain' @{ seconds = 3 }
check 'it has no second disk' (-not ($fake.calls -like 'New-VHD*'))
check 'the boot was heard' ($console -match 'boot 1')

go 'until' @{ seconds = 9; until = @('tick 1.10') }
check 'ended by the text' ($result.ended -match 'tick 1.10' -and $result.seconds -lt 5)

go 'last-words' @{ seconds = 9 } 20
check 'the last words were heard' ($result.ended -eq 'the VM turned off' -and $console -match 'last words')

# Ended by the last words, while the VM still turns off and refuses everything.
go 'turning-off' @{ seconds = 9; until = @('last words') } 20 6
check 'the clean-up waited until it was off' (@($fake.calls -eq 'Stop-VM').Count -gt 1 -and $fake.calls -contains 'Remove-VM')

go 'reset' @{ seconds = 7; events = @((event 2 'reset'), (event 4 'reset')) }
check 'each boot was heard' ($console -match 'boot 1' -and $console -match 'boot 2' -and $console -match 'boot 3')

go 'stall' @{ seconds = 9; events = @((event 1 'stop-reading'), (event 6 'read-again')) }
$ticks = @([regex]::Matches($console, 'tick 1\.(\d+)') | ForEach-Object { [int]$_.Groups[1].Value })
$gaps = @(1..($ticks.Count - 1) | Where-Object { $ticks[$_] -ne $ticks[$_ - 1] + 1 }).Count
"       $($ticks.Count) ticks, $gaps gaps, last $($ticks[-1])"
check 'the pipe filled, and nothing was lost' ($fake.stalled -gt 10 -and $gaps -eq 0 -and $ticks.Count -gt 70)

go 'stall-reset' @{ seconds = 8; events = @((event 1 'stop-reading'), (event 3 'reset'), (event 5 'read-again')) }
check 'the boot after the reset was heard' ($console -match 'boot 2')

go 'close' @{ seconds = 7; events = @((event 2 'close-console'), (event 4 'open-console')) }
check 'the reader left, and heard it again' ($fake.left -ge 1 -and [regex]::Matches($console, 'boot 1').Count -ge 2)

go 'closed-start' @{ seconds = 5; console_closed = $true; events = @(, (event 3 'open-console')) }
check 'nobody listened at first, then it was heard' ($fake.unheard -gt 40 -and $console -match 'boot 1')

go 'never' @{ seconds = 3; console_closed = $true }
check 'it was never heard' (-not $console -and $result.ended -eq 'time was up')

$devices = @((event 1 'remove-adapter'), (event 1 'restore-adapter'), (event 1 'tag-adapter'),
  (event 1 'trunk-adapter'), (event 1 'untag-adapter'),
  (event 2 'add-disk'), (event 2 'grow-disk'), (event 2 'swap-disk'), (event 2 'swap-disk'), (event 2 'remove-disk'),
  (event 2 'add-read-only-disk'), (event 2 'remove-disk'),
  (event 3 'add-dvd'), (event 3 'remove-dvd'))
go 'devices' @{ seconds = 4; network = $true; events = $devices }
check 'events of one time ran in their order' ((@($result.events.do) -join ' ') -eq (@($asked.events.do) -join ' '))
check 'the removed address came back' (@($fake.calls -eq 'Add-Adapter new-1').Count -eq 2)
$fake.calls | ForEach-Object { "       $_" }

go 'screen' @{ seconds = 3; events = @((event 1 'screenshot'), (event 2 'screenshot')) }
$pictures = @(Get-ChildItem -LiteralPath (Join-Path $Folder 'out\screen') -Filter '*.rgb565' | Sort-Object Name)
check 'two pictures, in the run''s folder' (($pictures.Name -join ' ') -eq 'screen-1-1024x768.rgb565 screen-2-1024x768.rgb565')
$start = @([IO.File]::ReadAllBytes($pictures[0].FullName)[0..5])
check 'as Hyper-V gave them' ($pictures[0].Length -eq 1572868 -and ($start -join ' ') -eq '0 24 0 4 52 18')
check 'of this VM alone' (@($fake.calls -like 'machine *').Count -eq 2 -and -not @($fake.calls -like 'machine *' -ne "machine Name='id'"))
$fake.calls | ForEach-Object { "       $_" }

# Four are kept as they came, and three refused: nothing, no bytes, one byte too many.
foreach ($size in -1, 0, 1, 1572864, 1572870, 4194304, 4194305) { [void]$fake.sizes.Add($size) }
go 'sizes' @{ seconds = 3; events = @(1..7 | ForEach-Object { event 1 'screenshot' }) } 0 0 3
$pictures = @(Get-ChildItem -LiteralPath (Join-Path $Folder 'out\sizes') -Filter '*.rgb565' | Sort-Object Name)
check 'whatever came was kept, up to 4 MiB' ((@($pictures | ForEach-Object { $_.Length }) -join ' ') -eq '1 1572864 1572870 4194304')
$result.events | ForEach-Object { "       $($_.said)" }

go 'too-many' @{ seconds = 3; events = @(1..9 | ForEach-Object { event 1 'screenshot' }) } 0 0 1
check 'eight pictures and no more' (@(Get-ChildItem -LiteralPath (Join-Path $Folder 'out\too-many') -Filter '*.rgb565').Count -eq 8)

$fake.stop = $true
[void]$machine.EndInvoke($running)
"failures: $failures"
exit $failures
