// A server of the shop on Windows, for conformance.py in WSL, which 127.0.0.1 of Windows does not
// let in, and for the suite, whose load tool runs on Windows too (beside.py is the other half).
//
//   beside.exe serve PROCESSORS PROGRAM ARG...
//   beside.exe run PROCESSORS PROGRAM ARG...
//   beside.exe build PROCESSORS PROGRAM ARG...
//   beside.exe join PROCESSORS ...        joins connections, in Joiner.cs
//   beside.exe through PROCESSORS ...     the same
//   beside.exe way PROCESSORS ...         a test's question, in Switch.cs
//   beside.exe relay PROCESSORS ...       another one's, in RelayTry.cs
//
// PROCESSORS is a mask of those that the program may use; its priority is low, and it has no
// window. The end of our input ends us, and the job object ends the program and all that it
// started; a server is told to end first, and has 10 seconds. "run" and "build" run the program to
// its end and have its exit status; all that a build prints is an error's for our caller.
//
// For "serve", {http}, {clear} and {safe} in an argument become addresses of 127.0.0.1 with free
// ports. All connections come over standard input and output, in frames: a number for the
// connection (4 bytes), a letter, a length (4 bytes), and as many bytes.
using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.ComponentModel;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading.Channels;

var given = nint.Parse(args[1]);
Windows.HoldChildren(given);
if (args[0] == "join")
    return await Joiner.Run(args[2..]);
if (args[0] == "through")
    return await Joiner.Listen(args[2..]);
if (args[0] == "way")
    return Switch.Try(args[2..]);
if (args[0] == "relay")
    return await RelayTry.Run(args[2..]);
Process.GetCurrentProcess().PriorityClass = ProcessPriorityClass.BelowNormal; // inherited

string[] names = ["http", "clear", "safe"];
var ports = names.Select(_ => FreePort()).ToArray();
var start = new ProcessStartInfo(args[2])
{
    UseShellExecute = false,
    CreateNoWindow = true,
    RedirectStandardInput = true,
    RedirectStandardOutput = true,
    RedirectStandardError = true,
};
foreach (var argument in args[3..])
    start.ArgumentList.Add(names.Zip(ports).Aggregate(argument, (text, port) =>
        text.Replace($"{{{port.First}}}", $"127.0.0.1:{port.Second}")));
var certificate = Array.IndexOf(args, "--certificate");
using var key = args[0] == "serve" && certificate > 0 ? new KeyFile(args[certificate + 1]) : null;
using var server = Process.Start(start)!;
server.StandardInput.Close();
if (args[0] == "serve") // what carries the bytes does not wait for the server to compute
    Process.GetCurrentProcess().PriorityClass = ProcessPriorityClass.Normal;
var errors = Console.OpenStandardError();
var words = args[0] == "run" ? Console.OpenStandardOutput() : errors;
var printed = Task.WhenAll(server.StandardOutput.BaseStream.CopyToAsync(words),
    server.StandardError.BaseStream.CopyToAsync(errors));

using var input = Console.OpenStandardInput();
if (args[0] != "serve")
{
    var ended = server.WaitForExitAsync();
    if (await Task.WhenAny(ended, input.CopyToAsync(Stream.Null)) != ended)
        return 1;
    await printed;
    return server.ExitCode;
}
using var output = Console.OpenStandardOutput();
var lines = new ConcurrentDictionary<uint, Channel<byte[]>>();
_ = TellEnd();
_ = TellListening();

var head = new byte[9];
while (await input.ReadAtLeastAsync(head, head.Length, throwOnEndOfStream: false) == head.Length)
{
    var number = BinaryPrimitives.ReadUInt32LittleEndian(head);
    var body = new byte[BinaryPrimitives.ReadInt32LittleEndian(head.AsSpan(5))];
    await input.ReadExactlyAsync(body);
    switch ((char)head[4])
    {
        case 'T': // a connection to the port with this place in `names`
        case 'U': // the first datagram of a client, whose others are data
            var line = Channel.CreateUnbounded<byte[]>();
            lines[number] = line;
            _ = head[4] == 'T' ? Tcp(number, ports[body[0]], line) : Udp(number, body, line);
            break;
        case 'D' when lines.TryGetValue(number, out var known):
            known.Writer.TryWrite(body);
            break;
        case 'E' when lines.TryRemove(number, out var known):
            known.Writer.TryComplete();
            break;
        case 'C': // the cycles that the server computed: its time is known in steps of 15 ms only
            Send(number, 'C', BitConverter.GetBytes(Windows.Cycles(server)));
            break;
        case 'O': // how many of its threads may run outside of the processors that it was given
            server.Refresh();
            Send(number, 'O', BitConverter.GetBytes(Windows.ThreadsOutside(server, given)));
            break;
        case 'P': // the ports, in the order of `names`, and the server's number
            Send(number, 'P', MemoryMarshal.AsBytes<int>([.. ports, server.Id]));
            break;
        case 'W': // how many connections wait at the port with this place while nobody accepts them
            Send(number, 'W', BitConverter.GetBytes(await Waiting(ports[body[0]])));
            break;
        case 'K':
            Windows.Break(server);
            break;
    }
}
if (!server.HasExited)
{
    Windows.Break(server);
    if (!server.WaitForExit(10000))
        server.Kill();
    server.WaitForExit();
}
return 0;

void Send(uint number, char kind, ReadOnlySpan<byte> body)
{
    var frame = new byte[9 + body.Length];
    BinaryPrimitives.WriteUInt32LittleEndian(frame, number);
    frame[4] = (byte)kind;
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(5), body.Length);
    body.CopyTo(frame.AsSpan(9));
    lock (output)
    {
        output.Write(frame);
        output.Flush();
    }
}

async Task Tcp(uint number, int port, Channel<byte[]> asked)
{
    using var socket = new Socket(SocketType.Stream, ProtocolType.Tcp) { NoDelay = true };
    try
    {
        await socket.ConnectAsync(IPAddress.Loopback, port);
        var answers = Answers();
        await foreach (var piece in asked.Reader.ReadAllAsync())
            for (var sent = 0; sent < piece.Length;)
                sent += await socket.SendAsync(piece.AsMemory(sent));
        socket.Shutdown(SocketShutdown.Both); // the client has gone
        await answers;
    }
    catch (SocketException)
    {
    }
    lines.TryRemove(number, out _);
    Send(number, 'E', []);

    async Task Answers()
    {
        var piece = new byte[65536];
        try
        {
            while (await socket.ReceiveAsync(piece) is > 0 and var length)
                Send(number, 'D', piece.AsSpan(0, length));
        }
        catch (SocketException)
        {
        }
        asked.Writer.TryComplete();
    }
}

async Task Udp(uint number, byte[] first, Channel<byte[]> asked)
{
    using var socket = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
    socket.Connect(IPAddress.Loopback, ports[2]);
    await socket.SendAsync(first);
    _ = Answers();
    await foreach (var piece in asked.Reader.ReadAllAsync())
        await socket.SendAsync(piece);

    async Task Answers()
    {
        try
        {
            while (true)
                Send(number, 'D', (await socket.ReceiveAsync()).Buffer);
        }
        catch (Exception why) when (why is SocketException or ObjectDisposedException)
        {
        }
    }
}

// Of 1000. Those for which there is no room try again after a while, so a second tells them apart.
async Task<int> Waiting(int port)
{
    var clients = Enumerable.Range(0, 1000)
        .Select(_ => new Socket(SocketType.Stream, ProtocolType.Tcp)).ToArray();
    Windows.Hold(server, true);
    try
    {
        var there = clients.Select(one => one.ConnectAsync(IPAddress.Loopback, port)).ToArray();
        await Task.WhenAny(Task.WhenAll(there), Task.Delay(1000));
        return there.Count(one => one.IsCompletedSuccessfully);
    }
    finally
    {
        Windows.Hold(server, false);
        foreach (var client in clients)
            client.Dispose();
    }
}

async Task TellEnd()
{
    await server.WaitForExitAsync();
    await printed;
    Send(0, 'X', BitConverter.GetBytes(server.ExitCode));
}

// Once each port is there that the server was told: 1 when HTTP/3's is too, which not every server
// has.
async Task TellListening()
{
    foreach (var port in names.Zip(ports).Where(one => args.Contains($"{{{one.First}}}"))
        .Select(one => one.Second))
        while (true)
        {
            try
            {
                using var probe = new TcpClient();
                await probe.ConnectAsync(IPAddress.Loopback, port);
                break;
            }
            catch (SocketException)
            {
                await Task.Delay(50);
            }
        }
    for (var turn = 0; turn < 40; turn++)
    {
        try
        {
            using var probe = new UdpClient(new IPEndPoint(IPAddress.Loopback, ports[2]));
        }
        catch (SocketException)
        {
            Send(0, 'L', [1]);
            return;
        }
        await Task.Delay(50);
    }
    Send(0, 'L', [0]);
}

static int FreePort()
{
    while (true)
    {
        using var probe = new TcpListener(IPAddress.Loopback, 0);
        probe.Start();
        var port = ((IPEndPoint)probe.LocalEndpoint).Port;
        try
        {
            using var other = new UdpClient(new IPEndPoint(IPAddress.Loopback, port));
            return port;
        }
        catch (SocketException)
        {
        }
    }
}

static partial class Windows
{
    const uint KillOnJobClose = 0x2000, Affinity = 0x10, QueryLimited = 0x0800,
        SuspendResume = 2, CtrlBreak = 1;
    const int ExtendedLimits = 9;

    /// <summary>The job's one handle is ours, so Windows ends them however we end. A thread that
    /// asks for processors which the job does not have, as MsQuic's do, does not get them.</summary>
    public static void HoldChildren(nint given)
    {
        var job = CreateJobObjectW(0, null);
        var limits = new JobLimits { Flags = KillOnJobClose | Affinity, Processors = given };
        if (job == 0
            || !SetInformationJobObject(job, ExtendedLimits, limits, (uint)Marshal.SizeOf(limits))
            || !AssignProcessToJobObject(job, Process.GetCurrentProcess().Handle))
            throw new Win32Exception();
    }

    /// <summary>Ctrl+Break in the console of the server, which has one of its own that nobody
    /// sees.</summary>
    public static void Break(Process server)
    {
        FreeConsole();
        if (!AttachConsole((uint)server.Id) || !SetConsoleCtrlHandler(Ignore, true)
            || !GenerateConsoleCtrlEvent(CtrlBreak, 0))
            throw new Win32Exception();
    }

    public static ulong Cycles(Process server) =>
        QueryProcessCycleTime(server.Handle, out var cycles) ? cycles : throw new Win32Exception();

    /// <summary>Stops all threads of the server, or lets them go on.</summary>
    public static void Hold(Process server, bool hold)
    {
        server.Refresh();
        foreach (ProcessThread thread in server.Threads)
        {
            var handle = OpenThread(SuspendResume, false, (uint)thread.Id);
            if (handle == 0)
                continue; // it has ended
            _ = hold ? SuspendThread(handle) : ResumeThread(handle);
            CloseHandle(handle);
        }
    }

    public static int ThreadsOutside(Process server, nint given)
    {
        var outside = 0;
        foreach (ProcessThread thread in server.Threads)
        {
            var handle = OpenThread(QueryLimited, false, (uint)thread.Id);
            if (handle == 0)
                continue; // it has ended
            if (GetThreadGroupAffinity(handle, out var may)
                && (may.Group != 0 || (may.Mask & ~given) != 0))
                outside++;
            CloseHandle(handle);
        }
        return outside;
    }

    static readonly CtrlHandler Ignore = _ => true;

    delegate bool CtrlHandler(uint kind);

    [StructLayout(LayoutKind.Sequential)]
    struct GroupAffinity
    {
        public nint Mask;
        public ushort Group, Reserved1, Reserved2, Reserved3;
    }

    /// <summary>JOBOBJECT_EXTENDED_LIMIT_INFORMATION, of which two fields are used.</summary>
    [StructLayout(LayoutKind.Explicit, Size = 144)]
    struct JobLimits
    {
        [FieldOffset(16)] public uint Flags;
        [FieldOffset(48)] public nint Processors;
    }

    [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern nint CreateJobObjectW(nint attributes, string? name);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool SetInformationJobObject(nint job, int kind, in JobLimits limits, uint size);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool AssignProcessToJobObject(nint job, nint process);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool FreeConsole();
    [DllImport("kernel32", SetLastError = true)]
    static extern bool AttachConsole(uint process);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool SetConsoleCtrlHandler(CtrlHandler handler, bool add);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool GenerateConsoleCtrlEvent(uint kind, uint group);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool QueryProcessCycleTime(nint process, out ulong cycles);
    [DllImport("kernel32", SetLastError = true)]
    static extern nint OpenThread(uint access, bool inherit, uint thread);
    [DllImport("kernel32", SetLastError = true)]
    static extern uint SuspendThread(nint thread);
    [DllImport("kernel32", SetLastError = true)]
    static extern uint ResumeThread(nint thread);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool GetThreadGroupAffinity(nint thread, out GroupAffinity affinity);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool CloseHandle(nint handle);
}
