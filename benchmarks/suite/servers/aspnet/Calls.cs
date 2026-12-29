using System.Security.Claims;
using Microsoft.AspNetCore.Diagnostics;
using Microsoft.AspNetCore.Http.HttpResults;
using Npgsql;

namespace Shop;

/// <summary>The eight calls. What they throw is answered by <see cref="Failures"/>.</summary>
public static class Calls
{
    const long LargestId = (1L << 53) - 1;

    public static async Task<Results<Ok<LoginAnswer>, JsonHttpResult<Failure>>> Login(
        LoginRequest request, Store store, Sessions sessions)
    {
        var account = await store.FindAccount(request.Email);
        // An email that nobody has costs the same, so that the time does not tell who has one.
        var right = Passwords.Check(request.Password, account?.PasswordLine ?? Passwords.Nobodys);
        if (account is null || !right)
            return TypedResults.Json(new Failure("wrong_email_or_password"),
                ShopJson.Default.Failure, statusCode: StatusCodes.Status401Unauthorized);
        return TypedResults.Ok(await sessions.Begin(new(account.Id, account.Name, request.Email)));
    }

    public static async Task<NoContent> Logout(HttpRequest request, Sessions sessions)
    {
        await sessions.End(SessionHandler.TokenOf(request)!);
        return TypedResults.NoContent();
    }

    public static Ok<Customer> Me(ClaimsPrincipal user) => TypedResults.Ok(user.ToCustomer());

    public static async Task<Ok<ProductPage>> Products(int category, long? after, Store store)
    {
        Require(category >= 1 && after is null or >= 0 and <= LargestId);
        return TypedResults.Ok(await store.ListProducts(category, after ?? 0));
    }

    public static async Task<Results<Ok<Product>, NotFound>> Product(long id, Store store)
    {
        Require(id is >= 1 and <= LargestId);
        return await store.FindProduct(id) is { } product
            ? TypedResults.Ok(product) : TypedResults.NotFound();
    }

    public static async Task<Results<Created<Order>, JsonHttpResult<Failure>>> PlaceOrder(
        OrderRequest request, ClaimsPrincipal user, Store store)
    {
        Require(request.Lines.Count is >= 1 and <= 10);
        foreach (var line in request.Lines)
            Require(line is { ProductId: >= 1 and <= LargestId, Quantity: >= 1 and <= 100 });
        Require(request.Lines.DistinctBy(line => line.ProductId).Count() == request.Lines.Count);

        return await store.PlaceOrder(user.CustomerId(), request.Lines) is { } order
            ? TypedResults.Created($"/orders/{order.Id}", order)
            : TypedResults.Json(new Failure("not_available"), ShopJson.Default.Failure,
                statusCode: StatusCodes.Status409Conflict);
    }

    public static async Task<Ok<OrderList>> Orders(ClaimsPrincipal user, Store store) =>
        TypedResults.Ok(await store.ListOrders(user.CustomerId()));

    public static async Task<Results<Ok<Order>, NotFound>> Order(
        long id, ClaimsPrincipal user, Store store)
    {
        Require(id is >= 1 and <= LargestId);
        return await store.FindOrder(id, user.CustomerId()) is { } order
            ? TypedResults.Ok(order) : TypedResults.NotFound();
    }

    static void Require(bool holds)
    {
        if (!holds)
            throw new BadHttpRequestException("A value is outside its range.");
    }
}

/// <summary>Gives every answer that failed and has no body yet the contract's.</summary>
public static class Failures
{
    public static int StatusOf(Exception exception) => exception switch
    {
        BadHttpRequestException bad => bad.StatusCode,
        NpgsqlException => StatusCodes.Status503ServiceUnavailable,
        _ => StatusCodes.Status500InternalServerError,
    };

    public static Task Write(HttpContext context) => context.Response.WriteAsJsonAsync(
        new Failure(context.Response.StatusCode switch
        {
            StatusCodes.Status400BadRequest => "bad_request",
            StatusCodes.Status401Unauthorized => "not_signed_in",
            StatusCodes.Status404NotFound => "not_found",
            StatusCodes.Status413PayloadTooLarge => "too_large",
            StatusCodes.Status503ServiceUnavailable => "busy",
            _ => "failed",
        }), ShopJson.Default.Failure);
}
