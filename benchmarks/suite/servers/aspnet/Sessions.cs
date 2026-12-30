using System.Buffers.Text;
using System.Globalization;
using System.Security.Claims;
using System.Security.Cryptography;
using System.Text;
using System.Text.Encodings.Web;
using Enyim.Caching;
using Enyim.Caching.Memcached;
using Microsoft.AspNetCore.Authentication;
using Microsoft.Extensions.Options;

namespace Shop;

/// <summary>Who a token stands for: from memcached, else from PostgreSQL.</summary>
public sealed class Sessions(IMemcachedClient cache, Store store, ILogger<Sessions> log)
{
    /// <summary>How long a call waits for memcached.</summary>
    public static readonly TimeSpan Patience = TimeSpan.FromSeconds(1);

    // For each value another number between them, so that sessions which came together do not end
    // together.
    const int LeastCacheSeconds = 150, MostCacheSeconds = 300;
    static readonly TimeSpan Lifetime = TimeSpan.FromDays(30);

    public async Task<LoginAnswer> Begin(Customer customer)
    {
        var token = Base64Url.EncodeToString(RandomNumberGenerator.GetBytes(32));
        var hash = Hash(token);
        var expires = Store.ToTheSecond(DateTime.UtcNow + Lifetime);
        await store.SignIn(hash, customer.Id, expires);
        await Keep(Key(hash), new(customer, expires));
        return new(token, expires);
    }

    public async Task<Customer?> Find(string token)
    {
        var hash = Hash(token);
        var key = Key(hash);
        if (await Look(key) is { } known && known.Expires > DateTime.UtcNow)
            return known.Customer;

        if (await store.FindSession(hash) is not { } session)
            return null;
        await Keep(key, session);
        return session.Customer;
    }

    public async Task End(string token)
    {
        var hash = Hash(token);
        await store.SignOut(hash);
        await Try(cache.RemoveAsync(Key(hash)));
    }

    async Task Keep(string key, Session session)
    {
        var left = (int)Math.Min(Random.Shared.Next(LeastCacheSeconds, MostCacheSeconds + 1),
            (session.Expires - DateTime.UtcNow).TotalSeconds);
        if (left < 1)
            return;
        var (id, name, email) = session.Customer;
        var expires = new DateTimeOffset(session.Expires).ToUnixTimeSeconds();
        await Try(cache.SetAsync(key,
            string.Create(CultureInfo.InvariantCulture, $"{id}\n{expires}\n{email}\n{name}"),
            left));
    }

    /// <summary>The client answers "no" when memcached is away.</summary>
    async Task<Session?> Look(string key)
    {
        try
        {
            var cached = await cache.GetAsync<string>(key).WaitAsync(Patience);
            return cached.Success ? Parse(cached.Value) : null;
        }
        catch (TimeoutException)
        {
            return null;
        }
    }

    /// <summary>What PostgreSQL has is what counts: a memcached that hangs fails no call.</summary>
    async Task Try(Task<bool> change)
    {
        try
        {
            await change.WaitAsync(Patience);
        }
        catch (Exception why)
        {
            log.LogWarning(why, "memcached was not told.");
        }
    }

    static Session? Parse(string value) =>
        value.Split('\n') is [var id, var expires, var email, var name]
            ? new(new(long.Parse(id, CultureInfo.InvariantCulture), name, email),
                DateTimeOffset.FromUnixTimeSeconds(
                    long.Parse(expires, CultureInfo.InvariantCulture)).UtcDateTime)
            : null;

    static byte[] Hash(string token) => SHA256.HashData(Encoding.UTF8.GetBytes(token));
    static string Key(byte[] hash) => "session:" + Convert.ToHexStringLower(hash);
}

/// <summary>Values as the contract has them: UTF-8 text without the client's own flags.</summary>
public sealed class TextTranscoder : ITranscoder
{
    public CacheItem Serialize(object value) => new(0, Encoding.UTF8.GetBytes((string)value));

    public object Deserialize(CacheItem item) => Encoding.UTF8.GetString(item.Data);

    public T Deserialize<T>(CacheItem item) => (T)Deserialize(item);
}

/// <summary>Authorization: Bearer, with the shop's own tokens.</summary>
public sealed class SessionHandler(IOptionsMonitor<AuthenticationSchemeOptions> options,
    ILoggerFactory logger, UrlEncoder encoder, Sessions sessions)
    : AuthenticationHandler<AuthenticationSchemeOptions>(options, logger, encoder)
{
    public const string Name = "Bearer";

    public static string? TokenOf(HttpRequest request) =>
        request.Headers.Authorization is [{ } header] &&
        header.StartsWith("Bearer ", StringComparison.OrdinalIgnoreCase)
            ? header["Bearer ".Length..].Trim() : null;

    protected override async Task<AuthenticateResult> HandleAuthenticateAsync()
    {
        if (TokenOf(Request) is not { } token)
            return AuthenticateResult.NoResult();
        if (await sessions.Find(token) is not { } customer)
            return AuthenticateResult.Fail("Nobody has this token.");
        return AuthenticateResult.Success(new(customer.ToPrincipal(Scheme.Name), Scheme.Name));
    }

    protected override Task HandleChallengeAsync(AuthenticationProperties properties)
    {
        Response.Headers.WWWAuthenticate = "Bearer";
        return base.HandleChallengeAsync(properties);
    }
}

public static class CustomerClaims
{
    public static ClaimsPrincipal ToPrincipal(this Customer customer, string scheme) =>
        new(new ClaimsIdentity(
        [
            new(ClaimTypes.NameIdentifier, customer.Id.ToString(CultureInfo.InvariantCulture)),
            new(ClaimTypes.Name, customer.Name),
            new(ClaimTypes.Email, customer.Email),
        ], scheme));

    public static long CustomerId(this ClaimsPrincipal user) => long.Parse(
        user.FindFirstValue(ClaimTypes.NameIdentifier)!, CultureInfo.InvariantCulture);

    public static Customer ToCustomer(this ClaimsPrincipal user) => new(user.CustomerId(),
        user.FindFirstValue(ClaimTypes.Name)!, user.FindFirstValue(ClaimTypes.Email)!);
}
