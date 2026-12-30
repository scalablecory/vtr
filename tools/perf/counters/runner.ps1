# Counts hardware events of one program, with Windows' own kernel tracing. The scheduled task
# \vtr\counters-runner runs it as the system itself, and one user may start that without a
# prompt. tools/hyperv/install.ps1 installs it beside the Hyper-V runners.
#
# It starts no program: tools/perf/uprof.py runs the workload, unelevated, while this records
# every thread switch with the processor's counters. The task gives it no words. The request is
# in\request.json; whatever is not listed in read_request is refused. The folder "in" is the
# only one where the user can put a file. The trace covers the whole machine, so it stays in a
# folder that only administrators can read, and is deleted after each run; only the counts of
# the program asked for come out.
[CmdletBinding()] # so that a word it does not know is refused, not dropped
param(
  [switch]$CheckOnly, # reads and checks the request, and does nothing else
  [switch]$Ready,     # for install.ps1: whether this copy could run here; changes nothing
  [switch]$Clear)     # for install.ps1: ends a recording that was left, and deletes its files

# As in tools/hyperv/runner.ps1: the system's modules only, and no command before this line.
$env:PSModulePath = "$([Environment]::SystemDirectory)\WindowsPowerShell\v1.0\Modules"
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$work = Join-Path $root 'work'
$out_root = Join-Path $root 'out'
$session = 'vtr-counters'
$trace_mb_max = 2048

# From here to read_request as in tools/hyperv/runner.ps1, which a test compares.
# Windows' own calls, made in memory: Add-Type would start a compiler.
$native = [AppDomain]::CurrentDomain.DefineDynamicAssembly((New-Object Reflection.AssemblyName 'vtr'), 'Run').DefineDynamicModule('vtr').DefineType('Native', 'Public')
foreach ($call in @(
    @('CreateFileW', [IntPtr], @([string], [uint32], [uint32], [IntPtr], [uint32], [uint32], [IntPtr])),
    @('GetFinalPathNameByHandleW', [uint32], @([IntPtr], [Text.StringBuilder], [uint32], [uint32])),
    @('GetFileInformationByHandle', [bool], @([IntPtr], [byte[]])))) {
  $native.DefinePInvokeMethod($call[0], 'kernel32.dll', 'Public, Static, PinvokeImpl', 'Standard', $call[1], $call[2], 'Winapi', 'Unicode').SetImplementationFlags('PreserveSig')
}
$native = $native.CreateType()

# One file by its whole name, as a stream, and that name without any link. A link in the last
# part is opened itself, not what it names. Nobody can write to the file until it is closed.
function open_file($path) {
  # GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT
  $handle = New-Object Microsoft.Win32.SafeHandles.SafeFileHandle ($native::CreateFileW($path, 2147483648L, 1, [IntPtr]::Zero, 3, 0x200000, [IntPtr]::Zero)), $true
  if ($handle.IsInvalid) { throw "$(Split-Path $path -Leaf) cannot be opened" }
  try {
    $about = New-Object byte[] 52 # BY_HANDLE_FILE_INFORMATION
    $name = New-Object Text.StringBuilder 1024
    $raw = $handle.DangerousGetHandle()
    if (-not $native::GetFileInformationByHandle($raw, $about)) { throw 'Windows says nothing of a file' }
    $length = $native::GetFinalPathNameByHandleW($raw, $name, 1024, 0)
    if ($length -eq 0 -or $length -ge 1024) { throw 'Windows says no name of a file' }
    @{ stream = New-Object IO.FileStream $handle, 'Read'; name = $name.ToString()
       attributes = [BitConverter]::ToUInt32($about, 0); links = [BitConverter]::ToUInt32($about, 40) }
  } catch { $handle.Dispose(); throw }
}

# A file that the user put into "in", as a stream. This process may read more than they may, so
# it is read by this one handle, once that is known to be a plain file, of one name, which lies
# there and nowhere else. This script's own name says where "there" is.
function open_put($name) {
  $own = open_file "$root\runner.ps1"
  $own.stream.Dispose()
  $file = open_file "$root\in\$name"
  try {
    if ($file.attributes -band 0x410) { throw "$name is a link or a folder" }
    if ($file.links -gt 1) { throw "$name has another name too" }
    if ($file.name -ne ($own.name -replace 'runner\.ps1\z', "in\$name")) { throw "$name does not lie in this runner's folder" }
    $file.stream
  } catch { $file.stream.Dispose(); throw }
}

function read_text($name) {
  $stream = open_put $name
  try {
    if ($stream.Length -gt 64KB) { throw "$name is too long" }
    (New-Object IO.StreamReader $stream).ReadToEnd()
  } finally { $stream.Dispose() }
}

function read_request {
  $text = read_text 'request.json'
  # The parser's own words have the text in them, and results are for more eyes than the file.
  try { $raw = $text | ConvertFrom-Json } catch { throw 'the request is not JSON' }
  if ($raw -isnot [Management.Automation.PSCustomObject]) { throw 'the request is not an object' }
  $request = @{ id = ''; program = ''; seconds = 0; counters = @(); check = $false }
  foreach ($property in $raw.PSObject.Properties) {
    $value = $property.Value
    switch -CaseSensitive ($property.Name) {
      'id' {
        if ($value -isnot [string] -or $value -cnotmatch '\A[a-z0-9][a-z0-9-]{0,39}\z') { throw 'bad id' }
        $request.id = $value
      }
      'program' {
        if ($value -isnot [string] -or $value -cnotmatch '\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,99}\.exe\z') { throw 'bad program name' }
        $request.program = $value
      }
      'seconds' {
        if ($value -isnot [int] -or $value -lt 1 -or $value -gt 600) { throw 'seconds is not in 1..600' }
        $request.seconds = $value
      }
      'counters' {
        $request.counters = @($value | ForEach-Object {
          if ($_ -isnot [string] -or $_ -cnotmatch '\A[A-Za-z0-9_]{1,60}\z') { throw 'bad counter name' }
          $_
        })
        if ($request.counters.Count -lt 1 -or $request.counters.Count -gt 6) { throw 'not 1 to 6 counters' }
      }
      'check' { # no recording: whether one could be made, told as the end of a run is
        if ($value -isnot [bool]) { throw 'check is not true or false' }
        $request.check = $value
      }
      default { throw 'unknown field in the request' }
    }
  }
  if ($request.check -and $request.id) { return $request }
  if (-not $request.id -or -not $request.program -or -not $request.seconds -or -not $request.counters) {
    throw 'id, program, seconds and counters are needed'
  }
  return $request
}

# Offsets are those of evntrace.h and evntcons.h for x64.
$source = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;

public sealed class VtrThread {
  public long Pid, Tid, Switches, Time; // Time in units of 100 ns
  public long[] Counts;
}

public static class VtrTrace {
  [DllImport("advapi32", CharSet = CharSet.Unicode)]
  static extern int StartTraceW(out ulong session, string name, IntPtr properties);
  [DllImport("advapi32", CharSet = CharSet.Unicode)]
  static extern int ControlTraceW(ulong session, string name, IntPtr properties, uint code);
  [DllImport("advapi32")]
  static extern int TraceSetInformation(ulong session, int what, byte[] data, int bytes);
  [DllImport("advapi32")]
  static extern int TraceQueryInformation(ulong session, int what, IntPtr data, int bytes, out int got);
  [DllImport("advapi32", SetLastError = true)]
  static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
  [DllImport("advapi32", CharSet = CharSet.Unicode, SetLastError = true)]
  static extern bool LookupPrivilegeValueW(string system, string name, out long id);
  [StructLayout(LayoutKind.Sequential, Pack = 4)]
  struct Privileges { public int Count; public long Id; public int Attributes; }
  [DllImport("advapi32", SetLastError = true)]
  static extern bool AdjustTokenPrivileges(IntPtr token, bool none, ref Privileges to, int bytes, IntPtr a, IntPtr b);
  [DllImport("kernel32")]
  static extern IntPtr GetCurrentProcess();
  [UnmanagedFunctionPointer(CallingConvention.Winapi)]
  delegate void Callback(IntPtr record);
  [DllImport("advapi32", SetLastError = true)]
  static extern ulong OpenTraceW(IntPtr logfile);
  [DllImport("advapi32")]
  static extern int ProcessTrace(ulong[] traces, int count, IntPtr from, IntPtr to);
  [DllImport("advapi32")]
  static extern int CloseTrace(ulong trace);

  static readonly Guid thread_events = new Guid("3d6fa8d1-fe05-11d0-9dda-00c04fd7ba7c");
  static readonly Guid image_events = new Guid("2cb15d1d-5fc1-11d2-abe1-00a0c911f518");
  const int properties_bytes = 120, name_bytes = 1024;

  static void Check(string what, int error) {
    if (error != 0) throw new Exception(what + ": " + new Win32Exception(error).Message + " (" + error + ")");
  }

  // The machine's counters by name.
  public static Dictionary<string, int> Sources() {
    const int bytes = 65536;
    IntPtr data = Marshal.AllocHGlobal(bytes);
    int got;
    Check("the list of counters", TraceQueryInformation(0, 7, data, bytes, out got));
    var found = new Dictionary<string, int>();
    for (int at = 0; got > 0;) {
      found[Marshal.PtrToStringUni(IntPtr.Add(data, at + 24))] = Marshal.ReadInt32(data, at + 4);
      int next = Marshal.ReadInt32(data, at);
      if (next == 0) break;
      at += next;
    }
    Marshal.FreeHGlobal(data);
    return found;
  }

  static IntPtr Properties(string file, int mb_max) {
    int bytes = properties_bytes + 2 * name_bytes;
    IntPtr p = Marshal.AllocHGlobal(bytes);
    for (int i = 0; i < bytes; i += 4) Marshal.WriteInt32(p, i, 0);
    Marshal.WriteInt32(p, 0, bytes);
    Marshal.WriteInt32(p, 40, 1);          // timestamps of QueryPerformanceCounter
    Marshal.WriteInt32(p, 44, 0x20000);    // WNODE_FLAG_TRACED_GUID
    Marshal.WriteInt32(p, 48, 1024);       // KB of a buffer
    Marshal.WriteInt32(p, 52, 64);         // buffers at least
    Marshal.WriteInt32(p, 56, 256);        // and at most
    Marshal.WriteInt32(p, 60, mb_max);
    Marshal.WriteInt32(p, 64, 0x02000001); // a system logger, to a sequential file
    Marshal.WriteInt32(p, 72, 7);          // processes, threads, images
    Marshal.WriteInt32(p, 112, properties_bytes + name_bytes);
    Marshal.WriteInt32(p, 116, properties_bytes);
    if (file != null) {
      if (2 * file.Length + 2 > name_bytes) throw new Exception("the trace's path is too long");
      Marshal.Copy((file + "\0").ToCharArray(), 0, IntPtr.Add(p, properties_bytes + name_bytes), file.Length + 1);
    }
    return p;
  }

  static byte[] Bytes(int[] values) {
    var bytes = new byte[4 * values.Length];
    Buffer.BlockCopy(values, 0, bytes, 0, bytes.Length);
    return bytes;
  }

  public static void Start(string name, string file, int mb_max, int[] sources) {
    IntPtr token;
    if (!OpenProcessToken(GetCurrentProcess(), 0x28, out token)) throw new Win32Exception();
    var privileges = new Privileges();
    privileges.Count = 1;
    privileges.Attributes = 2;
    if (!LookupPrivilegeValueW(null, "SeSystemProfilePrivilege", out privileges.Id)) throw new Win32Exception();
    AdjustTokenPrivileges(token, false, ref privileges, 0, IntPtr.Zero, IntPtr.Zero);
    Check("the privilege to profile", Marshal.GetLastWin32Error());

    ulong session;
    Check("start", StartTraceW(out session, name, Properties(file, mb_max)));
    try {
      Check("the counters", TraceSetInformation(session, 9, Bytes(sources), 4 * sources.Length));
      var thread_switch = new byte[24]; // a CLASSIC_EVENT_ID
      thread_events.ToByteArray().CopyTo(thread_switch, 0);
      thread_switch[16] = 36;
      Check("the event to count at", TraceSetInformation(session, 8, thread_switch, 24));
      // Processes, threads, images, thread switches.
      Check("the events", TraceSetInformation(session, 4, Bytes(new int[] {0x17, 0, 0, 0, 0, 0, 0, 0}), 32));
    } catch { Stop(name); throw; }
  }

  // How many events and buffers were lost, or -1 if there was no such session.
  public static int Stop(string name) {
    IntPtr p = Properties(null, 0);
    int error = ControlTraceW(0, name, p, 1);
    if (error == 4201) return -1; // ERROR_WMI_INSTANCE_NOT_FOUND
    Check("stop", error);
    return Marshal.ReadInt32(p, 88) + Marshal.ReadInt32(p, 96);
  }

  sealed class Last { public long Time, Next; public long[] Counts; }
  static Dictionary<int, Last> last;       // by processor
  static Dictionary<long, long> owner;     // a thread's process, as of now
  static Dictionary<string, VtrThread> threads;
  static string wanted;
  static int width;
  static Exception failed;
  public static Dictionary<long, string> Images; // of the processes that run the program
  public static long Breaks; // switches that do not follow from the one before them

  static void On(IntPtr r) {
    try { Take(r); } catch (Exception e) { if (failed == null) failed = e; }
  }

  static void Take(IntPtr r) {
    var kind = (Guid)Marshal.PtrToStructure(IntPtr.Add(r, 24), typeof(Guid));
    int op = Marshal.ReadByte(r, 45), bytes = (ushort)Marshal.ReadInt16(r, 86);
    IntPtr data = Marshal.ReadIntPtr(r, 96);
    if (kind == image_events && (op == 10 || op == 3) && bytes > 58) {
      string path = Marshal.PtrToStringUni(IntPtr.Add(data, 56), (bytes - 56) / 2).TrimEnd('\0');
      if (path.EndsWith("\\" + wanted, StringComparison.OrdinalIgnoreCase))
        Images[(uint)Marshal.ReadInt32(data, 16)] = path;
    } else if (kind == thread_events && (op == 1 || op == 3) && bytes >= 8) {
      owner[(uint)Marshal.ReadInt32(data, 4)] = (uint)Marshal.ReadInt32(data);
    } else if (kind == thread_events && op == 36 && bytes >= 8) {
      Switch(r, data);
    }
  }

  static void Switch(IntPtr r, IntPtr data) {
    long time = Marshal.ReadInt64(r, 16), to = (uint)Marshal.ReadInt32(data), from = (uint)Marshal.ReadInt32(data, 4);
    int processor = (ushort)Marshal.ReadInt16(r, 80), items = (ushort)Marshal.ReadInt16(r, 84);
    IntPtr item = Marshal.ReadIntPtr(r, 88);
    long[] counts = null;
    for (int i = 0; i < items; i++, item = IntPtr.Add(item, 16)) {
      if (Marshal.ReadInt16(item, 2) != 8 || (ushort)Marshal.ReadInt16(item, 6) != 8 * width) continue;
      counts = new long[width];
      Marshal.Copy(Marshal.ReadIntPtr(item, 8), counts, 0, width);
    }
    if (counts == null) { Breaks++; last.Remove(processor); return; }
    Last before;
    if (last.TryGetValue(processor, out before)) {
      bool follows = before.Next == from;
      for (int i = 0; i < width; i++) follows &= counts[i] >= before.Counts[i];
      long process;
      if (!follows) Breaks++;
      else if (from != 0 && owner.TryGetValue(from, out process)) {
        string key = process + "/" + from;
        VtrThread t;
        if (!threads.TryGetValue(key, out t))
          threads[key] = t = new VtrThread { Pid = process, Tid = from, Counts = new long[width] };
        t.Switches++;
        t.Time += time - before.Time;
        for (int i = 0; i < width; i++) t.Counts[i] += counts[i] - before.Counts[i];
      }
    }
    last[processor] = new Last { Time = time, Next = to, Counts = counts };
  }

  // The threads of every process that loaded a file named `program`.
  public static List<VtrThread> Read(string file, string program, int counters) {
    last = new Dictionary<int, Last>();
    owner = new Dictionary<long, long>();
    threads = new Dictionary<string, VtrThread>();
    Images = new Dictionary<long, string>();
    Breaks = 0;
    failed = null;
    wanted = program;
    width = counters;
    IntPtr logfile = Marshal.AllocHGlobal(448); // an EVENT_TRACE_LOGFILEW
    for (int i = 0; i < 448; i += 4) Marshal.WriteInt32(logfile, i, 0);
    Callback callback = On;
    Marshal.WriteIntPtr(logfile, 0, Marshal.StringToHGlobalUni(file));
    Marshal.WriteInt32(logfile, 28, 0x10000000); // PROCESS_TRACE_MODE_EVENT_RECORD
    Marshal.WriteIntPtr(logfile, 424, Marshal.GetFunctionPointerForDelegate(callback));
    ulong trace = OpenTraceW(logfile);
    if (trace == ulong.MaxValue) throw new Win32Exception();
    int error = ProcessTrace(new ulong[] {trace}, 1, IntPtr.Zero, IntPtr.Zero);
    CloseTrace(trace);
    GC.KeepAlive(callback);
    Check("reading the trace", error);
    if (failed != null) throw failed;
    var found = new List<VtrThread>();
    foreach (var t in threads.Values) if (Images.ContainsKey(t.Pid)) found.Add(t);
    return found;
  }
}
'@

# The compiler's files go where only an administrator can change them.
function load_tracer {
  $env:TEMP = $work
  $env:TMP = $work
  Add-Type -TypeDefinition $source
}

if ($CheckOnly) { read_request | ConvertTo-Json -Depth 4; exit 0 }
if ($Ready) { exit 0 } # what could be missing, the first run says
if ($Clear) {
  load_tracer
  [void][VtrTrace]::Stop($session)
  Get-ChildItem -LiteralPath $work -Force | Remove-Item -Recurse -Force
  exit 0
}

$result = [ordered]@{ ok = $false; ended = ''; error = ''; counters = @(); threads = @() }
$out = $null
$running = $false
$trace = Join-Path $work 'trace.etl'
try {
  $request = read_request
  $out = Join-Path $out_root $request.id
  if (Test-Path -LiteralPath $out) { $out = $null; throw 'this id was used before' }
  Get-ChildItem -LiteralPath $out_root -Directory | Sort-Object LastWriteTime -Descending |
    Select-Object -Skip 99 | Remove-Item -Recurse -Force
  [void](New-Item -ItemType Directory -Path $out)
  Get-ChildItem -LiteralPath $work -Force | Remove-Item -Recurse -Force

  load_tracer
  $known = [VtrTrace]::Sources()
  if ($request.check) { $result.ended = 'checked'; $result.ok = $true; return }
  $ids = [int[]]@($request.counters | ForEach-Object {
    if (-not $known.ContainsKey($_)) { throw "this machine has no counter $_" }
    $known[$_]
  })
  $result.counters = $request.counters

  [void][VtrTrace]::Stop($session) # one that a killed run left behind
  [VtrTrace]::Start($session, $trace, $trace_mb_max, $ids)
  $running = $true
  $clock = [Diagnostics.Stopwatch]::StartNew()
  'recording' | Set-Content -LiteralPath (Join-Path $out 'started') -Encoding ASCII
  $stop = "$root\in\$($request.id).stop"
  while (-not $result.ended) {
    if (Test-Path -LiteralPath $stop) { $result.ended = 'stopped' }
    elseif ($clock.Elapsed.TotalSeconds -ge $request.seconds) { $result.ended = 'time was up' }
    else { Start-Sleep -Milliseconds 50 }
  }
  $running = $false
  $lost = [VtrTrace]::Stop($session)
  if ($lost -ne 0) { throw "$lost events or buffers were lost" }
  # A trace that reaches its limit stops recording without a word.
  if ((Get-Item -LiteralPath $trace).Length -ge ($trace_mb_max - 1) * 1MB) { throw 'the trace is full: a shorter workload is needed' }
  $threads = [VtrTrace]::Read($trace, $request.program, $ids.Count)
  if ([VtrTrace]::Breaks) { throw "$([VtrTrace]::Breaks) thread switches do not follow from the one before" }
  $result.threads = @($threads | ForEach-Object {
    [ordered]@{ pid = $_.Pid; tid = $_.Tid; image = [VtrTrace]::Images[$_.Pid]
                switches = $_.Switches; seconds = $_.Time / 1e7; counts = $_.Counts }
  })
  $result.ok = $true
} catch {
  $result.error = "$($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))"
} finally {
  try {
    if ($running) { [void][VtrTrace]::Stop($session) }
    Get-ChildItem -LiteralPath $work -Force | Remove-Item -Recurse -Force
  } catch { $result.ok = $false; $result.error += " clean-up: $($_.Exception.Message)" }
  if (-not $out) { $out = $out_root } # a refused request has no folder of its own
  # Written last and moved into place: its presence says that the run is over.
  $part = Join-Path $out 'result.part'
  $result | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $part -Encoding UTF8
  Move-Item -LiteralPath $part -Destination (Join-Path $out 'result.json') -Force
}
