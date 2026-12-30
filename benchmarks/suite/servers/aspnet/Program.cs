// The shop of benchmarks/suite/contract.md on ASP.NET Core: minimal APIs on Kestrel, Npgsql,
// EnyimMemcachedCore and NSec.
using System.Net;
using System.Security.Authentication;
using System.Security.Cryptography.X509Certificates;
using System.Text.Encodings.Web;
using System.Text.Unicode;
using Enyim.Caching.Memcached;
using Microsoft.AspNetCore.Diagnostics;
using Microsoft.AspNetCore.Server.Kestrel.Core;
using Microsoft.AspNetCore.Server.Kestrel.Https;
using Npgsql;
using Shop;
using BadHttpRequestException = Microsoft.AspNetCore.Http.BadHttpRequestException;

var builder = WebApplication.CreateBuilder(args);
var settings = builder.Configuration;
var postgres = Endpoint("postgres");
var memcached = Endpoint("memcached");
using var certificate = settings["listen-tls"] is null ? null : Certificate();

builder.Logging.SetMinimumLevel(LogLevel.Warning);
// On a full server it calls each look-up that found no free connection an error.
builder.Logging.AddFilter("Enyim", LogLevel.Critical);
// Windows takes more than 200 only by winsock's SOMAXCONN_HINT, which is the negative number.
builder.WebHost.UseSockets(sockets => sockets.Backlog = OperatingSystem.IsWindows() ? -4096 : 4096);
builder.WebHost.UseQuic(quic => quic.Backlog = 4096);
builder.WebHost.ConfigureKestrel(kestrel =>
{
    kestrel.Listen(Endpoint("listen"));
    if (settings["listen-h2c"] is not null)
        kestrel.Listen(Endpoint("listen-h2c"), listen => listen.Protocols = HttpProtocols.Http2);
    if (certificate is not null)
        kestrel.Listen(Endpoint("listen-tls"), listen =>
        {
            listen.Protocols = HttpProtocols.Http1AndHttp2AndHttp3; // HTTP/3 needs MsQuic
            listen.UseHttps(new HttpsConnectionAdapterOptions
            {
                ServerCertificate = certificate,
                SslProtocols = SslProtocols.Tls13,
            });
        });
    kestrel.Limits.MaxRequestBodySize = 16 * 1024;
    kestrel.Limits.KeepAliveTimeout = TimeSpan.FromSeconds(120);
});

builder.Services.ConfigureHttpJsonOptions(json =>
{
    json.SerializerOptions.TypeInfoResolver = ShopJson.Default;
    json.SerializerOptions.PropertyNamingPolicy = System.Text.Json.JsonNamingPolicy.SnakeCaseLower;
    json.SerializerOptions.Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping;
    // The web defaults take "5" for a number and "Email" for "email".
    json.SerializerOptions.NumberHandling = System.Text.Json.Serialization.JsonNumberHandling.Strict;
    json.SerializerOptions.PropertyNameCaseInsensitive = false;
    json.SerializerOptions.RespectNullableAnnotations = true;
    json.SerializerOptions.RespectRequiredConstructorParameters = true;
});
// What cannot be bound is then an exception in every environment, and answered below.
builder.Services.Configure<RouteHandlerOptions>(routes => routes.ThrowOnBadRequest = true);

builder.Services.AddSingleton(new NpgsqlSlimDataSourceBuilder(new NpgsqlConnectionStringBuilder
{
    Host = postgres.Address.ToString(),
    Port = postgres.Port,
    Username = "shop",
    Password = "shop",
    Database = "shop",
    MaxPoolSize = settings.GetValue("connections", 100),
    MaxAutoPrepare = 20,
    AutoPrepareMinUsages = 1,
    NoResetOnClose = true, // no request changes a connection's settings
    Enlist = false, // there is no TransactionScope to look for
}.ConnectionString).EnableArrays().Build());
builder.Services.AddSingleton<Store>();

builder.Services.AddSingleton<ITranscoder, TextTranscoder>();
builder.Services.AddEnyimMemcached(options =>
{
    options.AddServer(memcached.Address.ToString(), memcached.Port);
    // Its defaults, 100 connections and 100 ms to wait for one, make a burst miss. The time to
    // connect stays its own, 10 s: after a few that run out it leaves memcached alone for
    // seconds, and on a full server they would. Sessions waits for less.
    // The time to read is a little shorter, since the time to connect bounds the whole answer
    // too: if that ran out first, a connection that still owes an answer would go back to the
    // pool, and the next one to read could get another customer's session.
    options.SocketPool = new()
    {
        MaxPoolSize = 1000,
        QueueTimeout = Sessions.Patience,
        ReceiveTimeout = TimeSpan.FromSeconds(9),
    };
});
builder.Services.AddSingleton<Sessions>();
builder.Services.AddSingleton<Passwords>();

// AddAuthentication would add data protection for cookies, which the shop has none of, and that
// writes a key into the user's home.
builder.Services.AddAuthenticationCore(options =>
{
    options.DefaultScheme = SessionHandler.Name;
    options.AddScheme<SessionHandler>(SessionHandler.Name, null);
});
// Pages are UTF-8, so only what HTML itself uses is escaped.
builder.Services.AddWebEncoders(encoders => encoders.TextEncoderSettings = new(UnicodeRanges.All));
builder.Services.AddAuthorization();
builder.Services.AddSingleton<CachedWorlds>();

var app = builder.Build();

app.UseStatusCodePages(context => Failures.Write(context.HttpContext));
app.UseExceptionHandler(new ExceptionHandlerOptions
{
    AllowStatusCode404Response = true,
    StatusCodeSelector = Failures.StatusOf,
    SuppressDiagnosticsCallback = context => context.Exception is BadHttpRequestException,
    ExceptionHandler = Failures.Write,
});
app.UseAuthentication();
app.UseAuthorization();

app.MapPost("/login", Calls.Login);
app.MapGet("/counters", (Store store) => store.Counters());
TechEmpower.Map(app);

var signedIn = app.MapGroup("").RequireAuthorization();
signedIn.MapPost("/logout", Calls.Logout);
signedIn.MapGet("/me", Calls.Me);
signedIn.MapGet("/products", Calls.Products);
signedIn.MapGet("/products/{id}", Calls.Product);
signedIn.MapPost("/orders", Calls.PlaceOrder);
signedIn.MapGet("/orders", Calls.Orders);
signedIn.MapGet("/orders/{id}", Calls.Order);

app.Run();

IPEndPoint Endpoint(string name) => IPEndPoint.Parse(
    settings[name] ?? throw new ArgumentException($"--{name} ADDRESS:PORT is missing"));
string File(string name) =>
    settings[name] ?? throw new ArgumentException($"--{name} FILE is missing");

// Windows' TLS takes no key that is only in memory. So the key goes, as Kestrel does it for a PEM
// file of its configuration, into a file of the user's, which goes with the certificate.
X509Certificate2 Certificate()
{
    var read = X509Certificate2.CreateFromPemFile(File("certificate"), File("key"));
    if (!OperatingSystem.IsWindows())
        return read;
    using (read)
        return X509CertificateLoader.LoadPkcs12(read.Export(X509ContentType.Pkcs12), null);
}
