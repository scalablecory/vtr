# Runs runner.ps1, the copy beside this file, unmodified and unelevated, against a fake Hyper-V
# module and a fake COM1 pipe: fourteen runs, about 90 s. A manual check, for Windows PowerShell.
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
foreach ($name in 'inbox', 'work', 'out') {
  [void](New-Item -ItemType Directory -Force -Path (Join-Path $Folder $name))
}
$Folder = (Resolve-Path -LiteralPath $Folder).ProviderPath
$inbox = Join-Path $Folder 'inbox'
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'runner.ps1') -Destination $Folder
@{ inbox = $inbox } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Folder 'config.json') -Encoding UTF8
[IO.File]::WriteAllText((Join-Path $inbox 'i.vhdx'), 'vhdxfile, a fake')

# What the fake VM is, and what was asked of it. unheard, stalled and left count what its
# console met: 20 ms with nobody connected, 20 ms with a full pipe, a reader that went.
$global:fake = [hashtable]::Synchronized(@{
    state = 'None'; boots = 0; notes = ''; disk = $null; mac = $null; macs = 0
    calls = New-Object Collections.ArrayList
    sizes = New-Object Collections.ArrayList
    stop = $false; off_at = 0; unheard = 0; stalled = 0; left = 0
    stopping = 0 }) # how many more times a VM that turns off says that it still does

New-Module -Name 'Hyper-V' -ScriptBlock {
  function vm { [pscustomobject]@{ Name = 'vtr-test'; Id = 'id'; Notes = $global:fake.notes; State = $global:fake.state } }
  function log($text) { [void]$global:fake.calls.Add($text) }
  function leaf($path) { Split-Path $path -Leaf }

  # What a VM that is turning off refuses, and says.
  function refuse_stopping {
    if ($global:fake.state -eq 'Stopping') { throw 'The operation cannot be performed while the virtual machine is in its current state.' }
  }
  function Get-VM {
    param($Id)
    if ($global:fake.state -eq 'Stopping' -and --$global:fake.stopping -le 0) { $global:fake.state = 'Off' }
    if ($global:fake.state -ne 'None') { vm }
  }
  function New-VM {
    param($Name, $Generation, $MemoryStartupBytes, [switch]$NoVHD, $Path)
    $global:fake.state = 'Off'
    $global:fake.mac = 'first'
    vm
  }
  function Set-VM {
    param($VM, $Notes, [switch]$StaticMemory, $ProcessorCount, $CheckpointType, $AutomaticStartAction, $AutomaticStopAction)
    $global:fake.notes = $Notes
  }
  function Remove-VM {
    param($VM, [switch]$Force)
    refuse_stopping
    $global:fake.state = 'None'
    log 'Remove-VM'
  }
  function Stop-VM {
    param($VM, [switch]$TurnOff, [switch]$Force)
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

  function Get-VHD { param($Path) [pscustomobject]@{ VhdType = 'Fixed'; ParentPath = $null; Size = 64MB } }
  function New-VHD {
    param($Path, $SizeBytes, [switch]$Fixed)
    [IO.File]::WriteAllText($Path, 'x')
    log "New-VHD $(leaf $Path) $SizeBytes"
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

# The management interface, of which the runner asks one thing: a picture of the screen. The
# fake's starts with four pixels of 0x1234 and has four bytes more than its pixels, as the
# real Hyper-V's has (where, and what they say, is a guess). `sizes` has the length of each
# picture of the run instead, -1 for none at all. What was asked for goes to `calls`.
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
    $server = New-Object IO.Pipes.NamedPipeServerStream('vtr-test', 'InOut', 1, 'Byte', 'Asynchronous', 0, 512)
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
}

go 'plain' @{ seconds = 3 }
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
