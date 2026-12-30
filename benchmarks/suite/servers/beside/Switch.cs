// Which addresses may be those of a virtual machine on Hyper-V's Default Switch. The switch takes a
// part of 172.16.0.0/12 for itself, and the network of a home or an office can have another part of
// it. So the adapter that Windows has on the switch is asked, and nothing else is guessed.
//
//   beside.exe way PROCESSORS ADDRESS NAME=ADDRESS/BITS...     the answer for a list of adapters
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;

sealed record Adapter(string Name, IPAddress Address, int Bits);

static class Switch
{
    const string Name = "vEthernet (Default Switch)";

    public static IEnumerable<Adapter> AdaptersHere() =>
        from each in NetworkInterface.GetAllNetworkInterfaces()
        where each.OperationalStatus == OperationalStatus.Up
        from has in each.GetIPProperties().UnicastAddresses
        where has.Address.AddressFamily == AddressFamily.InterNetwork
        select new Adapter(each.Name, has.Address, has.PrefixLength);

    /// <summary>Windows' own address on the switch when the machine can be there, else null and
    /// why. A connection from that address goes to the switch or nowhere.</summary>
    public static IPAddress? WayTo(IPAddress machine, IEnumerable<Adapter> adapters, out string why)
    {
        why = $"Windows has no adapter \"{Name}\", so there is no machine to call";
        foreach (var each in adapters.Where(each => each.Name == Name))
        {
            why = $"{machine} is no machine's address on the Default Switch, "
                + $"{each.Address}/{each.Bits}";
            var others = uint.MaxValue >> each.Bits; // the part that tells its machines apart
            var (at, own) = (Number(machine), Number(each.Address));
            if (each.Bits is > 0 and < 31 && (at & ~others) == (own & ~others) && at != own
                && (at & others) != 0 && (at & others) != others)
                return each.Address;
        }
        return null;
    }

    static uint Number(IPAddress address) =>
        System.Buffers.Binary.BinaryPrimitives.ReadUInt32BigEndian(address.GetAddressBytes());

    /// <summary>For the test: prints the answer for adapters that are made up.</summary>
    public static int Try(string[] words)
    {
        var adapters = from word in words[1..]
                       let at = word.LastIndexOf('=')
                       let net = IPNetworkOf(word[(at + 1)..])
                       select new Adapter(word[..at], net.Address, net.Bits);
        var ours = WayTo(IPAddress.Parse(words[0]), adapters, out var why);
        Console.WriteLine(ours?.ToString() ?? why);
        return ours is null ? 2 : 0;

        static (IPAddress Address, int Bits) IPNetworkOf(string text)
        {
            var parts = text.Split('/');
            return (IPAddress.Parse(parts[0]), int.Parse(parts[1]));
        }
    }
}
