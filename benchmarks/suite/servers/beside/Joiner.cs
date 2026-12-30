// Joins a virtual machine on Hyper-V to databases on 127.0.0.1 of WSL (beside.py is its caller).
// The machine cannot reach them, and Windows lets nothing of the machine's in. So this program
// calls both.
//
//   beside.exe join PROCESSORS MACHINE:PORT KIND:COUNT:ADDRESS:PORT...
//   ... join 5 172.20.1.2:5900 p:100:127.0.0.1:5432 m:2:127.0.0.1:11211
//   beside.exe through PROCESSORS ADDRESS:PORT...     for a server on Windows (Listen, below)
//
// The first line of our input has two secrets of 32 bytes in hex digits, new for each start of the
// machine. The end of our input ends us. We print one line when COUNT connections of every kind
// have been parked once.
//
// What goes over one connection to the machine (the shop's image has the other side):
//   we       the first secret and the letter of the KIND: now it is parked
//   machine  the second secret, when its program wants a connection of this kind
//   we       'K' once the database is there; else we close
//   both     what the database and the program say, until one of them ends
using System.Buffers;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;

sealed class Joiner(IPEndPoint machine, byte[] ours, byte[] theirs)
{
    const int Connected = (int)'K';
    static readonly TimeSpan Patience = TimeSpan.FromSeconds(5);
    static readonly TimeSpan ShortestRest = TimeSpan.FromMilliseconds(100);
    static readonly TimeSpan LongestRest = TimeSpan.FromSeconds(1);

    int unparked;

    /// <summary>The exit status: 0 when our input ended, 2 when the words are wrong.</summary>
    public static async Task<int> Run(string[] words)
    {
        var secrets = new byte[64];
        // Never in a message, a wrong one neither.
        if (Convert.FromHexString(Console.In.ReadLine() ?? "", secrets, out _, out var digits)
                != OperationStatus.Done || digits != secrets.Length || words.Length < 2
            || !IPEndPoint.TryParse(words[0], out var machine) || !MayBeTheMachine(machine))
        {
            Console.Error.WriteLine("join: two secrets of 32 bytes, and a machine on this computer");
            return 2;
        }
        var joiner = new Joiner(machine, secrets[..32], secrets[32..]);
        foreach (var word in words[1..])
        {
            var parts = word.Split(':', 3);
            if (parts.Length != 3 || parts[0].Length != 1 || !char.IsAscii(parts[0][0])
                || !int.TryParse(parts[1], out var count) || count is < 1 or > 1000
                || !IPEndPoint.TryParse(parts[2], out var database)
                || !IPAddress.IsLoopback(database.Address))
            {
                Console.Error.WriteLine($"join: not KIND:COUNT:127.0.0.1:PORT: {word}");
                return 2;
            }
            joiner.unparked += count;
            for (var i = 0; i < count; i++)
                _ = joiner.KeepOneParked((byte)parts[0][0], database);
        }
        await Console.OpenStandardInput().CopyToAsync(Stream.Null);
        return 0;
    }

    /// <summary>Whether it is this computer, or a machine on Hyper-V's Default Switch.</summary>
    static bool MayBeTheMachine(IPEndPoint at)
    {
        var bytes = at.Address.GetAddressBytes();
        return IPAddress.IsLoopback(at.Address)
            || bytes.Length == 4 && bytes[0] == 172 && (bytes[1] & 0xf0) == 16;
    }

    /// <summary>Calls the machine again whenever the last connection was taken or lost.</summary>
    async Task KeepOneParked(byte kind, IPEndPoint database)
    {
        var rest = ShortestRest;
        var first = true;
        while (true)
        {
            var parked = NewSocket();
            if (await IsTaken(parked, kind, first))
            {
                rest = ShortestRest;
                first = false;
                _ = Join(parked, database, true);
                continue;
            }
            Reset(parked);
            await Task.Delay(rest);
            rest = rest * 2 < LongestRest ? rest * 2 : LongestRest;
        }

        async Task<bool> IsTaken(Socket socket, byte letter, bool tell)
        {
            try
            {
                using (var late = new CancellationTokenSource(Patience))
                {
                    await socket.ConnectAsync(machine, late.Token);
                    await SendAll(socket, (byte[])[.. ours, letter], late.Token);
                }
                if (tell && Interlocked.Decrement(ref unparked) == 0)
                    Console.WriteLine($"join: all are parked at {machine}");
                first = false;
                var word = new byte[theirs.Length];
                for (var got = 0; got < word.Length;)
                {
                    var more = await socket.ReceiveAsync(word.AsMemory(got));
                    if (more == 0)
                        return false;
                    got += more;
                }
                return CryptographicOperations.FixedTimeEquals(word, theirs);
            }
            catch (Exception why) when (why is SocketException or OperationCanceledException)
            {
                return false;
            }
        }
    }

    /// <summary>The same way for programs of this computer: listens on a port of 127.0.0.1 for each
    /// database and prints the ports in one line. So a server here can have the road that one in a
    /// machine has.</summary>
    public static async Task<int> Listen(string[] words)
    {
        var doors = new List<Socket>();
        foreach (var word in words)
        {
            if (!IPEndPoint.TryParse(word, out var database) || !IPAddress.IsLoopback(database.Address))
            {
                Console.Error.WriteLine($"through: not 127.0.0.1:PORT: {word}");
                return 2;
            }
            var door = NewSocket();
            door.Bind(new IPEndPoint(IPAddress.Loopback, 0));
            door.Listen(1024);
            doors.Add(door);
            _ = Serve(door, database);
        }
        Console.WriteLine(string.Join(' ', doors.Select(one => ((IPEndPoint)one.LocalEndPoint!).Port)));
        await Console.OpenStandardInput().CopyToAsync(Stream.Null);
        return 0;

        static async Task Serve(Socket door, IPEndPoint database)
        {
            while (true)
            {
                try
                {
                    var client = await door.AcceptAsync();
                    client.NoDelay = true;
                    _ = Join(client, database, false);
                }
                catch (SocketException) // it went before we took it, or there is no room now
                {
                    await Task.Delay(ShortestRest);
                }
            }
        }
    }

    /// <summary>Calls the database for one that waits for it. `tell`: who waits says nothing before
    /// our 'K'.</summary>
    static async Task Join(Socket taken, IPEndPoint at, bool tell)
    {
        var database = NewSocket();
        try
        {
            using var stop = new CancellationTokenSource(Patience);
            var here = new byte[65536];
            var first = taken.ReceiveAsync(here.AsMemory()).AsTask();
            var called = database.ConnectAsync(at, stop.Token).AsTask();
            // Nobody has to call for one that has gone, or that does not keep to the order.
            if (await Task.WhenAny(called, first) == first && (tell || await first == 0))
            {
                stop.Cancel();
                await called;
                throw new SocketException((int)SocketError.ConnectionAborted);
            }
            await called;
            if (tell)
                await SendAll(taken, (byte[])[Connected], stop.Token);
            await Task.WhenAll(Carry(taken, database, here, first),
                Carry(database, taken, new byte[65536], null));
            taken.Dispose();
            database.Dispose();
        }
        catch (Exception why) when (why is SocketException or OperationCanceledException
            or ObjectDisposedException)
        {
            Reset(taken);
            Reset(database);
        }

        // An end is passed on as one. A reset throws here, and both connections are reset: else the
        // other direction would wait for ever.
        async Task Carry(Socket from, Socket to, byte[] piece, Task<int>? begun)
        {
            try
            {
                while (true)
                {
                    var length = await (begun ?? from.ReceiveAsync(piece.AsMemory()).AsTask());
                    begun = null;
                    if (length == 0)
                        break;
                    await SendAll(to, piece.AsMemory(0, length), default);
                }
                to.Shutdown(SocketShutdown.Send);
            }
            catch
            {
                Reset(from);
                Reset(to);
                throw;
            }
        }
    }

    static async Task SendAll(Socket to, ReadOnlyMemory<byte> bytes, CancellationToken stop)
    {
        while (bytes.Length != 0)
            bytes = bytes[await to.SendAsync(bytes, stop)..];
    }

    /// <summary>One that notices within 10 seconds when the other side is no longer there: a
    /// machine that is turned off does not say so.</summary>
    static Socket NewSocket()
    {
        var made = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp)
        {
            NoDelay = true,
        };
        made.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.KeepAlive, true);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveTime, 5);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveInterval, 1);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveRetryCount, 4);
        return made;
    }

    /// <summary>Its port is free again at once: an end that waits would keep it for minutes.
    /// </summary>
    static void Reset(Socket socket)
    {
        try
        {
            socket.LingerState = new LingerOption(true, 0);
        }
        catch (Exception why) when (why is SocketException or ObjectDisposedException)
        {
        }
        socket.Dispose();
    }
}
