using System.Text.Json.Serialization;

namespace Shop;

public record LoginRequest(string Email, string Password);
public record LoginAnswer(string Token, DateTime ExpiresAt);
public record Customer(long Id, string Name, string Email);
public record ProductSummary(long Id, string Name, int PriceCents, int Stock);
public record ProductPage(IReadOnlyList<ProductSummary> Products, long? Next);
public record Product(long Id, string Name, string Description, int PriceCents, int Stock);
public record OrderLineRequest(long ProductId, int Quantity);
public record OrderRequest(IReadOnlyList<OrderLineRequest> Lines);
public record OrderSummary(long Id, DateTime PlacedAt, long TotalCents);
public record OrderList(IReadOnlyList<OrderSummary> Orders);
public record OrderLine(long ProductId, string Name, int Quantity, int PriceCents);
public record Order(long Id, DateTime PlacedAt, long TotalCents, IReadOnlyList<OrderLine> Lines);
public record Failure(string Error);
public record ClientCounters(int? Open, long? Behind, long? Waited, long? WaitedNs);
public record CountersAnswer(ClientCounters Postgres, ClientCounters Memcached, long[] BusyNs);

[JsonSourceGenerationOptions(PropertyNamingPolicy = JsonKnownNamingPolicy.SnakeCaseLower)]
[JsonSerializable(typeof(LoginRequest))]
[JsonSerializable(typeof(LoginAnswer))]
[JsonSerializable(typeof(Customer))]
[JsonSerializable(typeof(ProductPage))]
[JsonSerializable(typeof(Product))]
[JsonSerializable(typeof(OrderRequest))]
[JsonSerializable(typeof(OrderList))]
[JsonSerializable(typeof(Order))]
[JsonSerializable(typeof(Failure))]
[JsonSerializable(typeof(CountersAnswer))]
[JsonSerializable(typeof(Greeting))]
[JsonSerializable(typeof(World[]))]
public partial class ShopJson : JsonSerializerContext;
