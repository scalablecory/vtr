// For relay_try.py: asks memcached in WSL as fast as it answers, and says whether the answers went
// on. Nothing of the shop is in it, so what stands still is Windows' way into WSL.
//
//   beside.exe relay PROCESSORS PORT OWED one|two
//
// OWED questions at most have no answer yet. With "two" the questions go over one connection and the
// answers come over another (../../each_way.py), with "one" both share it.
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;

static class RelayTry
{
    const int Asked = 3_600_000;

    /// <summary>The exit status: 0 when all answers came, 1 when none came for 5 seconds.</summary>
    public static async Task<int> Run(string[] words)
    {
        var (port, half, two) = (int.Parse(words[0]), int.Parse(words[1]) / 2, words[2] == "two");
        using var asks = await Call(port, two ? "Q" : "");
        using var other = two ? await Call(port, "A") : null;
        var hears = other ?? asks;
        if (two)
            await hears.ReceiveAsync(new byte[1]); // the 'K'

        var key = new string('k', 72);
        await asks.SendAsync(Encoding.ASCII.GetBytes($"ms {key} 40\r\n{new string('v', 40)}\r\n"));
        await hears.ReceiveAsync(new byte[100]);
        var question = $"mg {key} v k O123456\r\n";
        // One alone: how long it takes, and how long its answer is.
        const int Alone = 1000;
        var (watch, answer) = (Stopwatch.StartNew(), 0);
        for (var i = 0; i < Alone; i++)
        {
            await asks.SendAsync(Encoding.ASCII.GetBytes(question));
            answer = await hears.ReceiveAsync(new byte[1000]);
        }
        Console.Write($"one alone took {watch.Elapsed.TotalMicroseconds / Alone:F0} us; ");

        var many = Encoding.ASCII.GetBytes(string.Concat(Enumerable.Repeat(question, half)));
        var all = (long)Asked / half * half * answer;
        var (came, asked) = (0L, 0L);
        watch.Restart();
        _ = Hear();
        _ = Ask();
        for (var (last, since) = (0L, watch.Elapsed); Interlocked.Read(ref came) < all;)
        {
            await Task.Delay(20);
            if (Interlocked.Read(ref came) is var now && now != last)
                (last, since) = (now, watch.Elapsed);
            else if (watch.Elapsed - since > TimeSpan.FromSeconds(5))
            {
                Console.WriteLine($"STANDS STILL after {last / answer} answers");
                return 1;
            }
        }
        Console.WriteLine($"all came: {all / answer} in {watch.ElapsedMilliseconds} ms");
        return 0;

        async Task Hear()
        {
            for (var room = new byte[1 << 20]; ;)
                Interlocked.Add(ref came, await hears.ReceiveAsync(room));
        }

        async Task Ask()
        {
            while (asked < all)
            {
                for (var at = 0; at < many.Length;)
                    at += await asks.SendAsync(many.AsMemory(at));
                asked += (long)half * answer;
                while (Interlocked.Read(ref came) < asked - (long)half * answer)
                    await Task.Delay(1);
            }
        }
    }

    static async Task<Socket> Call(int port, string way)
    {
        var line = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp)
        {
            NoDelay = true,
            LingerState = new LingerOption(true, 0), // its port is free again at once
        };
        await line.ConnectAsync(IPAddress.Loopback, port);
        if (way != "")
            await line.SendAsync(Encoding.ASCII.GetBytes(way + "12345678"));
        return line;
    }
}
