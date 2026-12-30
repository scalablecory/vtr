// Joins a virtual machine on Hyper-V to databases on 127.0.0.1 of WSL (beside.py is its caller).
// The machine cannot reach them, and Windows lets nothing of the machine's in. So this program
// calls both.
//
//   beside.exe join PROCESSORS MACHINE:PORT[-LAST] KIND:COUNT:ADDRESS:PORT...
//   ... join 5 172.20.1.2:49152-49153 p:50:127.0.0.1:5432 m:2:127.0.0.1:11211
//   beside.exe through PROCESSORS ADDRESS:PORT...     for a server on Windows (Listen, below)
//
// With "/each-way" behind PORT, ../../each_way.py listens there, and gets two connections for each
// one: a connection for both ways can stand still for good on its way into WSL (relay_try.py).
//
// The first line of our input has two secrets of 32 bytes in hex digits, new for each start of the
// machine. The end of our input ends us: who started the machine ends it when the machine ends. We
// print one line when COUNT connections of every kind have been parked once at each port from PORT to
// LAST: a machine of several cores has one for each.
//
// What goes over one connection to the machine (the shop's image has the other side):
//   we       the first secret and the letter of the KIND: now it is parked
//   machine  the second secret, when its program wants a connection of this kind
//   we       'K' once the database is there; else we close
//   both     what the database and the program say, until one of them ends
// When our input ends, the first secret and 'e' at PORT tell the machine to end, all its cores.
//
// Who listens where the machine was gets the first secret alone, and so no database. Who can stand
// between us and the machine could pass both on: accepted, since the switch is this computer's own,
// and the shop's role in the database has its own password and is no superuser.
using System.Buffers;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;

sealed class Joiner(string machine, IPAddress? from, byte[] ours, byte[] theirs)
{
    const byte Connected = (byte)'K', End = (byte)'e';
    const string EachWay = "/each-way";
    static readonly TimeSpan Patience = TimeSpan.FromSeconds(5);
    static readonly TaskCompletionSource<Exception> Broken = new();

    int unparked;

    /// <summary>The exit status: 0 when our input ended, 2 when the words are wrong, 1 after a
    /// fault of ours.</summary>
    public static async Task<int> Run(string[] words)
    {
        // A letter that is no database's: see EndTheMachine.
        if (words[Math.Min(1, words.Length)..].Any(word => word.StartsWith((char)End)))
        {
            Console.Error.WriteLine("join: 'e' is no KIND, it ends the machine");
            return 2;
        }
        var secrets = new byte[64];
        // Never in a message, a wrong one neither.
        if (Convert.FromHexString(Console.In.ReadLine() ?? "", secrets, out _, out var digits)
                != OperationStatus.Done || digits != secrets.Length || words.Length < 2
            || PlacesOf(words[0]) is not { } places)
        {
            Console.Error.WriteLine("join: two secrets of 32 bytes, and MACHINE:PORT or "
                + "MACHINE:PORT-LAST, of 64 ports at most");
            return 2;
        }
        var machine = places[0];
        IPAddress? from = null;
        if (!IsHere(machine)
            && (from = Switch.WayTo(machine.Address, Switch.AdaptersHere(), out var why)) is null)
        {
            Console.Error.WriteLine($"join: {why}");
            return 2;
        }
        var joiner = new Joiner(words[0], from, secrets[..32], secrets[32..]);
        var kinds = new List<(Kind Kind, int Count)>();
        foreach (var word in words[1..])
        {
            var eachWay = word.EndsWith(EachWay);
            var parts = (eachWay ? word[..^EachWay.Length] : word).Split(':', 3);
            if (parts.Length != 3 || parts[0].Length != 1 || !char.IsAscii(parts[0][0])
                || !int.TryParse(parts[1], out var count) || count is < 1 or > 1000
                || !IPEndPoint.TryParse(parts[2], out var database) || !IsHere(database))
            {
                Console.Error.WriteLine($"join: not KIND:COUNT:127.0.0.1:PORT: {word}");
                return 2;
            }
            kinds.Add((new Kind((byte)parts[0][0], database, eachWay), count));
        }
        joiner.unparked = places.Length * kinds.Sum(one => one.Count);
        foreach (var place in places)
            foreach (var (kind, count) in kinds)
                for (var i = 0; i < count; i++)
                    Watch(joiner.KeepOneParked(kind, place));
        var status = await UntilOurInputEnds();
        await joiner.EndTheMachine(machine);
        return status;
    }

    /// <summary>The ports of the machine's cores; null when the word is none of ours.</summary>
    static IPEndPoint[]? PlacesOf(string word)
    {
        var parts = word.Split('-');
        if (parts.Length > 2 || !IPEndPoint.TryParse(parts[0], out var first)
            || first.AddressFamily != AddressFamily.InterNetwork)
            return null;
        var last = first.Port;
        if (parts.Length == 2 && !int.TryParse(parts[1], out last)
            || last < first.Port || last > IPEndPoint.MaxPort || last - first.Port >= 64)
            return null;
        return [.. Enumerable.Range(first.Port, last - first.Port + 1)
            .Select(port => new IPEndPoint(first.Address, port))];
    }

    /// <summary>It sees that we are gone too, but only waits for others then.</summary>
    async Task EndTheMachine(IPEndPoint machine)
    {
        using var last = NewSocket();
        using var late = new CancellationTokenSource(Patience);
        try
        {
            await CallTheMachine(last, machine, End, late.Token);
            last.Shutdown(SocketShutdown.Send);
        }
        catch (Exception why) when (IsAnEnd(why)) // it has gone already
        {
        }
    }

    async Task CallTheMachine(Socket socket, IPEndPoint place, byte letter, CancellationToken stop)
    {
        if (from is not null)
            socket.Bind(new IPEndPoint(from, 0));
        await socket.ConnectAsync(place, stop);
        await SendAll(socket, (byte[])[.. ours, letter], stop);
    }

    static bool IsHere(IPEndPoint at) =>
        at.AddressFamily == AddressFamily.InterNetwork && IPAddress.IsLoopback(at.Address);

    /// <summary>Nothing that runs beside the others may end in silence: a place for a connection
    /// would be gone, and the machine would wait for it.</summary>
    static async void Watch(Task what)
    {
        try
        {
            await what;
        }
        catch (Exception why)
        {
            Broken.TrySetResult(why);
        }
    }

    static async Task<int> UntilOurInputEnds()
    {
        var end = Console.OpenStandardInput().CopyToAsync(Stream.Null);
        if (await Task.WhenAny(end, Broken.Task) == end)
            return 0;
        var why = await Broken.Task;
        Console.Error.WriteLine($"beside: a fault of this program: {why.GetType().Name}: {why.Message}");
        return 1;
    }

    /// <summary>A database, and when it may be called for again. A machine asks for the next
    /// connection as soon as the last one ended, so the pause is here.</summary>
    sealed class Kind(byte letter, IPEndPoint database, bool eachWay = false)
    {
        static readonly TimeSpan ShortestRest = TimeSpan.FromMilliseconds(100);
        static readonly TimeSpan LongestRest = TimeSpan.FromSeconds(1);

        public byte Letter => letter;
        public IPEndPoint Database => database;
        /// <summary>There each_way.py listens, for the database.</summary>
        public bool EachWay => eachWay;

        readonly Lock guard = new();
        TimeSpan rest = ShortestRest;
        long until;

        public async Task Rest()
        {
            while (Volatile.Read(ref until) - Environment.TickCount64 is > 0 and var left)
                await Task.Delay(TimeSpan.FromMilliseconds(left));
        }

        /// <summary>The database said something.</summary>
        public void Works()
        {
            lock (guard)
                rest = ShortestRest;
        }

        /// <summary>The machine or the database is not there, or ended before the database said
        /// something. Many fail at once, and that is one failure.</summary>
        public void Failed()
        {
            lock (guard)
            {
                if (Environment.TickCount64 < until)
                    return;
                Volatile.Write(ref until, Environment.TickCount64 + (long)rest.TotalMilliseconds);
                rest = rest * 2 < LongestRest ? rest * 2 : LongestRest;
            }
        }
    }

    /// <summary>Calls the machine again whenever the last connection was taken or lost.</summary>
    async Task KeepOneParked(Kind kind, IPEndPoint place)
    {
        var first = true;
        while (true)
        {
            await kind.Rest();
            var parked = NewSocket();
            if (!await IsTaken(parked))
            {
                Reset(parked);
                kind.Failed();
            }
            else if (await Call(parked, kind, true) is { } pair)
                Watch(pair);
        }

        async Task<bool> IsTaken(Socket socket)
        {
            try
            {
                using (var late = new CancellationTokenSource(Patience))
                    await CallTheMachine(socket, place, kind.Letter, late.Token);
                if (first && Interlocked.Decrement(ref unparked) == 0)
                    Console.WriteLine($"join: all are parked at {machine} by {Environment.ProcessId}");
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
            if (!IPEndPoint.TryParse(word, out var database) || !IsHere(database))
            {
                Console.Error.WriteLine($"through: not 127.0.0.1:PORT: {word}");
                return 2;
            }
            var door = NewSocket();
            door.Bind(new IPEndPoint(IPAddress.Loopback, 0));
            door.Listen(1024);
            doors.Add(door);
            Watch(Serve(door, new Kind(0, database)));
        }
        Console.WriteLine(string.Join(' ', doors.Select(one => ((IPEndPoint)one.LocalEndPoint!).Port)));
        return await UntilOurInputEnds();

        static async Task Serve(Socket door, Kind kind)
        {
            while (true)
            {
                try
                {
                    var client = await door.AcceptAsync();
                    client.NoDelay = true;
                    Watch(CallAndCarry(client, kind));
                }
                catch (SocketException) // it went before we took it, or there is no room now
                {
                    await Task.Delay(100);
                }
            }
        }

        static async Task CallAndCarry(Socket client, Kind kind)
        {
            if (await Call(client, kind, false) is { } pair)
                await pair;
        }
    }

    /// <summary>Calls the database for one that waits for it, and gives what carries their bytes;
    /// null when there is no connection, and both ends are closed. `tell`: who waits says nothing
    /// before our 'K'.</summary>
    static async Task<Task?> Call(Socket taken, Kind kind, bool tell)
    {
        var database = NewSocket();
        var answers = kind.EachWay ? NewSocket() : database;
        try
        {
            using var stop = new CancellationTokenSource(Patience);
            var here = new byte[65536];
            var first = taken.ReceiveAsync(here.AsMemory()).AsTask();
            var called = kind.EachWay ? CallEachWay(database, answers, kind.Database, stop.Token)
                : database.ConnectAsync(kind.Database, stop.Token).AsTask();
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
            return Join(taken, database, answers, kind, here, first);
        }
        catch (Exception why) when (IsAnEnd(why))
        {
            Reset(taken);
            Reset(database);
            Reset(answers);
            kind.Failed();
            return null;
        }
    }

    /// <summary>Both are there, and the database, once each_way.py says so.</summary>
    static async Task CallEachWay(Socket asks, Socket answers, IPEndPoint at,
        CancellationToken stop)
    {
        var word = RandomNumberGenerator.GetBytes(8);
        foreach (var (line, way) in new[] { (asks, (byte)'Q'), (answers, (byte)'A') })
        {
            await line.ConnectAsync(at, stop);
            await SendAll(line, (byte[])[way, .. word], stop);
        }
        var said = new byte[1];
        if (await answers.ReceiveAsync(said, stop) != 1 || said[0] != Connected)
            throw new SocketException((int)SocketError.ConnectionRefused);
    }

    static bool IsAnEnd(Exception why) =>
        why is SocketException or OperationCanceledException or ObjectDisposedException;

    /// <summary>Carries the bytes both ways until both have ended. `first` reads into `here`.
    /// `answers` is `database` itself when one connection has both ways.</summary>
    static async Task Join(Socket taken, Socket database, Socket answers, Kind kind, byte[] here,
        Task<int> first)
    {
        var spoke = false;
        try
        {
            await Task.WhenAll(Carry(taken, database, here, first, null),
                Carry(answers, taken, new byte[65536], null, () =>
                {
                    spoke = true;
                    kind.Works();
                }));
            taken.Dispose();
            database.Dispose();
            answers.Dispose();
        }
        catch (Exception why) when (IsAnEnd(why))
        {
            Reset(taken);
            Reset(database);
            Reset(answers);
        }
        // For a while Windows takes calls for a port that WSL has closed, and ends them.
        if (!spoke)
            kind.Failed();

        // An end is passed on as one. A reset throws here, and both connections are reset: else the
        // other direction would wait for ever.
        async Task Carry(Socket from, Socket to, byte[] piece, Task<int>? begun, Action? comes)
        {
            try
            {
                while (true)
                {
                    var length = await (begun ?? from.ReceiveAsync(piece.AsMemory()).AsTask());
                    begun = null;
                    if (length == 0)
                        break;
                    comes?.Invoke();
                    comes = null;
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

    /// <summary>One that notices within some 10 seconds when the other side is no longer there: a
    /// machine that is turned off does not say so.</summary>
    static Socket NewSocket()
    {
        const int Tcp = 6, MaxRetransmissionSeconds = 5; // TCP_MAXRT of ws2ipdef.h
        var made = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp)
        {
            NoDelay = true,
        };
        made.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.KeepAlive, true);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveTime, 5);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveInterval, 1);
        made.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveRetryCount, 4);
        // Windows asks only while nothing of ours is unconfirmed. For bytes that are, this limit.
        made.SetRawSocketOption(Tcp, MaxRetransmissionSeconds, BitConverter.GetBytes(10));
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
