using System.Security.Cryptography;
using System.Text;
using NSec.Cryptography;

namespace Shop;

/// <summary>Checks a password against its PHC line, <c>$argon2id$v=19$m=..,t=..,p=..$salt$hash</c>.
/// </summary>
public sealed class Passwords
{
    /// <summary>For an email that nobody has: the usual cost, and a hash of no password.</summary>
    static readonly string Nobodys = $"$argon2id$v=19$m=19456,t=2,p=1${Random(16)}${Random(32)}";

    /// <summary>As many at once as there are processors: more would be no faster, and each takes
    /// 19 MiB.</summary>
    readonly SemaphoreSlim turns = new(Environment.ProcessorCount);

    /// <summary>Beside the threads that answer requests. Without a line it costs the same, so that
    /// the time does not tell who has one.</summary>
    public async Task<bool> Check(string password, string? line)
    {
        await turns.WaitAsync();
        try
        {
            return await Task.Factory.StartNew(() => Matches(password, line ?? Nobodys),
                CancellationToken.None, TaskCreationOptions.LongRunning, TaskScheduler.Default);
        }
        finally
        {
            turns.Release();
        }
    }

    static bool Matches(string password, string line)
    {
        if (line.Split('$') is not ["", "argon2id", "v=19", var cost, var salt, var hash] ||
            cost.Split(',') is not [['m', '=', .. var memory], ['t', '=', .. var passes],
                                    ['p', '=', .. var lanes]])
            throw new FormatException("A kept password is not a line of Argon2id.");

        // NSec throws for an empty password. It is nobody's, and costs the same.
        var typed = Encoding.UTF8.GetBytes(password is "" ? " " : password);
        var expected = FromBase64(hash);
        var argon2 = PasswordBasedKeyDerivationAlgorithm.Argon2id(new Argon2Parameters
        {
            MemorySize = long.Parse(memory),
            NumberOfPasses = long.Parse(passes),
            DegreeOfParallelism = int.Parse(lanes),
        });
        return CryptographicOperations.FixedTimeEquals(
            argon2.DeriveBytes(typed, FromBase64(salt), expected.Length), expected)
            && password is not "";
    }

    // The PHC's base64 has no padding.
    static byte[] FromBase64(string text) =>
        Convert.FromBase64String(text.PadRight((text.Length + 3) / 4 * 4, '='));

    static string Random(int bytes) =>
        Convert.ToBase64String(RandomNumberGenerator.GetBytes(bytes)).TrimEnd('=');
}
