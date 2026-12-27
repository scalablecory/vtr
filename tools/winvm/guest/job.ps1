# The steps of the experiment inside the virtual machine (tools/winvm/README.md). Never run it on
# a computer that matters: it installs drivers and certificates. It refuses to run elsewhere.
#
# The stick's job.json has a list of steps: {"steps": [{"do": "play", ...}, ...]}. Each is one of
# the functions Do-<name> below, which takes the step and writes files into the stick's `out`.
param([Parameter(Mandatory)][string]$Stick)
$ErrorActionPreference = 'Stop'
if ($env:COMPUTERNAME -ne 'VTR-TEST') { throw 'this is not the test machine' }
$computer = Get-CimInstance Win32_ComputerSystem
if ($computer.Manufacturer -ne 'QEMU') { throw 'this is not a machine of QEMU' }

$out = "$Stick\out"
$work = 'C:\vtr\work'
$subject = 'CN=vtr test machine'

# Runs a program. Its words go to a file of the results. Returns its exit status.
function Run($log, $program, [string[]]$arguments) {
  # Not 2>&1 in this shell: under 'Stop' the first line of an error would end the script.
  $line = ($arguments | ForEach-Object { if ($_ -match ' ') { "`"$_`"" } else { $_ } }) -join ' '
  $ran = Start-Process $program $line -Wait -PassThru -NoNewWindow `
    -WorkingDirectory (Get-Location -PSProvider FileSystem).ProviderPath `
    -RedirectStandardOutput "$env:TEMP\vtr-out.txt" -RedirectStandardError "$env:TEMP\vtr-err.txt"
  Add-Content "$out\$log" "> $(Split-Path $program -Leaf) $line`n= $($ran.ExitCode)"
  Get-Content "$env:TEMP\vtr-out.txt", "$env:TEMP\vtr-err.txt" | Add-Content "$out\$log"
  $ran.ExitCode
}
function Must($log, $program, [string[]]$arguments) {
  $status = Run $log $program $arguments
  if ($status -ne 0) { throw "$(Split-Path $program -Leaf): status $status, see $log" }
}

# --- The volume of the default output, by interfaces that Microsoft documents (Core Audio).
$core_audio = @'
using System;
using System.Runtime.InteropServices;
namespace Vtr {
  [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class Enumerator {}
  [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"),
   InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IDevices {
    void EnumAudioEndpoints(int flow, int state, out IntPtr all);
    void GetDefaultAudioEndpoint(int flow, int role, out IDevice device);
  }
  [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"),
   InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IDevice {
    void Activate(ref Guid id, int context, IntPtr parameters,
                  [MarshalAs(UnmanagedType.IUnknown)] out object made);
    void OpenPropertyStore(int access, out IntPtr store);
    void GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
  }
  [ComImport, Guid("5CDF2C82-841E-4546-9722-0CF74078229A"),
   InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IVolume {
    void RegisterControlChangeNotify(IntPtr notify);
    void UnregisterControlChangeNotify(IntPtr notify);
    void GetChannelCount(out uint count);
    void SetMasterVolumeLevel(float db, ref Guid context);
    void SetMasterVolumeLevelScalar(float level, ref Guid context);
    void GetMasterVolumeLevel(out float db);
    void GetMasterVolumeLevelScalar(out float level);
    void SetChannelVolumeLevel(uint channel, float db, ref Guid context);
    void SetChannelVolumeLevelScalar(uint channel, float level, ref Guid context);
    void GetChannelVolumeLevel(uint channel, out float db);
    void GetChannelVolumeLevelScalar(uint channel, out float level);
    void SetMute([MarshalAs(UnmanagedType.Bool)] bool mute, ref Guid context);
    void GetMute([MarshalAs(UnmanagedType.Bool)] out bool mute);
    void GetVolumeStepInfo(out uint step, out uint steps);
    void VolumeStepUp(ref Guid context);
    void VolumeStepDown(ref Guid context);
    void QueryHardwareSupport(out uint mask);
  }
  public static class Output {
    static IDevice Default() {
      IDevice device;
      ((IDevices)new Enumerator()).GetDefaultAudioEndpoint(0, 0, out device);
      return device;
    }
    public static string Id() { string id; Default().GetId(out id); return id; }
    // The volume in decibels, who does it (bit 0: the card), and the channels. It is only read
    // if `level` is below 0.
    public static string Volume(double level) {
      object made;
      Guid id = typeof(IVolume).GUID, none = Guid.Empty;
      Default().Activate(ref id, 23, IntPtr.Zero, out made);
      IVolume volume = (IVolume)made;
      if (level >= 0) {
        volume.SetMute(false, ref none);
        volume.SetMasterVolumeLevelScalar((float)level, ref none);
      }
      float db; uint mask, channels;
      volume.GetMasterVolumeLevel(out db);
      volume.QueryHardwareSupport(out mask);
      volume.GetChannelCount(out channels);
      return String.Format(System.Globalization.CultureInfo.InvariantCulture,
                           "level {0} db {1} by-card {2} channels {3}", level, db, mask & 1,
                           channels);
    }
  }
}
'@

# --- What a removal must bring back.
$keys = @{
  'outputs' = 'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'
  'audio' = 'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Audio'
  'objects' = 'HKLM\SOFTWARE\Classes\AudioEngine'
  'class-objects' = 'HKLM\SYSTEM\CurrentControlSet\Control\Class\{5989fce8-9cd0-467d-8a6a-5419e31529d4}'
  'class-extensions' = 'HKLM\SYSTEM\CurrentControlSet\Control\Class\{e2f84ce7-8efa-411c-aa69-97454ca4cb57}'
  'class-media' = 'HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e96c-e325-11ce-bfc1-08002be10318}'
  'components' = 'HKLM\SYSTEM\CurrentControlSet\Enum\SWC'
  'interfaces' = 'HKLM\SYSTEM\CurrentControlSet\Control\DeviceClasses\{6994ad04-93ef-11d0-a3cc-00a0c9223196}'
  'roots' = 'HKLM\SOFTWARE\Microsoft\SystemCertificates\ROOT\Certificates'
  'publishers' = 'HKLM\SOFTWARE\Microsoft\SystemCertificates\TrustedPublisher\Certificates'
}
function Do-state($step) {
  foreach ($name in $keys.Keys) {
    $file = "$out\state-$name.reg"
    if (Test-Path "Registry::$($keys[$name])") {
      Must 'state-log.txt' "$env:WINDIR\System32\reg.exe" @('export', $keys[$name], $file, '/y')
    } else {
      Set-Content $file 'no such key'
    }
  }
  foreach ($id in '5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A01', '5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A02',
      '3F1C7A52-9F0E-4B63-8A51-6D0C217E94B8') {
    Add-Content "$out\state-classes.txt" `
      "$id $(Test-Path "Registry::HKEY_CLASSES_ROOT\CLSID\{$id}")"
  }
  Get-ChildItem "$env:WINDIR\System32\DriverStore\FileRepository" -Name | Sort-Object |
    Set-Content "$out\state-store.txt"
  Get-ChildItem "$env:WINDIR\INF" -Filter 'oem*.inf' -Name | Sort-Object |
    Set-Content "$out\state-oem.txt"
  Get-ChildItem "$env:WINDIR\System32\CatRoot\{F750E6C3-38EE-11D1-85E5-00C04FC295EE}" -Name `
    -Filter 'oem*' | Sort-Object | Set-Content "$out\state-catalogues.txt"
  Get-PnpDevice -Class MEDIA, AudioEndpoint, AudioProcessingObject, SoftwareComponent `
    -ErrorAction SilentlyContinue | Sort-Object InstanceId |
    ForEach-Object { "$($_.Class) $($_.Status) $($_.InstanceId) $($_.FriendlyName)" } |
    Set-Content "$out\state-devices.txt"
}

# The card as an extension INF must name it: its hardware identifiers and its interfaces.
function Do-card($step) {
  $found = foreach ($card in Get-PnpDevice -Class MEDIA -PresentOnly) {
    $ids = (Get-PnpDeviceProperty -InstanceId $card.InstanceId `
      -KeyName DEVPKEY_Device_HardwareIds).Data
    $key = "Registry::$($keys['interfaces'])\##?#$($card.InstanceId.Replace('\', '#'))" +
      '#{6994ad04-93ef-11d0-a3cc-00a0c9223196}'
    $names = @()
    if (Test-Path -LiteralPath $key) {
      $names = @(Get-ChildItem -LiteralPath $key | ForEach-Object { $_.PSChildName } |
        Where-Object { $_.Length -gt 1 -and $_[0] -eq '#' } | ForEach-Object { $_.Substring(1) })
    }
    @{ hardware = @($ids); interfaces = $names }
  }
  ConvertTo-Json -Depth 4 @($found) | Set-Content -Encoding UTF8 "$out\card.json"
}

function Do-play($step) {
  Add-Type $core_audio
  Add-Content "$out\volume.txt" ([Vtr.Output]::Volume($step.level))
  Add-Content "$out\volume.txt" "output $([Vtr.Output]::Id())"
  Start-Sleep 2
  # The volume of this program alone, as in Windows' mixer: 1 is all of it.
  if ($step.program) {
    $mixer = Add-Type -Namespace Vtr -Name Mixer -PassThru -MemberDefinition `
      '[DllImport("winmm.dll")] public static extern uint waveOutSetVolume(IntPtr o, uint both);'
    $one = [uint32]([math]::Round(65535 * $step.program))
    $said = $mixer::waveOutSetVolume([IntPtr]::Zero, $one * 65536 + $one)
    Add-Content "$out\volume.txt" "program $($step.program): $said"
  }
  foreach ($tone in $step.tones) {
    $player = New-Object System.Media.SoundPlayer "$Stick\tones\$tone"
    $player.Load()
    $player.PlaySync()
    Start-Sleep 1
  }
  # Windows keeps it for the next program of this name.
  if ($step.program) { $mixer::waveOutSetVolume([IntPtr]::Zero, 4294967295) | Out-Null }
}

# --- Signing, with a certificate that is made here and never leaves the machine.
function Certificate {
  $made = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $subject }
  if ($made) { return $made[0] }
  $made = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
    -CertStoreLocation Cert:\LocalMachine\My -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256
  Export-Certificate -Cert $made -FilePath "$env:TEMP\vtr.cer" | Out-Null
  # Not Import-Certificate: a new Windows has no store TrustedPublisher yet, for which that says
  # "Access is denied". certutil makes the store.
  foreach ($store in 'Root', 'TrustedPublisher') {
    Must 'install.txt' "$env:WINDIR\System32\certutil.exe" `
      @('-f', '-addstore', $store, "$env:TEMP\vtr.cer")
  }
  $made
}
function Do-forget_certificate($step) {
  foreach ($store in 'My', 'Root', 'TrustedPublisher') {
    Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object { $_.Subject -eq $subject } |
      Remove-Item
  }
}

# --- Removal, which was written before the installation. By the names that Windows gave.
function Published($original) {
  Get-WindowsDriver -Online |
    Where-Object { (Split-Path $_.OriginalFileName -Leaf) -eq $original } |
    ForEach-Object { $_.Driver }
}
function Do-remove($step) {
  # The extension first: it is what asks for the component.
  foreach ($inf in "$($step.effect)_ext.inf", "$($step.effect).inf") {
    foreach ($oem in Published $inf) {
      # 3010: done, and complete after a restart, which follows each job.
      $status = Run 'remove.txt' "$env:WINDIR\System32\pnputil.exe" `
        @('/delete-driver', $oem, '/uninstall', '/force')
      if ($status -notin 0, 3010) { throw "pnputil: status $status, see remove.txt" }
    }
  }
  # Windows leaves what the extension wrote into the keys of the card, and with it the output
  # does not get Windows' own effects back. Only what is ours goes.
  $id = $step.id
  if ($id) {
    $fx = '{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D}'
    $modes = '{D3993A3F-99C2-4402-B5EC-A92A0367664B}'
    foreach ($card in Get-PnpDevice -Class MEDIA -PresentOnly) {
      $key = "Registry::$($keys['interfaces'])\##?#$($card.InstanceId.Replace('\', '#'))" +
        '#{6994ad04-93ef-11d0-a3cc-00a0c9223196}'
      if (-not (Test-Path -LiteralPath $key)) { continue }
      $cleaned = $false
      foreach ($part in Get-ChildItem -LiteralPath $key) {
        $place = "$($part.PSPath)\Device Parameters\FX\0"
        if (-not (Test-Path -LiteralPath $place)) { continue }
        $list = @((Get-Item -LiteralPath $place).GetValue("$fx,15"))
        if ($list -notcontains $id) { continue }
        $cleaned = $true
        Remove-Item -LiteralPath "$place\$id" -Recurse -Force -ErrorAction SilentlyContinue
        $others = @($list | Where-Object { $_ -and $_ -ne $id })
        if ($others) {
          Set-ItemProperty -LiteralPath $place -Name "$fx,15" -Value ([string[]]$others)
          continue
        }
        Remove-ItemProperty -LiteralPath $place -Name "$fx,15"
        # The card had no effects of its own if nothing but our other two lines is left.
        $names = @((Get-Item -LiteralPath $place).GetValueNames() |
          Where-Object { $_ -notin "$fx,0", "$modes,7" })
        if (-not $names -and -not (Get-ChildItem -LiteralPath $place)) {
          Remove-Item -LiteralPath "$($part.PSPath)\Device Parameters\FX" -Recurse -Force
        }
      }
      if ($cleaned) { # so that Windows makes the output from the clean keys
        Add-Content "$out\remove.txt" 'cleaned the keys of the card'
        $status = Run 'remove.txt' "$env:WINDIR\System32\pnputil.exe" `
          @('/restart-device', "`"$($card.InstanceId)`"")
        if ($status -notin 0, 3010) { throw "pnputil: status $status, see remove.txt" }
      }
    }
  }
  # Deleting the package leaves the component as a device that is not there.
  Get-PnpDevice -ErrorAction SilentlyContinue |
    Where-Object { $_.InstanceId -like "*#VTR_$($step.effect)&*" } | ForEach-Object {
      $status = Run 'remove.txt' "$env:WINDIR\System32\pnputil.exe" `
        @('/remove-device', "`"$($_.InstanceId)`"")
      if ($status -notin 0, 3010) { throw "pnputil: status $status, see remove.txt" }
    }
}
function Do-install($step) {
  $folder = "$work\$($step.effect)"
  if (Test-Path $folder) { Remove-Item -Recurse -Force $folder }
  Copy-Item -Recurse "$Stick\packages\$($step.effect)" $folder
  Push-Location $folder
  try {
    $thumb = (Certificate).Thumbprint
    $sign = @('sign', '/sm', '/s', 'My', '/sha1', $thumb, '/fd', 'SHA256')
    foreach ($dll in Get-ChildItem *.dll) {
      if ($step.outside) { # without a signature, and not in the catalogue
        New-Item -ItemType Directory -Force "$env:ProgramFiles\vtr-test" | Out-Null
        Move-Item -Force $dll "$env:ProgramFiles\vtr-test"
      } else {
        Must 'install.txt' "$Stick\kit\signtool.exe" ($sign + $dll.Name)
      }
    }
    foreach ($cdf in Get-ChildItem *.cdf) {
      Must 'install.txt' "$Stick\kit\makecat.exe" @('-r', '-v', $cdf.Name)
      Must 'install.txt' "$Stick\kit\signtool.exe" ($sign + "$($cdf.BaseName).cat")
    }
    foreach ($inf in "$($step.effect).inf", "$($step.effect)_ext.inf") {
      $status = Run 'install.txt' "$env:WINDIR\System32\pnputil.exe" `
        @('/add-driver', $inf, '/install')
      # 259: added, and no device has asked for it yet, as for a component.
      Add-Content "$out\installed.txt" "$inf $status"
    }
  } finally { Pop-Location }
}

function Do-test_mode($step) {
  Must 'test-mode.txt' "$env:WINDIR\System32\bcdedit.exe" @('/set', 'testsigning', 'on')
}
function Do-unprotected($step) {
  $key = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Audio'
  Set-ItemProperty $key DisableProtectedAudioDG 1 -Type DWord
}

# What Windows says of it: Secure Boot, the audio engine's log, code integrity, the effects.
function Do-report($step) {
  Add-Content "$out\report.txt" "secure-boot $(Confirm-SecureBootUEFI)"
  Add-Content "$out\report.txt" "build $([Environment]::OSVersion.Version)"
  Run 'bcd.txt' "$env:WINDIR\System32\bcdedit.exe" @('/enum') | Out-Null
  foreach ($log in 'Microsoft-Windows-CodeIntegrity/Operational', 'Microsoft-Windows-Audio/Operational',
      'Microsoft-Windows-Audio/PlaybackManager', 'Microsoft-Windows-DeviceSetupManager/Admin',
      'Application', 'System') {
    $file = 'events-' + ($log -replace '[^A-Za-z]', '') + '.txt'
    Get-WinEvent -FilterHashtable @{ LogName = $log; StartTime = (Get-Date).AddMinutes(-10) } `
      -MaxEvents 200 -ErrorAction SilentlyContinue |
      ForEach-Object { "$($_.TimeCreated.ToString('o')) $($_.Id) $($_.Message -replace '\s+', ' ')" } |
      Set-Content "$out\$file"
  }
  Copy-Item "$env:WINDIR\INF\setupapi.dev.log" "$out\setupapi.txt" -ErrorAction SilentlyContinue
  foreach ($dll in 'quieter', 'vendor', 'contour') {
    Run 'modules.txt' "$env:WINDIR\System32\tasklist.exe" @('/m', "${dll}_effect*") | Out-Null
  }
}

# A program of the user, without administrator rights, as a listener would start it.
function Do-as_user($step) {
  New-Item -ItemType Directory -Force C:\vtr\user | Out-Null
  Copy-Item "$Stick\kit\contour.exe" C:\vtr\user
  # The rights that it has, and whether it got what Do-plant put into the user's environment.
  $lines = @('@echo off', 'whoami /groups | findstr S-1-16- > C:\vtr\user\said.txt',
    'set COR_PROFILER >> C:\vtr\user\said.txt 2>nul')
  foreach ($words in $step.commands) {
    if ($words -notmatch '^[a-z0-9. -]+$') { throw "not a command: $words" }
    $lines += "C:\vtr\user\contour.exe $words >> C:\vtr\user\said.txt 2>&1",
      '(echo = %errorlevel%)>> C:\vtr\user\said.txt'
  }
  Set-Content C:\vtr\user\run.cmd ($lines + 'echo end >> C:\vtr\user\said.txt')
  Remove-Item C:\vtr\user\said.txt -ErrorAction SilentlyContinue
  icacls.exe C:\vtr\user /grant '*S-1-5-32-545:(OI)(CI)M' | Out-Null
  $run = New-ScheduledTaskAction -Execute cmd.exe -Argument '/c C:\vtr\user\run.cmd'
  $who = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
  Register-ScheduledTask -TaskName 'vtr user' -Action $run -Principal $who -Force | Out-Null
  Start-ScheduledTask 'vtr user'
  if ($step.asks) { # Windows asks for an administrator's permission, and the host answers
    Start-Sleep 8
    Say $step.asks
  }
  $said = ''
  for ($i = 0; $i -lt 150 -and $said -notmatch '(?m)^end'; $i++) {
    Start-Sleep 1
    # In quotes: without a file yet it is nothing, and "nothing -notmatch" is false.
    $said = "$(Get-Content C:\vtr\user\said.txt -Raw -ErrorAction SilentlyContinue)"
  }
  Add-Content "$out\as-user.txt" $said
  Unregister-ScheduledTask 'vtr user' -Confirm:$false
}

# Turns knobs, as a listener, while a tone plays over and over.
function Do-turn($step) {
  $player = New-Object System.Media.SoundPlayer "$Stick\tones\$($step.tone)"
  $player.Load()
  $player.PlayLooping()
  Start-Sleep 4
  Do-as_user $step
  Start-Sleep 5
  $player.Stop()
}

function Do-wait($step) { Start-Sleep $step.seconds }

# A script of whoever asks (`winvm.py ask`), with all of the above. What it says is the answer.
function Do-ask($step) {
  . "$Stick\ask\$($step.script)" *>&1 | Out-String -Stream -Width 200 |
    Out-File -Encoding UTF8 "$out\answer.txt"
}

# The page of the default output, where Windows offers the effects to choose from. The host
# takes a picture each half minute, and presses keys to go on in the page.
function Do-settings($step) {
  Start-Process 'ms-settings:sound-defaultoutputproperties'
  Start-Sleep 160
}

. "$Stick\guest\installer.ps1"

# On a busy host the user is there before the sound card's driver. A job without a card goes on
# after two minutes.
function Wait-output {
  Add-Type $core_audio
  for ($i = 0; $i -lt 120; $i++) {
    try { return "an output after $i s: $([Vtr.Output]::Id())" } catch { Start-Sleep 1 }
  }
  'no output in 120 s'
}

$job = Get-Content "$Stick\job.json" -Raw | ConvertFrom-Json
Set-Content "$out\ready.txt" (Wait-output)
foreach ($step in $job.steps) {
  Add-Content "$out\steps.txt" "$($step.do)"
  & "Do-$($step.do)" $step
}
