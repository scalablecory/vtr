// Copyright (c) .NET Foundation. All rights reserved.
// Licensed under the Apache License, Version 2.0 (../LICENSES.md).
//
// TechEmpower's tests (benchmarks/suite/techempower.md) as the project's own entry of ASP.NET Core
// has them: frameworks/CSharp/aspnetcore/src/Minimal of TechEmpower/FrameworkBenchmarks at
// 57d92fbec6f8fd7431bc77326dd0484e60c96e20. Changed for vtr's benchmark suite: its ports, limits
// and failures, reads that go out together, updates that lock their rows, and /cached-queries,
// which that entry does not have.
using System.Globalization;
using System.Net;
using System.Security.Authentication;
using System.Security.Cryptography.X509Certificates;
using System.Text.Encodings.Web;
using System.Text.Unicode;
using Microsoft.AspNetCore.Server.Kestrel.Core;
using Microsoft.AspNetCore.Server.Kestrel.Https;
using Npgsql;
using TechEmpower;

// The entry's image sets these, and the runtime reads them before this program could. Who starts
// it has them from environment.json.
foreach (var (name, value) in new[]
    {
        ("DOTNET_GCDynamicAdaptationMode", "0"),
        ("DOTNET_ReadyToRun", "0"),
        ("DOTNET_HillClimbing_Disable", "1"),
    })
    if (Environment.GetEnvironmentVariable(name) != value)
        throw new InvalidOperationException($"start it with {name}={value} in its environment");

var builder = WebApplication.CreateBuilder(args);
var settings = builder.Configuration;
var postgres = Endpoint("postgres");
using var certificate = settings["listen-tls"] is null ? null : Certificate();

builder.Logging.ClearProviders();
// Windows takes more than 200 only by winsock's SOMAXCONN_HINT, which is the negative number.
builder.WebHost.UseSockets(sockets => sockets.Backlog = OperatingSystem.IsWindows() ? -4096 : 4096);
builder.WebHost.UseQuic(quic => quic.Backlog = 4096);
builder.WebHost.ConfigureKestrel(kestrel =>
{
    kestrel.AllowSynchronousIO = true;
    kestrel.Limits.KeepAliveTimeout = TimeSpan.FromSeconds(120);
    kestrel.Limits.MaxRequestBodySize = 16 * 1024;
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
});

// The entry's own but for two things. A statement is prepared at its first use instead of its
// fifth. And there is no multiplexing: with it some requests were never answered (techempower.md,
// "The programs"). No connection is reset between two requests, as with multiplexing.
var db = new Db(new NpgsqlConnectionStringBuilder(
    "SSL Mode=Disable;Enlist=false;Max Auto Prepare=4;Auto Prepare Min Usages=1;"
    + "No Reset On Close=true")
{
    Host = postgres.Address.ToString(),
    Port = postgres.Port,
    Username = "shop",
    Password = "shop",
    Database = "shop",
    MaxPoolSize = settings.GetValue("connections", 18),
}.ConnectionString);
var worlds = new CachedWorlds(db);
await worlds.Fill();
builder.Services.AddSingleton(db);
builder.Services.AddSingleton(worlds);

var app = builder.Build();

app.UseExceptionHandler(new ExceptionHandlerOptions
{
    StatusCodeSelector = exception => exception is NpgsqlException
        ? StatusCodes.Status503ServiceUnavailable : StatusCodes.Status500InternalServerError,
    ExceptionHandler = context => context.Response.WriteAsJsonAsync(new
    {
        error = context.Response.StatusCode == StatusCodes.Status503ServiceUnavailable
            ? "busy" : "failed",
    }),
});

app.MapGet("/plaintext", () => "Hello, World!");

app.MapGet("/json", () => new { message = "Hello, World!" });

app.MapGet("/db", async (Db db) => await db.LoadSingleQueryRow());

var htmlEncoder = CreateHtmlEncoder();

app.MapGet("/fortunes", async (Db db) =>
{
    var fortunes = await db.LoadFortunesRows();
    var result = Results.Extensions.RazorSlice<TechEmpower.Slices.Fortunes, List<Fortune>>(fortunes);
    result.HtmlEncoder = htmlEncoder;
    return result;
});

app.MapGet("/queries", async (Db db, string? queries) =>
    await db.LoadMultipleQueriesRows(Count(queries)));

app.MapGet("/updates", async (Db db, string? queries) =>
    await db.LoadMultipleUpdatesRows(Count(queries)));

app.MapGet("/cached-queries", (CachedWorlds worlds, string? count) => worlds.Load(Count(count)));

app.MapFallback(() => Results.Json(new { error = "not_found" }, statusCode: 404));

app.Run();

static HtmlEncoder CreateHtmlEncoder()
{
    var settings = new TextEncoderSettings(
        UnicodeRanges.BasicLatin, UnicodeRanges.Katakana, UnicodeRanges.Hiragana);
    settings.AllowCharacter('\u2014'); // the long dash
    return HtmlEncoder.Create(settings);
}

// From 1 to 500; what is no number counts as 1.
static int Count(string? text)
{
    if (long.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture,
            out var number))
        return (int)Math.Clamp(number, 1, 500);
    var isTooLargeForLong = !string.IsNullOrEmpty(text) && text.All(char.IsAsciiDigit);
    return isTooLargeForLong ? 500 : 1;
}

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
