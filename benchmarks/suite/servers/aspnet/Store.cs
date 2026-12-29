using System.Diagnostics;
using Npgsql;

namespace Shop;

public record Account(long Id, string Name, string PasswordLine);
public record Session(Customer Customer, DateTime Expires);

/// <summary>The contract's statements. Npgsql prepares each on its first use on a connection and
/// keeps it (Max Auto Prepare).</summary>
public sealed class Store(NpgsqlDataSource database)
{
    const int PageSize = 20;
    long waited, waitedNs;

    /// <summary>PostgreSQL keeps microseconds, and the contract's times are whole seconds.</summary>
    public static DateTime ToTheSecond(DateTime time) =>
        new(time.Ticks - time.Ticks % TimeSpan.TicksPerSecond, DateTimeKind.Utc);

    /// <summary>Npgsql sends a request only on a connection that owes no answer. The clients do not
    /// tell how many connections they have open.</summary>
    public CountersAnswer Counters() =>
        new(new(null, 0, Interlocked.Read(ref waited), Interlocked.Read(ref waitedNs)),
            new(null, 0, null, null), []);

    public async Task<Account?> FindAccount(string email)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand(
            "select id, name, password_line from customers where email = $1", connection)
        { Parameters = { Value(email) } };
        await using var rows = await command.ExecuteReaderAsync();
        return await rows.ReadAsync()
            ? new(rows.GetInt64(0), rows.GetString(1), rows.GetString(2)) : null;
    }

    public async Task SignIn(byte[] tokenHash, long customer, DateTime expires)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand(
            "insert into sessions (token_hash, customer_id, expires_at) values ($1, $2, $3)",
            connection)
        { Parameters = { Value(tokenHash), Value(customer), Value(expires) } };
        await command.ExecuteNonQueryAsync();
    }

    public async Task<Session?> FindSession(byte[] tokenHash)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand("""
            select c.id, c.email, c.name, s.expires_at
              from sessions s join customers c on c.id = s.customer_id
             where s.token_hash = $1 and s.expires_at > now()
            """, connection)
        { Parameters = { Value(tokenHash) } };
        await using var rows = await command.ExecuteReaderAsync();
        return await rows.ReadAsync()
            ? new(new(rows.GetInt64(0), rows.GetString(2), rows.GetString(1)), rows.GetDateTime(3))
            : null;
    }

    public async Task SignOut(byte[] tokenHash)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand(
            "delete from sessions where token_hash = $1", connection)
        { Parameters = { Value(tokenHash) } };
        await command.ExecuteNonQueryAsync();
    }

    public async Task<ProductPage> ListProducts(int category, long after)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand("""
            select id, name, price_cents, stock from products
             where category = $1 and id > $2 order by id limit 20
            """, connection)
        { Parameters = { Value(category), Value(after) } };
        await using var rows = await command.ExecuteReaderAsync();
        var products = new List<ProductSummary>(PageSize);
        while (await rows.ReadAsync())
            products.Add(new(rows.GetInt64(0), rows.GetString(1), rows.GetInt32(2),
                rows.GetInt32(3)));
        return new(products, products.Count == PageSize ? products[^1].Id : null);
    }

    public async Task<Product?> FindProduct(long id)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand(
            "select id, name, description, price_cents, stock from products where id = $1",
            connection)
        { Parameters = { Value(id) } };
        await using var rows = await command.ExecuteReaderAsync();
        return await rows.ReadAsync()
            ? new(rows.GetInt64(0), rows.GetString(1), rows.GetString(2), rows.GetInt32(3),
                rows.GetInt32(4))
            : null;
    }

    public async Task<OrderList> ListOrders(long customer)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand("""
            select id, placed_at, total_cents from orders
             where customer_id = $1 order by id desc limit 20
            """, connection)
        { Parameters = { Value(customer) } };
        await using var rows = await command.ExecuteReaderAsync();
        var orders = new List<OrderSummary>(PageSize);
        while (await rows.ReadAsync())
            orders.Add(new(rows.GetInt64(0), ToTheSecond(rows.GetDateTime(1)), rows.GetInt64(2)));
        return new(orders);
    }

    public async Task<Order?> FindOrder(long id, long customer)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand("""
            select o.id, o.placed_at, o.total_cents, l.product_id, p.name, l.quantity, l.price_cents
              from orders o join order_lines l on l.order_id = o.id join products p on p.id = l.product_id
             where o.id = $1 and o.customer_id = $2 order by l.product_id
            """, connection)
        { Parameters = { Value(id), Value(customer) } };
        await using var rows = await command.ExecuteReaderAsync();
        if (!await rows.ReadAsync())
            return null;
        var lines = new List<OrderLine>();
        var order = new Order(rows.GetInt64(0), ToTheSecond(rows.GetDateTime(1)),
            rows.GetInt64(2), lines);
        do
            lines.Add(new(rows.GetInt64(3), rows.GetString(4), rows.GetInt32(5),
                rows.GetInt32(6)));
        while (await rows.ReadAsync());
        return order;
    }

    /// <summary>Null when a product is not there or has too little stock.</summary>
    public async Task<Order?> PlaceOrder(long customer, IReadOnlyList<OrderLineRequest> wanted)
    {
        var ids = wanted.Select(line => line.ProductId).ToArray();
        var quantities = wanted.Select(line => line.Quantity).ToArray();

        await using var connection = await Open();
        await using var transaction = await connection.BeginTransactionAsync();
        var lines = await Take(connection, transaction, ids, quantities);
        if (lines.Count < ids.Length)
        {
            await transaction.RollbackAsync();
            return null;
        }

        var total = lines.Sum(line => (long)line.PriceCents * line.Quantity);
        // The commit goes out with the insert, which saves a round trip while the products are
        // locked. When the insert fails PostgreSQL skips it, and the transaction is rolled back.
        await using var place = new NpgsqlBatch(connection, transaction)
        {
            BatchCommands =
            {
                new("""
                    with placed as (
                      insert into orders (customer_id, total_cents) values ($1, $2) returning id, placed_at
                    ), kept as (
                      insert into order_lines (order_id, product_id, quantity, price_cents)
                      select placed.id, l.* from placed, unnest($3::bigint[], $4::int[], $5::int[]) as l
                    )
                    select id, placed_at from placed
                    """)
                {
                    Parameters =
                    {
                        Value(customer), Value(total),
                        Value(lines.Select(line => line.ProductId).ToArray()),
                        Value(lines.Select(line => line.Quantity).ToArray()),
                        Value(lines.Select(line => line.PriceCents).ToArray()),
                    },
                },
                new("commit"),
            },
        };
        await using var rows = await place.ExecuteReaderAsync();
        await rows.ReadAsync();
        var order = new Order(rows.GetInt64(0), ToTheSecond(rows.GetDateTime(1)), total, lines);
        await rows.NextResultAsync(); // throws when the commit failed
        return order;
    }

    /// <summary>Takes from the stock what is there, and returns those lines by product.</summary>
    static async Task<List<OrderLine>> Take(NpgsqlConnection connection,
        NpgsqlTransaction transaction, long[] ids, int[] quantities)
    {
        // Locked in the order of the ids, so that two orders never wait for each other.
        await using var batch = new NpgsqlBatch(connection, transaction)
        {
            BatchCommands =
            {
                new("select id from products where id = any($1::bigint[]) order by id for update")
                { Parameters = { Value(ids) } },
                new("""
                    update products p set stock = p.stock - w.quantity
                      from unnest($1::bigint[], $2::int[]) as w(product_id, quantity)
                     where p.id = w.product_id and p.stock >= w.quantity
                     returning p.id, p.name, p.price_cents
                    """)
                { Parameters = { Value(ids), Value(quantities) } },
            },
        };
        await using var rows = await batch.ExecuteReaderAsync();
        await rows.NextResultAsync();
        var lines = new List<OrderLine>(ids.Length);
        while (await rows.ReadAsync())
        {
            var id = rows.GetInt64(0);
            lines.Add(new(id, rows.GetString(1), quantities[Array.IndexOf(ids, id)],
                rows.GetInt32(2)));
        }
        lines.Sort((a, b) => a.ProductId.CompareTo(b.ProductId));
        return lines;
    }

    const string SelectWorld = "select id, randomnumber from world where id = $1";

    public async Task<World> FindWorld(int id)
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand(SelectWorld, connection)
        { Parameters = { Value(id) } };
        await using var rows = await command.ExecuteReaderAsync();
        await rows.ReadAsync();
        return new(rows.GetInt32(0), rows.GetInt32(1));
    }

    public async Task<World[]> FindWorlds(int[] ids)
    {
        await using var connection = await Open();
        return await FindEach(connection, SelectWorld, ids);
    }

    public async Task<World[]> FindCachedWorlds(int[] ids)
    {
        await using var connection = await Open();
        return await FindEach(connection, "select id, randomnumber from cachedworld where id = $1",
            ids);
    }

    /// <summary>Reads the rows, and keeps a new number in each.</summary>
    public async Task<World[]> RenewWorlds(int[] ids, Func<int> draw)
    {
        await using var connection = await Open();
        var worlds = await FindEach(connection, SelectWorld, ids);
        foreach (ref var world in worlds.AsSpan())
            world = world with { RandomNumber = draw() };
        await using var command = new NpgsqlCommand("""
            with locked as (
              select id from world where id = any($1::int[]) order by id for no key update
            )
            update world w set randomnumber = n.number
              from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id)
             where w.id = n.id
            """, connection)
        { Parameters = { Value(ids), Value(worlds.Select(world => world.RandomNumber).ToArray()) } };
        await command.ExecuteNonQueryAsync();
        return worlds;
    }

    /// <summary>A statement for each id, all on their way at once and each with an end of its own:
    /// techempower.md allows no other way to save the round trips.</summary>
    static async Task<World[]> FindEach(NpgsqlConnection connection, string select, int[] ids)
    {
        await using var batch = new NpgsqlBatch(connection) { EnableErrorBarriers = true };
        foreach (var id in ids)
            batch.BatchCommands.Add(new(select) { Parameters = { Value(id) } });
        await using var rows = await batch.ExecuteReaderAsync();
        var worlds = new World[ids.Length];
        for (var i = 0; i < worlds.Length; i++)
        {
            await rows.ReadAsync();
            worlds[i] = new(rows.GetInt32(0), rows.GetInt32(1));
            await rows.NextResultAsync();
        }
        return worlds;
    }

    public async Task<List<Fortune>> ListFortunes()
    {
        await using var connection = await Open();
        await using var command = new NpgsqlCommand("select id, message from fortune", connection);
        await using var rows = await command.ExecuteReaderAsync();
        var fortunes = new List<Fortune>();
        while (await rows.ReadAsync())
            fortunes.Add(new(rows.GetInt32(0), rows.GetString(1)));
        return fortunes;
    }

    async ValueTask<NpgsqlConnection> Open()
    {
        var opening = database.OpenConnectionAsync();
        if (opening.IsCompleted)
            return await opening;
        var since = Stopwatch.GetTimestamp();
        try
        {
            return await opening;
        }
        finally
        {
            Interlocked.Increment(ref waited);
            Interlocked.Add(ref waitedNs, (long)Stopwatch.GetElapsedTime(since).TotalNanoseconds);
        }
    }

    static NpgsqlParameter<T> Value<T>(T value) => new() { TypedValue = value };
}
