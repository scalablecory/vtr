using System.Globalization;
using System.Text.Json.Serialization;
using Microsoft.AspNetCore.Components;
using Microsoft.AspNetCore.Components.Web;
using Microsoft.AspNetCore.Http.HttpResults;
using Microsoft.Extensions.Caching.Memory;

namespace Shop;

public record Greeting(string Message);
public record World(int Id, [property: JsonPropertyName("randomNumber")] int RandomNumber);
public record Fortune(int Id, string Message);

/// <summary>The tests of techempower.md, beside the shop.</summary>
public static class TechEmpower
{
    public const int Rows = 10_000;

    public static void Map(IEndpointRouteBuilder app)
    {
        app.MapGet("/plaintext", () => "Hello, World!");
        app.MapGet("/json", () => TypedResults.Ok(new Greeting("Hello, World!")));
        app.MapGet("/db", async (Store store) => TypedResults.Ok(await store.FindWorld(Draw())));
        app.MapGet("/queries", async (string? queries, Store store) =>
            TypedResults.Ok(await store.FindWorlds(Draw(Count(queries)))));
        app.MapGet("/updates", Update);
        app.MapGet("/cached-queries", async (string? count, CachedWorlds worlds) =>
            TypedResults.Ok(await worlds.Find(Draw(Count(count)))));
        app.MapGet("/fortunes", Fortunes);
    }

    static async Task<Ok<World[]>> Update(string? queries, Store store)
    {
        var drawn = new HashSet<int>();
        for (var count = Count(queries); drawn.Count < count;)
            drawn.Add(Draw());
        // Sorted, so that two requests do not wait for each other's rows.
        return TypedResults.Ok(await store.RenewWorlds([.. drawn.Order()], Draw));
    }

    static async Task<ContentHttpResult> Fortunes(
        Store store, IServiceProvider services, ILoggerFactory logger)
    {
        var fortunes = await store.ListFortunes();
        fortunes.Add(new(0, "Additional fortune added at request time."));
        fortunes.Sort((a, b) => string.CompareOrdinal(a.Message, b.Message));

        // RazorComponentResult would do this too, but its services write a key for forms, which
        // the page has none of, into the user's home.
        await using var renderer = new HtmlRenderer(services, logger);
        var page = await renderer.Dispatcher.InvokeAsync(async () =>
        {
            var parameters = new Dictionary<string, object?> { ["All"] = fortunes };
            var rendered = await renderer.RenderComponentAsync<Fortunes>(
                ParameterView.FromDictionary(parameters));
            return rendered.ToHtmlString();
        });
        return TypedResults.Text(page, "text/html; charset=utf-8");
    }

    /// <summary>An id, or a number to keep.</summary>
    static int Draw() => Random.Shared.Next(1, Rows + 1);

    static int[] Draw(int count)
    {
        var ids = new int[count];
        foreach (ref var id in ids.AsSpan())
            id = Draw();
        return ids;
    }

    /// <summary>From 1 to 500; what is no number counts as 1.</summary>
    static int Count(string? text)
    {
        if (long.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture,
                out var number))
            return (int)Math.Clamp(number, 1, 500);
        var isTooLargeForLong = !string.IsNullOrEmpty(text) && text.All(char.IsAsciiDigit);
        return isTooLargeForLong ? 500 : 1;
    }
}

/// <summary>Rows of <c>cachedworld</c> in the server's memory. A cache of its own, since a limit of
/// its size must not reach what others keep in the shared one.</summary>
public sealed class CachedWorlds(Store store)
{
    static readonly MemoryCacheEntryOptions One = new() { Size = 1 };
    readonly MemoryCache cache = new(new MemoryCacheOptions { SizeLimit = TechEmpower.Rows });

    public async Task<World[]> Find(int[] ids)
    {
        var worlds = new World[ids.Length];
        List<int>? missing = null;
        for (var i = 0; i < ids.Length; i++)
        {
            if (cache.TryGetValue(ids[i], out World? world))
                worlds[i] = world!;
            else
                (missing ??= []).Add(i);
        }
        if (missing is null)
            return worlds;

        var found = await store.FindCachedWorlds([.. missing.Select(i => ids[i])]);
        foreach (var (i, world) in missing.Zip(found))
            worlds[i] = cache.Set(world.Id, world, One);
        return worlds;
    }
}
