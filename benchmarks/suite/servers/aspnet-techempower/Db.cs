// After Database/Db.cs of the entry that Program.cs names, whose copyright and licence stand there.
using Dapper;
using Microsoft.Extensions.Caching.Memory;
using Npgsql;

namespace TechEmpower;

public record Fortune(int Id, string Message);

public struct World
{
    public int Id { get; set; }
    public int RandomNumber { get; set; }
}

/// <summary>A connection string is all there is: Npgsql keeps a pool for it, over whose
/// connections it sends the statements of all requests.</summary>
public sealed class Db(string connectionString)
{
    public const int Rows = 10_000;

    public async Task<World> LoadSingleQueryRow()
    {
        await using var connection = new NpgsqlConnection(connectionString);
        // Dapper opens it, and closes it again.
        return await connection.QueryFirstAsync<World>(
            "select id, randomnumber from world where id = @Id", new { Id = Draw() });
    }

    public async Task<World[]> LoadMultipleQueriesRows(int count)
    {
        var ids = new int[count];
        foreach (ref var id in ids.AsSpan())
            id = Draw();
        await using var connection = new NpgsqlConnection(connectionString);
        await connection.OpenAsync();
        return await ReadEach(connection, ids);
    }

    public async Task<World[]> LoadMultipleUpdatesRows(int count)
    {
        // All differ, so that what is answered is what is kept.
        var drawn = new HashSet<int>(count);
        while (drawn.Count < count)
            drawn.Add(Draw());
        int[] ids = [.. drawn];

        await using var connection = new NpgsqlConnection(connectionString);
        await connection.OpenAsync();
        var worlds = await ReadEach(connection, ids);
        var numbers = new int[count];
        for (var i = 0; i < count; i++)
            worlds[i].RandomNumber = numbers[i] = Draw();
        await connection.ExecuteAsync("""
            with locked as (
              select id from world where id = any(@ids::int[]) order by id for no key update
            )
            update world w set randomnumber = n.number
              from unnest(@ids::int[], @numbers::int[]) as n(id, number) join locked using (id)
             where w.id = n.id
            """, new { ids, numbers });
        return worlds;
    }

    public async Task<List<Fortune>> LoadFortunesRows()
    {
        List<Fortune> result;
        await using (var connection = new NpgsqlConnection(connectionString))
            result = (await connection.QueryAsync<Fortune>("select id, message from fortune")).AsList();

        result.Add(new Fortune(0, "Additional fortune added at request time."));
        result.Sort((a, b) => string.CompareOrdinal(a.Message, b.Message));
        return result;
    }

    public async Task<CachedWorld> LoadCachedWorld(int id)
    {
        await using var connection = new NpgsqlConnection(connectionString);
        return await connection.QueryFirstAsync<CachedWorld>(
            "select id, randomnumber from cachedworld where id = @Id", new { Id = id });
    }

    public async Task<List<CachedWorld>> LoadAllCachedWorlds()
    {
        await using var connection = new NpgsqlConnection(connectionString);
        return (await connection.QueryAsync<CachedWorld>(
            "select id, randomnumber from cachedworld")).AsList();
    }

    /// <summary>An id, or a number to keep.</summary>
    public static int Draw() => Random.Shared.Next(1, Rows + 1);

    /// <summary>A statement for each id, all on their way at once and each with a Sync behind it.
    /// The entry waits for each before it sends the next. Dapper has nothing for this.</summary>
    static async Task<World[]> ReadEach(NpgsqlConnection connection, int[] ids)
    {
        await using var batch = new NpgsqlBatch(connection) { EnableErrorBarriers = true };
        foreach (var id in ids)
            batch.BatchCommands.Add(new("select id, randomnumber from world where id = $1")
            {
                Parameters = { new NpgsqlParameter<int> { TypedValue = id } },
            });
        await using var rows = await batch.ExecuteReaderAsync();
        var worlds = new World[ids.Length];
        for (var i = 0; i < worlds.Length; i++)
        {
            await rows.ReadAsync();
            worlds[i] = new() { Id = rows.GetInt32(0), RandomNumber = rows.GetInt32(1) };
            await rows.NextResultAsync();
        }
        return worlds;
    }
}

public sealed class CachedWorld
{
    public int Id { get; set; }
    public int RandomNumber { get; set; }
}

/// <summary>Rows of <c>cachedworld</c> in the server's memory, as Platform, ASP.NET Core's other
/// entry, keeps them. Minimal has no such call.</summary>
public sealed class CachedWorlds(Db db)
{
    static readonly MemoryCacheEntryOptions One = new() { Size = 1 };
    // The cache takes objects as keys, and a new one for each look would be garbage.
    static readonly object[] Keys = [.. Enumerable.Range(0, Db.Rows + 1)];
    readonly MemoryCache cache = new(new MemoryCacheOptions
    {
        SizeLimit = Db.Rows,
        ExpirationScanFrequency = TimeSpan.FromMinutes(60),
    });

    public async Task Fill()
    {
        foreach (var world in await db.LoadAllCachedWorlds())
            cache.Set(Keys[world.Id], world, One);
    }

    public Task<CachedWorld[]> Load(int count)
    {
        var worlds = new CachedWorld[count];
        for (var i = 0; i < worlds.Length; i++)
        {
            var id = Db.Draw();
            if (!cache.TryGetValue(Keys[id], out CachedWorld? world))
                return LoadRest(worlds, i, id);
            worlds[i] = world!;
        }
        return Task.FromResult(worlds);
    }

    /// <summary>From the first row that is not there.</summary>
    async Task<CachedWorld[]> LoadRest(CachedWorld[] worlds, int i, int id)
    {
        while (true)
        {
            if (!cache.TryGetValue(Keys[id], out CachedWorld? world))
                world = cache.Set(Keys[id], await db.LoadCachedWorld(id), One);
            worlds[i] = world!;
            if (++i == worlds.Length)
                return worlds;
            id = Db.Draw();
        }
    }
}
