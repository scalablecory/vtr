# Runs one image in one Hyper-V VM, then deletes the VM. It is installed twice, once for each
# name in $machines, each in a folder of its own with an inbox of its own. Two scheduled tasks
# start it elevated, which an unelevated process of the same user may do. So one VM of each
# name can run at a time, beside the other.
#
# The tasks give it no words. The request is INBOX\request.json; whatever is not listed in
# read_request is refused. It touches only the VM that this folder's config.json names, and
# only when that carries this script's mark, and only files under its own folder, which needs
# administrator rights to change.
[CmdletBinding()] # so that a word it does not know is refused, not dropped
param(
  [switch]$CheckOnly, # reads and checks the request, and does nothing else
  [switch]$Ready,     # for install.ps1: whether this copy could run here; changes nothing
  [switch]$Clear)     # for install.ps1: deletes this copy's VM if one was left, and its files

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Modules from the system's folder only: the user's own could be changed without elevation.
# The folder by the system's call, not by a variable that the user's settings can replace.
$env:PSModulePath = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\Modules'

# What a request may ask of each machine. The databases' lives beside many runs of the other
# and gets no events, and has a second disk for its data: blank, of a size that is not the
# caller's, a file that grows as the VM writes it. room is what the drive must have free for it.
$machines = @{
  'vtr-test' = @{ seconds = 3600; memory_mb = 4096; cores = 8; events = $true; data = 0; room = 0 }
  'vtr-databases' = @{ seconds = 43200; memory_mb = 4096; cores = 4; events = $false; data = 16GB; room = 32GB }
}
$mark = 'made by vtr hyperv-runner; deleted after each run'
$root = $PSScriptRoot
$config = Get-Content -LiteralPath (Join-Path $root 'config.json') -Raw | ConvertFrom-Json
$inbox = $config.inbox
$vm_name = $config.vm
if (@($machines.Keys) -cnotcontains $vm_name) { throw 'config.json names no machine of this script' }
$limits = $machines[$vm_name]
$work = Join-Path $root 'work'
$out_root = Join-Path $root 'out'
$image_bytes_max = 1GB
$console_bytes_max = 16MB
$disk_bytes_max = 512MB # of a disk that grow-disk grows
$actions = 'remove-adapter', 'add-adapter', 'restore-adapter', 'disconnect-adapter',
           'connect-adapter', 'tag-adapter', 'trunk-adapter', 'untag-adapter',
           'add-disk', 'add-read-only-disk', 'swap-disk', 'grow-disk', 'remove-disk',
           'add-dvd', 'remove-dvd', 'suspend', 'resume', 'reset',
           'stop-reading', 'read-again', 'close-console', 'open-console', 'screenshot'
# Of one picture, and how many a run may take.
$screen = @{ width = 1024; height = 768; bytes_max = 4MB; most = 8 }
$screens = 0 # taken
$off_seconds_max = 30 # that a VM may take to be off once it is turned off
$reading = $true # the console's pipe; false between stop-reading and read-again
$console_open = $true # false between close-console and open-console: no one is connected
$removed_address = $null # of the adapter removed last, for restore-adapter

function whole_number($value, $name, $least, $most) {
  if ($value -isnot [int] -and $value -isnot [long]) { throw "$name is not a whole number" }
  if ($value -lt $least -or $value -gt $most) { throw "$name is not in $least..$most" }
  return [int]$value
}

function read_request($path) {
  $file = Get-Item -LiteralPath $path
  if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'the request is a link' }
  if ($file.Length -gt 64KB) { throw 'the request is too long' }
  $raw = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
  $request = @{ id = ''; image = ''; seconds = 30; memory_mb = 512; cores = 1; network = $false
                console_closed = $false; until = @(); events = @() }
  foreach ($property in $raw.PSObject.Properties) {
    $value = $property.Value
    switch -CaseSensitive ($property.Name) {
      'id' {
        if ($value -isnot [string] -or $value -cnotmatch '\A[a-z0-9][a-z0-9-]{0,39}\z') { throw 'bad id' }
        $request.id = $value
      }
      'image' {
        if ($value -isnot [string] -or $value -cnotmatch '\A[A-Za-z0-9_-]{1,60}\.vhdx\z') { throw 'bad image name' }
        $request.image = $value
      }
      'seconds' { $request.seconds = whole_number $value 'seconds' 1 $limits.seconds }
      'memory_mb' {
        $request.memory_mb = whole_number $value 'memory_mb' 64 $limits.memory_mb
        if ($value % 2) { throw 'memory_mb is odd' }
      }
      'cores' { $request.cores = whole_number $value 'cores' 1 $limits.cores }
      'network' {
        if ($value -isnot [bool]) { throw 'network is not true or false' }
        $request.network = $value
      }
      'console_closed' {
        if ($value -isnot [bool]) { throw 'console_closed is not true or false' }
        $request.console_closed = $value
      }
      'until' {
        $request.until = @($value | ForEach-Object {
          if ($_ -isnot [string] -or $_.Length -lt 1 -or $_.Length -gt 200) { throw 'bad until' }
          $_
        })
      }
      'events' {
        if (@($value).Count -gt 50) { throw 'too many events' }
        $order = 0 # of events with one time: Sort-Object alone does not keep it
        $request.events = @($value | ForEach-Object {
          if ($actions -cnotcontains $_.do) { throw 'unknown event' }
          @{ at = (whole_number $_.at 'at' 0 $limits.seconds); order = ($order++); do = [string]$_.do }
        } | Sort-Object { $_.at }, { $_.order })
      }
      default { throw 'unknown field in the request' }
    }
  }
  if (-not $request.id -or -not $request.image) { throw 'id and image are needed' }
  if (-not $limits.events -and ($request.events.Count -or $request.console_closed)) { throw 'this machine has no events' }
  return $request
}

# A copy that nobody but an administrator can change: checked, then used.
function copy_image($from, $to) {
  if ((Get-Item -LiteralPath $from).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'the image is a link' }
  $source = [IO.File]::Open($from, 'Open', 'Read', 'Read')
  try {
    if ($source.Length -gt $image_bytes_max) { throw 'the image is too large' }
    $magic = New-Object byte[] 8
    if ($source.Read($magic, 0, 8) -ne 8 -or [Text.Encoding]::ASCII.GetString($magic) -cne 'vhdxfile') { throw 'the image is not a VHDX' }
    $source.Position = 0
    $target = [IO.File]::Open($to, 'CreateNew', 'Write', 'None')
    try { $source.CopyTo($target) } finally { $target.Dispose() }
  } finally { $source.Dispose() }
  # A differencing disk would name another file for the VM to read.
  $disk = Hyper-V\Get-VHD -Path $to
  if ($disk.VhdType -ne 'Fixed' -or $disk.ParentPath) { throw 'the image is not a fixed disk' }
}

# The VMs of this copy's name; another's is an error, and nothing is done to it.
function ours {
  foreach ($vm in @(Hyper-V\Get-VM | Where-Object { $_.Name -eq $vm_name })) {
    if ($vm.Notes -cne $mark) { throw "there is a VM named $vm_name that is not this script's" }
    $vm
  }
}

function remove_ours {
  foreach ($vm in @(ours)) {
    turn_off $vm
    Hyper-V\Remove-VM -VM $vm -Force
  }
  Get-ChildItem -LiteralPath $work -Force | Remove-Item -Recurse -Force
}

# Returns once the VM is off. One that is on its way there refuses to be turned off.
function turn_off($vm) {
  $said = 'nothing'
  $waited = [Diagnostics.Stopwatch]::StartNew()
  while ((Hyper-V\Get-VM -Id $vm.Id).State -ne 'Off') {
    if ($waited.Elapsed.TotalSeconds -ge $off_seconds_max) { throw "the VM does not turn off; Hyper-V said: $said" }
    try { Hyper-V\Stop-VM -VM $vm -TurnOff -Force } catch { $said = $_.Exception.Message }
    Start-Sleep -Milliseconds 200
  }
}

# Hyper-V's own picture of this VM's screen, scaled to $screen's size, as a file of the run:
# rows from the top, two bytes a pixel, the low byte first, 5 bits red, 6 green, 5 blue, and
# four bytes more, of which nothing says what they are. Hyper-V's cmdlets have no picture, so
# this asks its management interface, for the VM by its id.
function save_screen($vm) {
  if ($script:screens -ge $screen.most) { throw 'no more pictures in one run' }
  $space = 'root\virtualization\v2'
  $machine = @(Get-WmiObject -Namespace $space -Class Msvm_ComputerSystem -Filter "Name='$($vm.Id)'")
  if ($machine.Count -ne 1) { throw 'the VM is not there' }
  $settings = @($machine[0].GetRelated('Msvm_VirtualSystemSettingData', 'Msvm_SettingsDefineState',
      $null, $null, 'SettingData', 'ManagedElement', $false, $null))
  if ($settings.Count -ne 1) { throw 'the VM has no settings' }
  $service = Get-WmiObject -Namespace $space -Class Msvm_VirtualSystemManagementService
  $ask = $service.GetMethodParameters('GetVirtualSystemThumbnailImage')
  $ask.SetPropertyValue('TargetSystem', $settings[0].Path.Path)
  $ask.SetPropertyValue('WidthPixels', [uint16]$screen.width)
  $ask.SetPropertyValue('HeightPixels', [uint16]$screen.height)
  $answer = $service.InvokeMethod('GetVirtualSystemThumbnailImage', $ask, $null)
  if ($answer.ReturnValue -ne 0) { throw "Hyper-V gave no picture: $($answer.ReturnValue)" }
  if ($null -eq $answer.ImageData) { throw 'Hyper-V gave a picture without bytes' }
  $bytes = [byte[]]$answer.ImageData
  # Kept as they came: Hyper-V adds bytes that are no pixels, and hv_run.py tells them apart.
  if ($bytes.Length -lt 1 -or $bytes.Length -gt $screen.bytes_max) { throw "a picture of $($bytes.Length) bytes" }
  ++$script:screens
  $name = "screen-$($script:screens)-$($screen.width)x$($screen.height).rgb565"
  [IO.File]::WriteAllBytes((Join-Path $out $name), $bytes)
}

# The VM's console, not connected yet. Whoever serves the pipe may learn who this is, and not
# act as it: this process is elevated, and the pipe's name is anyone's to take.
function new_console {
  New-Object IO.Pipes.NamedPipeClientStream('.', $vm_name, [IO.Pipes.PipeDirection]::InOut, [IO.Pipes.PipeOptions]::Asynchronous, [Security.Principal.TokenImpersonationLevel]::Identification)
}

# A blank disk in the work folder, which goes with the VM.
function blank_disk($name, $bytes) {
  $path = Join-Path $work $name
  if (-not (Test-Path -LiteralPath $path)) { [void](Hyper-V\New-VHD -Path $path -SizeBytes $bytes -Fixed) }
  return $path
}

# The second disk of a machine that has one. It never takes the last room of the drive.
function add_data($vm) {
  $free = (Get-Volume -FilePath $work).SizeRemaining
  if ($free -lt $limits.room) { throw "the data disk needs $($limits.room / 1GB) GB free on the drive of $work" }
  $path = Join-Path $work 'data.vhdx'
  [void](Hyper-V\New-VHD -Path $path -SizeBytes $limits.data -Dynamic)
  Hyper-V\Add-VMHardDiskDrive -VM $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 1 -Path $path
}

function attach_disk($vm, $path) {
  Hyper-V\Add-VMHardDiskDrive -VM $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 5 -Path $path
}

# The disk that an event added; never the boot disk, which is at location 0.
function added_disk($vm) {
  $drive = Hyper-V\Get-VMHardDiskDrive -VM $vm -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 5
  if (-not $drive) { throw 'no disk was added' }
  return $drive
}

function do_event($vm, $what) {
  switch ($what) {
    'remove-adapter' {
      $adapter = Hyper-V\Get-VMNetworkAdapter -VM $vm
      $script:removed_address = $adapter.MacAddress
      $adapter | Hyper-V\Remove-VMNetworkAdapter
    }
    'add-adapter' { Hyper-V\Add-VMNetworkAdapter -VM $vm -SwitchName 'Default Switch' }
    'stop-reading' { $script:reading = $false }
    'read-again' { $script:reading = $true }
    'restore-adapter' {
      if (-not $script:removed_address) { throw 'no adapter was removed' }
      Hyper-V\Add-VMNetworkAdapter -VM $vm -SwitchName 'Default Switch' -StaticMacAddress $script:removed_address
    }
    'disconnect-adapter' { Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Disconnect-VMNetworkAdapter }
    'connect-adapter' { Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Connect-VMNetworkAdapter -SwitchName 'Default Switch' }
    'close-console' { $script:console_open = $false }
    'open-console' { $script:console_open = $true }
    'screenshot' { save_screen $vm }
    # The switch's port of this adapter: frames of VLAN 2 only, without their tag; or VLANs 1
    # to 100 with their tags beside untagged frames; or untagged frames only, as at first.
    'tag-adapter' { Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Set-VMNetworkAdapterVlan -Access -VlanId 2 }
    'trunk-adapter' { Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Set-VMNetworkAdapterVlan -Trunk -AllowedVlanIdList '1-100' -NativeVlanId 0 }
    'untag-adapter' { Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Set-VMNetworkAdapterVlan -Untagged }
    'add-disk' { attach_disk $vm (blank_disk 'extra.vhdx' 64MB) }
    'add-read-only-disk' {
      $path = blank_disk 'read-only.vhdx' 64MB
      Set-ItemProperty -LiteralPath $path -Name IsReadOnly -Value $true
      attach_disk $vm $path
    }
    'swap-disk' {
      $drive = added_disk $vm
      $other = blank_disk 'other.vhdx' 96MB
      if ($drive.Path -eq $other) { $other = blank_disk 'extra.vhdx' 64MB }
      Hyper-V\Set-VMHardDiskDrive -VMHardDiskDrive $drive -Path $other
    }
    'grow-disk' {
      $drive = added_disk $vm
      $bytes = (Hyper-V\Get-VHD -Path $drive.Path).Size + 64MB
      if ($bytes -gt $disk_bytes_max) { throw 'the disk is as large as it may be' }
      Hyper-V\Resize-VHD -Path $drive.Path -SizeBytes $bytes
    }
    'remove-disk' { Hyper-V\Remove-VMHardDiskDrive -VMName $vm_name -ControllerType SCSI -ControllerNumber 0 -ControllerLocation 5 }
    'add-dvd' { Hyper-V\Add-VMDvdDrive -VM $vm -ControllerNumber 0 -ControllerLocation 6 } # empty
    'remove-dvd' { Hyper-V\Remove-VMDvdDrive -VMName $vm_name -ControllerNumber 0 -ControllerLocation 6 }
    'suspend' { Hyper-V\Suspend-VM -VM $vm }
    'resume' { Hyper-V\Resume-VM -VM $vm }
    'reset' { Hyper-V\Restart-VM -VM $vm -Force }
  }
}

if ($CheckOnly) { read_request (Join-Path $inbox 'request.json') | ConvertTo-Json -Depth 4; exit 0 }
if ($Ready) {
  if (@(ours).Count) { throw "$vm_name exists: a run goes on, or one was cut off" }
  if (-not (Hyper-V\Get-VMSwitch -Name 'Default Switch')) { throw 'Hyper-V has no Default Switch' }
  exit 0
}
if ($Clear) { remove_ours; exit 0 }

$result = [ordered]@{ ok = $false; ended = ''; error = ''; seconds = 0; events = @() }
$out = $null
$pipe = $null
$log = $null
$began = Get-Date
try {
  $request = read_request (Join-Path $inbox 'request.json')
  $out = Join-Path $out_root $request.id
  if (Test-Path -LiteralPath $out) { $out = $null; throw 'this id was used before' }
  Get-ChildItem -LiteralPath $out_root -Directory | Sort-Object LastWriteTime -Descending |
    Select-Object -Skip 99 | Remove-Item -Recurse -Force
  [void](New-Item -ItemType Directory -Path $out)
  remove_ours

  $disk = Join-Path $work 'boot.vhdx'
  copy_image (Join-Path $inbox $request.image) $disk
  $vm = Hyper-V\New-VM -Name $vm_name -Generation 2 -MemoryStartupBytes ($request.memory_mb * 1MB) -NoVHD -Path $work
  # The mark first: whatever fails after it is still ours to delete.
  Hyper-V\Set-VM -VM $vm -Notes $mark -StaticMemory -ProcessorCount $request.cores -CheckpointType Disabled `
    -AutomaticStartAction Nothing -AutomaticStopAction TurnOff
  Hyper-V\Get-VMNetworkAdapter -VM $vm | Hyper-V\Remove-VMNetworkAdapter
  if ($request.network) { Hyper-V\Add-VMNetworkAdapter -VM $vm -SwitchName 'Default Switch' }
  Hyper-V\Add-VMHardDiskDrive -VM $vm -ControllerType SCSI -Path $disk
  Hyper-V\Set-VMFirmware -VM $vm -EnableSecureBoot Off -FirstBootDevice (Hyper-V\Get-VMHardDiskDrive -VM $vm)
  if ($limits.data) { add_data $vm }
  Hyper-V\Set-VMComPort -VM $vm -Number 1 -Path "\\.\pipe\$vm_name"

  $log = [IO.File]::Open((Join-Path $out 'console.txt'), 'CreateNew', 'Write', 'Read')
  Hyper-V\Start-VM -VM $vm
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $buffer = New-Object byte[] 4096
  $text = New-Object Text.StringBuilder
  $read = $null
  $console_open = -not $request.console_closed
  if ($console_open) {
    $pipe = new_console
    $pipe.Connect(10000)
    $read = $pipe.ReadAsync($buffer, 0, $buffer.Length)
  }
  $next = 0
  $written = 0
  $state_due = 0
  while (-not $result.ended) {
    $came = $false
    # The pipe breaks when the VM turns off, which is an end and no failure, or resets: then
    # the next boot's console is on a new connection.
    if ($console_open -and $reading -and $read) { try { $came = $read.Wait(50) } catch { $read = $null } }
    if (-not $console_open) {
      if ($pipe) { $pipe.Dispose() }
      $pipe = $null
      $read = $null
      Start-Sleep -Milliseconds 50
    } elseif (-not $reading -and $pipe) {
      Start-Sleep -Milliseconds 50 # the pipe stays connected, and fills
    } elseif ($came) {
      $count = $read.Result
      if ($count -eq 0) { $read = $null } else {
        if ($written -lt $console_bytes_max) { $log.Write($buffer, 0, $count); $log.Flush(); $written += $count }
        [void]$text.Append([Text.Encoding]::ASCII.GetString($buffer, 0, $count))
        $so_far = $text.ToString()
        foreach ($stop in $request.until) { if ($so_far.Contains($stop)) { $result.ended = "console said: $stop" } }
        if ($text.Length -gt 8192) { [void]$text.Remove(0, $text.Length - 4096) }
        try { $read = $pipe.ReadAsync($buffer, 0, $buffer.Length) } catch { $read = $null }
      }
    } elseif (-not $read) {
      Start-Sleep -Milliseconds 5 # a machine that was reset prints its first line within 50 ms
      if ($pipe) { $pipe.Dispose() }
      $pipe = new_console
      try {
        $pipe.Connect(50)
        $read = $pipe.ReadAsync($buffer, 0, $buffer.Length)
      } catch { $read = $null }
    }
    while ($next -lt $request.events.Count -and $clock.Elapsed.TotalSeconds -ge $request.events[$next].at) {
      $what = $request.events[$next].do
      $said = 'done'
      try { do_event $vm $what } catch { $said = $_.Exception.Message }
      $result.events += [ordered]@{ do = $what; at = [math]::Round($clock.Elapsed.TotalSeconds, 2); said = $said }
      ++$next
    }
    if ($clock.ElapsedMilliseconds -ge $state_due) {
      $state_due = $clock.ElapsedMilliseconds + 500
      # Not while its last words still come.
      if (-not $came -and (Hyper-V\Get-VM -Id $vm.Id).State -eq 'Off') { $result.ended = 'the VM turned off' }
    }
    if ($clock.Elapsed.TotalSeconds -ge $request.seconds) { $result.ended = 'time was up' }
  }
  $result.seconds = [math]::Round($clock.Elapsed.TotalSeconds, 1)
  $result.ok = $true
} catch {
  $result.error = "$($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))"
} finally {
  if ($pipe) { $pipe.Dispose() }
  if ($log) { $log.Dispose() }
  try { remove_ours } catch { $result.ok = $false; $result.error += " clean-up: $($_.Exception.Message)" }
  if ($out) {
    # What Hyper-V itself logged about this VM: a triple fault, a refused boot.
    foreach ($name in 'Microsoft-Windows-Hyper-V-Worker-Admin', 'Microsoft-Windows-Hyper-V-VMMS-Admin') {
      Get-WinEvent -FilterHashtable @{ LogName = $name; StartTime = $began } -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -like "*$vm_name*" } | Sort-Object TimeCreated |
        ForEach-Object { "$($_.TimeCreated.ToString('HH:mm:ss')) $($_.Id) $($_.Message)" } |
        Add-Content -LiteralPath (Join-Path $out 'hyperv-log.txt') -Encoding UTF8
    }
  } else {
    # No folder of its own: a refused request is reported beside them.
    $out = $out_root
  }
  # Written last and moved into place: its presence says that the run is over.
  $part = Join-Path $out 'result.part'
  $result | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $part -Encoding UTF8
  Move-Item -LiteralPath $part -Destination (Join-Path $out 'result.json') -Force
}
