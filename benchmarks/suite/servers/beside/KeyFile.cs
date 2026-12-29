using System.Security.Cryptography.X509Certificates;

/// <summary>What a server may leave in the profile of its user: ASP.NET Core's TLS needs its key in a
/// file there, which goes when the server ends, but stays when it is killed.
///
/// The file has a name that only Windows knows, and holds the public half of the key, which the
/// certificate has too. So each of us notes that of its server, in a file beside this program that
/// it holds open. A note that nobody holds is of one that was killed: the next one removes the files
/// with its key, and no other.</summary>
sealed class KeyFile : IDisposable
{
    static readonly string Notes = Path.Combine(AppContext.BaseDirectory, "keys");
    static readonly string Keys = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        @"Microsoft\Crypto\Keys");

    readonly byte[] key;
    readonly FileStream note;

    public KeyFile(string certificate)
    {
        Directory.CreateDirectory(Notes);
        foreach (var left in Directory.GetFiles(Notes))
        {
            try
            {
                Remove(File.ReadAllBytes(left));
                File.Delete(left);
            }
            catch (IOException)
            {
                // Its server runs.
            }
        }
        using var read = X509Certificate2.CreateFromPem(File.ReadAllText(certificate));
        // A point of the curve: 4, and its two coordinates (SEC 1, 2.3.3).
        key = read.GetECDsaPublicKey() is null
            ? throw new ArgumentException("The certificate has no key of a curve.")
            : read.PublicKey.EncodedKeyValue.RawData[1..];
        note = new FileStream(Path.Combine(Notes, $"{Environment.ProcessId}"), FileMode.Create,
            FileAccess.Write, FileShare.None);
        note.Write(key);
        note.Flush();
    }

    /// <summary>After the server has ended.</summary>
    public void Dispose()
    {
        Remove(key);
        note.Dispose();
        File.Delete(note.Name);
    }

    static void Remove(byte[] key)
    {
        if (key.Length != 64) // it was killed while it noted, before its server began
            return;
        foreach (var file in Directory.Exists(Keys) ? Directory.GetFiles(Keys) : [])
            if (File.ReadAllBytes(file).AsSpan().IndexOf(key) >= 0)
                File.Delete(file);
    }
}
