# Gives Windows the AMD events of zen3.wprp, the file beside this one, by name; or with -Remove
# takes them out again. Needs elevation once: they stay over a restart. -Check, which needs
# none, only compares what Windows keeps with the file.
#
# Microsoft documents the profile format for AMD and not the registry's, so wpr.exe writes the
# registry: it enters the events when a recording starts, which is cancelled at once. What
# this did is in register.txt beside it. To replace the events, remove them first.
param([switch]$Remove, [switch]$Check)
# As in runner.ps1: the system's modules only, and no command before this line.
$env:PSModulePath = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\Modules"
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Continue' # wpr.exe reports on its error stream
$wpr = Join-Path ([Environment]::SystemDirectory) 'wpr.exe'
$key = 'HKLM:\SYSTEM\CurrentControlSet\Control\WMI\ProfileSource'
$log = Join-Path $PSScriptRoot 'register.txt'
function say($text) { $text | Out-String -Width 300 | Add-Content -LiteralPath $log -Encoding UTF8 }

# Our events as the registry has them. A key of ours is one event below one processor.
function ours {
  if (Test-Path -LiteralPath $key) {
    Get-ChildItem -LiteralPath $key | Get-ChildItem | Where-Object { $_.PSChildName -clike 'AMD_*' }
  }
}

# How many events differ. Windows cuts a code that is too long without a word.
function check_kept {
  $kept = @{}
  foreach ($event in ours) { $kept[$event.PSChildName] = '{0:x}:{1:x}' -f $event.GetValue('Event'), $event.GetValue('Unit') }
  $wrong = 0
  $asked = ([xml](Get-Content -LiteralPath (Join-Path $PSScriptRoot 'zen3.wprp') -Raw)).GetElementsByTagName('ProfileSource')
  foreach ($event in $asked) {
    $want = '{0:x}:{1:x}' -f [Convert]::ToInt32($event.Event, 16), [Convert]::ToInt32($event.Unit, 16)
    if ($kept[$event.Name] -ne $want) { ++$wrong; say "WRONG $($event.Name): asked $want, kept '$($kept[$event.Name])'" }
    $kept.Remove($event.Name)
  }
  foreach ($name in $kept.Keys) { ++$wrong; say "WRONG ${name}: not in zen3.wprp" }
  say "$($asked.Count) events asked, $wrong wrong"
  return $wrong
}

Set-Content -LiteralPath $log -Value (Get-Date) -Encoding UTF8
if ($Check) { exit (check_kept) }
if ($Remove) {
  foreach ($event in @(ours)) { say "removed $($event.Name)"; Remove-Item -LiteralPath $event.PSPath -Recurse }
  exit @(ours).Count
}
$status = (& $wpr -status 2>&1 | Out-String)
if ($status -notmatch 'not recording') { say "a recording is running, so nothing was done: $status"; exit 1 }
& $wpr -start (Join-Path $PSScriptRoot 'zen3.wprp') -filemode 2>&1 | ForEach-Object { say $_ }
$started = $LASTEXITCODE
say "wpr -start: $started"
if ($started -ne 0) { exit 1 }
& $wpr -cancel 2>&1 | ForEach-Object { say $_ }
& $wpr -resetprofint 2>&1 | ForEach-Object { say $_ }
exit (check_kept)
