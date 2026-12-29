using System.Security.Cryptography;
using System.Text;
using NSec.Cryptography;

namespace Shop;

/// <summary>Checks a password against its PHC line, <c>$argon2id$v=19$m=..,t=..,p=..$salt$hash</c>.
/// </summary>
public static class Passwords
{
    /// <summary>For an email that nobody has: the usual cost, and a hash of no password.</summary>
    public static readonly string Nobodys =
        $"$argon2id$v=19$m=19456,t=2,p=1${Random(16)}${Random(32)}";

    public static bool Check(string password, string line)
    {
        if (line.Split('$') is not ["", "argon2id", "v=19", var cost, var salt, var hash] ||
            cost.Split(',') is not [['m', '=', .. var memory], ['t', '=', .. var passes],
                                    ['p', '=', .. var lanes]])
            throw new FormatException("A kept password is not a line of Argon2id.");

        var expected = FromBase64(hash);
        var argon2 = PasswordBasedKeyDerivationAlgorithm.Argon2id(new Argon2Parameters
        {
            MemorySize = long.Parse(memory),
            NumberOfPasses = long.Parse(passes),
            DegreeOfParallelism = int.Parse(lanes),
        });
        return CryptographicOperations.FixedTimeEquals(
            argon2.DeriveBytes(Encoding.UTF8.GetBytes(password), FromBase64(salt), expected.Length),
            expected);
    }

    // The PHC's base64 has no padding.
    static byte[] FromBase64(string text) =>
        Convert.FromBase64String(text.PadRight((text.Length + 3) / 4 * 4, '='));

    static string Random(int bytes) =>
        Convert.ToBase64String(RandomNumberGenerator.GetBytes(bytes)).TrimEnd('=');
}
