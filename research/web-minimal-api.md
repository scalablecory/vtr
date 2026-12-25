# A minimal API for vtr: routing, binding and a one-screen bootable server

What ASP.NET Core's minimal APIs and controllers are, what other compiled-language web
frameworks do in their place, what a vtr server takes today, and a design for vtr's
version: a compile-time route table with typed parameter binding over `http`, a
one-screen "hello world" REST server, and the one command that turns that file into a
bootable VM image. Written for phase 12d's `web` item
([plan/phase-12d-application-libraries.md](../plan/phase-12d-application-libraries.md)).

- **Observed:** 2026-12-13. vtr at 62f611b3 (this branch's base), then merged with main
  at d5a11dd7. Phase 13h's "Caller-specified arenas" text was read there; the `http` it
  describes has not landed. `route_table_probe.cpp` was rebuilt against the merged
  headers. The images measured were built in the
  main checkout's `build/kvm-x86_64` and `build/qemu-aarch64` on 2026-12-13 (16:22 and
  16:28 local), from a tree at or near 62f611b3. QEMU 11.1.4 (the pinned build,
  `qemu_run.qemu_binary`), OVMF as `qemu_run.py` passes it. Other projects, pinned:
  dotnet/aspnetcore tag v10.0.0 (7387de91234d3ef751fa50b3d1bfede4130213ff); Drogon
  916186315117b39e15e5a98231b702dd9a64f32c; Crow db8e5339f9cd72d46d85b3b46cf115014a439835;
  oatpp f83d648fd82dc222ef88aabbafb68efbd7d7bf50; Boost.Beast boost-1.93.0
  (94fc9398f64bf049195e0d9ec5be8a7602c660fb); Boost.URL boost-1.93.0
  (3940acdb76ac3ad525aab7bb530477fa916e0ff7); Pistache
  ddf06c2fab8d8efeb7b33561117b9de8e5e55f5c (0.5.18.20261115); userver
  042bec1ddbb9c669a33e87ee63ecdd6b279e0d32 (3.4-rc); axum
  ad697e7a04ae95ea4f25b47189c3b368d3ac683b (0.8.9) with matchit v0.9.2
  (4b5a2c356022f544187d6e67325d8e98dd7f11ca); actix-web tag actix-web-v4.23.1
  (bf750d891e8813a314c550b03aedad5f2f7ad132); Go master
  8b66a5f5102d116d51deb9fcf0619e908ec192ac (src/net/http only). The Microsoft Learn
  pages were read 2026-12-13; they show "updated" 2026-12-03 (the web-api page and the
  ASP.NET Core 8.0 release notes 2026-12-02).
- **Sources:**
  - ASP.NET Core docs (learn.microsoft.com/en-us/aspnet/core/): fundamentals/minimal-apis,
    .../minimal-apis/route-handlers, .../parameter-binding ("Binding Precedence",
    "Binding failures"), .../responses, .../min-api-filters, fundamentals/routing,
    fundamentals/openapi/aspnetcore-openapi, fundamentals/native-aot,
    fundamentals/aot/request-delegate-generator/rdg, web-api/, and the 8.0 release notes.
  - dotnet/aspnetcore at v10.0.0: src/Http/Http.Extensions/src/RequestDelegateFactory.cs
    (37-38, 699-931, 1398-1423, 2694-2701); src/Http/Routing/src/Matching/DfaMatcher.cs
    (32-232), DefaultEndpointSelector.cs (56-105), DfaMatcherBuilder.cs (67, 544-579),
    JumpTableBuilder.cs (58-98); src/Http/Routing/src/RouteEndpointDataSource.cs
    (296, 309-335); src/Http/Http.Results/src/ResultsOfT.Generated.cs (24, 65-71);
    src/Http/Http.Extensions/gen/Microsoft.AspNetCore.Http.RequestDelegateGenerator/RequestDelegateGenerator.cs
    (18-23, 64); src/Mvc/Mvc.Core/src/Infrastructure/ModelStateInvalidFilter.cs (17-19,
    74); src/OpenApi/src/Extensions/OpenApiEndpointConventionBuilderExtensions.cs (33,
    53); src/ProjectTemplates/Web.ProjectTemplates/content/EmptyWeb-CSharp/Program.cs.
  - The other projects' files and lines are cited in section 3 where they are used.
  - vtr: `libraries/net/http/README.md`, `libraries/net/http/include/vtr/http/server.hpp`
    (`request`, `response_fields`, `response`, the `handler` concept, `serve`),
    `libraries/net/http/tests/http_hello_server.cpp`, `examples/web-app/` (`uefi.cpp`, `app.hpp`,
    `linux_sockets.cpp`, `native.hpp`), `cmake/vtr-native.cmake` (`vtr_uefi_image`,
    `vtr_image`, `vtr_qemu_test`), `tools/image-builder/`,
    `tools/test-runner/qemu_run.py`, `platforms/x86_64-uefi/README.md`,
    allocators' arena.hpp (now `libraries/core/arena/include/vtr/arena/arena.hpp`,
    decision 0114), `plan/rules.md`
    ("Coroutine frames"), `.claude/rules/code.md` (one call site per awaited callee),
    phase 13h's "Caller-specified arenas" sub-item, phases 12d, 13g, 13i and 13j.
- **Reproduced:** in part.
  - The route table probe is
    [web-minimal-api/route_table_probe.cpp](web-minimal-api/route_table_probe.cpp). It is
    built and run with `tools/probe.py research/web-minimal-api/route_table_probe.cpp
    --cxx clang` (or `--cxx gcc`), against the live headers, on GCC 14 and Clang 20.
    Its code sizes were read with `nm -C -S` on build/probe/route_table_probe.
  - The generated dispatcher is
    [web-minimal-api/route_gen.hpp](web-minimal-api/route_gen.hpp). Its comparison
    with a hand-written dispatcher for the same twelve routes is
    [web-minimal-api/route_trie_probe.cpp](web-minimal-api/route_trie_probe.cpp), run
    the same way. `-DAMBIGUOUS_CAPTURE` and `-DAMBIGUOUS_HEADER` give the compile
    errors, and `-DLITERAL_BESIDE_CAPTURE` shows literal precedence.
    [web-minimal-api/dispatch_size.py](web-minimal-api/dispatch_size.py) sums each
    side's code. [web-minimal-api/scale.py](web-minimal-api/scale.py) measures the
    compile cost at 10, 50 and 200 routes. The timings ran at load 17 to 23 and are
    noisy: a quiet-machine benchmark is an open gap (section 4).
  - Boot times: `web_app_uefi.img` copied to the scratchpad and booted three times, each
    with `qemu_run.py --netdev user,id=n0,hostfwd=tcp:127.0.0.1:PORT-:80 --expect
    'ready: '`, while a loop sent `curl` to the forwarded port every 50 ms. This was on
    the 8-core development machine at load average 15.7 to 18.4 (other sessions'
    builds), so the firmware times are inflated. Repeat on a quiet machine before
    quoting them as vtr's.
  - Everything else was read, not run.

## 1. The answer in brief

There is no vtr version yet. Today the closest thing is a hand-written `http::handler`,
whose `operator()` compares `rq.path()` and `rq.method()` (`examples/web-app/app.hpp`).
Around it sits a composition root of about 450 lines that finds the NIC, seeds entropy
and runs DHCP.

The design proposed here, in four parts:

1. **Routing:** `web::routes<web::get<"/todos/{id}", get_todo>, ...>`.
   - **Generated dispatch.** Constant evaluation over the declared routes generates the
     dispatch code a person would write by hand: a trie over path segments, literals
     compared by length then bytes, captures parsed in place, then the method, then
     header predicates. Header predicates cover Host, Content-Type, Accept and custom
     headers; the names are known at compile time and the request's fields are read
     once.
   - **Ambiguity is a compile error,** with two exceptions decided by the owner: a
     literal segment takes precedence over a capture, and routes that differ only by
     Accept form a negotiated group. Otherwise two routes that can match one request
     do not build: two captures in one position, or overlapping header predicates.
   - **Handlers and binding.** A handler is a plain function or a named coroutine
     function. Its parameter types say where each argument comes from: path captures
     in order, `web::query<"name", T>`, the application's state by reference, the
     request, and the request's arena. Later `web::json<T>` binds the body.
   - **Measured.** The probe's generated dispatcher agrees with a hand-written one on
     32 requests. Its code is 9 to 25% larger, and its speed is the same (Clang 20) or
     up to about 15% slower (GCC 14), at a load that makes those timings approximate.
2. **Results:** a handler returns `web::result<T>`, a text body, or a status.
   Dispatch makes no allocation and erases no types; percent-decoded text goes into
   the per-request arena that the composition supplies.
3. **The hello world:** about 30 lines.
4. **The image:** `vtr_app(NAME hello SOURCES hello.cpp DEPS web)` builds a Linux
   process in a hosted preset and a bootable ESP image in `kvm-x86_64`. DHCP, entropy
   and the serial console come wired by a host header that the user does not see.
   A proposed tools/run.py boots it (`run.py hello`) with port 8080 forwarded.

The first response comes 10 to 12 s after launch on a loaded machine. That time is
OVMF (4 to 6 s) plus the DHCP address's RFC 5227 conflict probe (about 5.5 s), not
vtr's code (11 ms).

## 2. What a vtr server takes today

### The handler API

`http` has two handler kinds, chosen at compile time (`libraries/net/http/README.md`):

- **Buffered:** `void operator()(const request&, response&)`. The whole body sits in the
  connection buffer.
- **Streaming:** `task<void> stream(const request_head&, auto& body, auto& out)`.

`request` exposes `method()`, `target()`, `path()` (the target up to `?`), `body` and
`trailers()`. Nothing parses the query string or percent-decodes; the README lists no
URI parsing.

`response` exposes `status`, `content_type`, `add_field` (at most 8 extra fields),
`use(prepared_view)` for compile-time prepared headers (decision 0028), and `write` /
`write_number` into a 4 KiB pool buffer whose first 512 bytes hold the head. The
`http::handler` concept is just "callable with `(const request&, response&)`"
(`server.hpp`).

The web app's handler (`examples/web-app/app.hpp`, `handler::operator()`) does by hand
what a router does:

- 405 with `Allow: GET, HEAD` for known methods and 501 for the rest;
- `/stats` behind an `if constexpr`;
- 404 for any path but `/`.

### Lines a working server takes

| Build | Files a user writes | Lines |
|---|---|---|
| Linux, io_uring sockets, one handler, no routing | `libraries/net/http/tests/http_hello_server.cpp` | 48 |
| Linux web app (mDNS, discard, chargen, stats) | `linux_sockets.cpp` + `linux_common.hpp` + `app.hpp` + `report.hpp` + `bulk.hpp` | 861 |
| UEFI image (NIC on PCI, MSI-X, DHCP, mDNS, entropy, console) | `uefi.cpp` + `native.hpp` + `report_net.hpp` + `app.hpp` + `report.hpp` + `bulk.hpp` | 1,188 |

`hello.cpp` is the honest minimum on Linux. It contains:

- two fixed buffer pools;
- a ring, a clock and an executor;
- a listener;
- a config, stats and a cancel source;
- `exec::run(ex, http::serve(*l, ex, ex, conn_pool, resp_pool, h, cfg, stats, 48, stop), ring)`.

On UEFI nothing smaller exists. `uefi.cpp` must do all of the following before the
first request:

- seed `random::generator` from `platform::entropy` (RDSEED or RDRAND, RNDR on AArch64);
- find the NIC on PCI, map BAR0 and wire MSI-X to an `exec::interrupt_source`;
- size eight buffer pools and the TCP memory;
- build `net::stack`;
- bind the DHCP and mDNS sockets;
- run `dhcp::client` with a host that applies the lease;
- print the address to the serial console.

None of that is HTTP or application code. It is the same in every networked image,
and it is what the "host" in section 5 absorbs.

### From source to a booted VM

`vtr_uefi_image(NAME n SOURCES ... DEPS ...)` (`cmake/vtr-native.cmake`) links the ELF
with `tools/image-builder/uefi.ld`. `elf2efi.py` turns it into a PE32+ `.efi`, and
`mkesp.sh` puts that in a FAT ESP as `EFI/BOOT/BOOTX64.EFI` (`BOOTAA64.EFI` on AArch64),
written as `n.img`. `vtr_image` picks the UEFI, kernel or MCU form for the preset.

`qemu_run.py --image n.img --netdev ...` boots it. It finds the pinned QEMU
(`qemu_binary`), copies the OVMF variables and stops the guest on `--expect` or
`--timeout`. It has no mode that keeps serving until interrupted, and no host-forward
default.

So a user today:

1. writes a 450-line composition root;
2. adds a CMake target;
3. runs `cmake --preset kvm-x86_64` and builds the target;
4. writes a `qemu_run.py` command line with a netdev of their own.

The image is 8 MiB because the ESP is fixed-size.

### Measured: sizes and boot time

Image sizes in the existing build trees (bytes, `stat`):

| Image | `.efi` | Notes |
|---|---|---|
| `web_app_uefi` (x86-64) | 304,640 | virtio-net, DHCP, mDNS, HTTP, telemetry; `.elf` 3,397,968 with debug info; `.img` 8,388,608 |
| `web_app_uefi` (AArch64) | 281,088 | the same composition |
| `web_app_uefi_tls` (x86-64) | 587,776 | adds TLS 1.3 |
| `mq_http_uefi` (x86-64) | 228,864 | multiqueue virtio-net, static address, no DHCP or mDNS |
| `freestanding_link_probe` (x86-64) | 96,256 | the link probe |
| `boot_smoke` (x86-64) | 2,048 | the do-nothing image |

A routed hello world would land near `web_app_uefi` without mDNS, an estimate of 230 to
300 KB.

Boot of `web_app_uefi.img` on QEMU/KVM with user networking (three runs, at load 15.7
to 18.4; times are from QEMU's start, as the image logs them, and from launch for the
first response):

| Stage | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| OVMF until the image starts | 3,941 ms | 4,293 ms | 6,142 ms |
| vtr platform (TSC calibration, ExitBootServices, setup) | 8.0 ms | 12.3 ms | 8.1 ms |
| DHCP address (after the NIC is up) | 9,319 ms | 9,469 ms | 11,257 ms |
| first `200` through the forward, from launch | 10.14 s | 10.09 s | 11.83 s |
| mDNS name ready (`ready:`) | 12,250 ms | 12,312 ms | 14,055 ms |

An earlier set of three boots without the forward gave the same shape: firmware 3.8 to
5.0 s, address at 9.99 to 11.17 s, ready at 12.8 to 14.1 s.

The 5.3 to 5.6 s from link-up to the address is mostly the RFC 5227 2.1.1 probe the
DHCP client runs before using a lease (`libraries/net/dhcp/README.md`):

- a random wait of up to 1 s;
- three ARP probes 1 to 2 s apart;
- 2 s for late answers.

The 2.8 s from address to `ready:` is mDNS probing and announcing.

HTTP answers before mDNS is ready: the first 200 came 0.8 s after the address. The
image's own code is not the bottleneck. The levers are the firmware (section 5) and the
address probe, which vtr follows as specified and which this document does not propose
to cut.

## 3. Prior art

### ASP.NET Core minimal APIs

**Declaring routes.** The six-line `dotnet new web` template
(EmptyWeb-CSharp/Program.cs) has four statements: `CreateBuilder`, `Build`,
`MapGet("/", () => "Hello World!")` and `Run`. `MapGet`, `MapPost`, `MapPut`,
`MapDelete` and `MapMethods` take a route template and any delegate: a lambda, a local
function, or an instance or static method, synchronous or asynchronous
(minimal-apis/route-handlers).

**Templates** (fundamentals/routing):

- `{id}`, `{id?}`, `{id=1}`, and the catch-alls `{*slug}` and `{**slug}`;
- constraints such as `{id:int}`, `min`, `range`, `regex` and others.

A failed constraint is a 404, and the page says not to use constraints for input
validation. Precedence:

1. more segments first;
2. a literal before a parameter;
3. a constrained parameter before an unconstrained one;
4. a catch-all last.

Two routes of equal priority are an ambiguous-match exception at request time.

**Binding.** The precedence is documented ("Binding Precedence") and is the order of
`RequestDelegateFactory.CreateArgument` (RequestDelegateFactory.cs:699-931):

1. explicit attributes (`[FromRoute]`, `[FromQuery]`, `[FromHeader]`, `[FromBody]`,
   `[FromForm]`, `[FromServices]`, `[AsParameters]`);
2. special types (`HttpContext`, `HttpRequest`, `CancellationToken`, ...);
3. a static `BindAsync`;
4. `string` or a static `TryParse`: from the route if the name is in the template, else
   from the query;
5. a registered service;
6. otherwise the body, as JSON through System.Text.Json, which cannot be changed.

Body inference is off for GET, DELETE, HEAD, OPTIONS, TRACE and CONNECT
(RouteEndpointDataSource.cs:296, 309-335).

Binding failures ("Binding failures"):

| Failure | Status |
|---|---|
| `TryParse` fails | 400 |
| `BindAsync` returns null | 400 |
| `BindAsync` throws | 500 |
| JSON does not deserialize | 400 |
| Not a JSON content type | 415 (RequestDelegateFactory.cs:1398-1423) |

`RouteHandlerOptions.ThrowOnBadRequest` defaults to `IsDevelopment`: in development the
`BadHttpRequestException` reaches the exception page, elsewhere it is a plain 400.

**Results** (minimal-apis/responses):

- a `string` is written as text/plain, any other `T` as JSON, and an `IResult` is
  executed;
- `Results.Ok(...)` and the rest return `IResult`. `TypedResults.Ok(...)` returns
  concrete types that carry OpenAPI response metadata;
- a handler with several outcomes declares `Results<Ok<Todo>, NotFound>`. This
  is a union of 2 to 6 cases (ResultsOfT.Generated.cs:24) that converts implicitly from
  each case, forwards each case's metadata (65-71), and makes returning an undeclared
  type a compile error;
- `Problem` and `ValidationProblem` write RFC 9457 problem details.

**Groups, filters, OpenAPI:**

- `MapGroup(prefix)` nests and applies its filters and metadata to every endpoint in it.
- `IEndpointFilter.InvokeAsync(context, next)` wraps the handler. Code before `next`
  runs first in, first out; code after it runs first in, last out
  (minimal-apis/min-api-filters).
- `AddOpenApi()` / `MapOpenApi()` (built in since .NET 9) emit OpenAPI 3.1 in .NET 10
  and work with Native AOT. `WithOpenApi` is obsolete in v10.0.0
  (OpenApiEndpointConventionBuilderExtensions.cs:33, 53).

**Dispatch.** The matcher is a DFA over path segments (DfaMatcher.cs:32-206):

1. It tokenizes the path into a stack-allocated span.
2. It follows one transition per segment.
3. A single candidate with no policies and no route values is chosen at once.
4. Otherwise it captures values and checks constraints per candidate.
5. The lowest score wins; a tie throws (DefaultEndpointSelector.cs:56-105).

Transitions use jump tables (JumpTableBuilder.cs:58-98):

- a dictionary at 100 entries and over;
- below that, an IL-emitted trie where dynamic code is allowed;
- otherwise a linear search up to 10 entries, then a dictionary.

**Binding code** is made in one of two ways:

- **At run time:** `RequestDelegateFactory` compiles expression trees and is marked
  `RequiresDynamicCode` (RequestDelegateFactory.cs:37-38, 480-485).
- **At build time, for Native AOT:** the Request Delegate Generator, an incremental
  source generator (RequestDelegateGenerator.cs:18-23), emits the binding code and
  redirects each `Map*` call to it with C# 12 interceptors (`[InterceptsLocation]`,
  line 64).

That second route is the precedent for vtr's design: the binding is generated per
route at compile time, and nothing is reflected at run time.

**Size and licence.** The only official size found is about 8.5 MB for a Native AOT
hello app on .NET 8 Preview 7 (the 8.0 release notes). The `webapiaot` template's size
is not stated. Licence: MIT.

### ASP.NET Core controllers

- A class derives from `ControllerBase` and is marked `[ApiController]` and
  `[Route("[controller]")]`. Its actions carry `[HttpGet("{id}")]` and return
  `ActionResult<T>` (web-api/).
- `[ApiController]` makes attribute routing required. It infers binding sources:
  - a complex type from the body;
  - a name in the template from the route;
  - the rest from the query.
- A model-state error gets an automatic 400 with `ValidationProblemDetails`
  (ModelStateInvalidFilter.cs:17-19, 74).
- Controllers are not supported under Native AOT (fundamentals/native-aot).

The grouping is what matters for vtr: a class whose members are the handlers and whose
fields are their state, under one route prefix.

### Other compiled-language frameworks

| Project (licence) | Routes declared | Binding and types | Errors and responses | Dispatch cost |
|---|---|---|---|---|
| Drogon (MIT) | controller macros (`METHOD_ADD`, `ADD_METHOD_TO`), or `registerHandler(pattern, callable, methods)` (lib/inc/drogon/HttpController.h:28-35, HttpAppFramework.h:535) | captures and query collected into a `std::vector<std::string>`, converted per argument type by `HttpBinder` (stringstream fallback; HttpBinder.h:73-153, 280-310) | callback with `HttpResponsePtr`; a bad parameter is a caught `std::invalid_argument`, 400; router 404 and 405 | lower-cased path copy, `unordered_map` for fixed paths, else a linear scan of `std::regex_match` (HttpControllersRouter.cc:600-647); `shared_ptr` plus virtual handlers |
| Crow (BSD-3-Clause) | `CROW_ROUTE(app, "/x/<int>")`: a constexpr tag encodes the parameter types (include/crow/app.h:70, utility.h:219-231) | path only, typed by the tag; a wrong handler signature fails to compile by type mismatch (routing.h:1242-1252) | return a string, code or `json::wvalue`; a non-matching `<int>` is a 404; wrong method 405 (routing.h:1490-1502) | one trie per method, children scanned linearly with backtracking, per-call `std::vector`s; handler in `std::function` (routing.h:758, 896-1041) |
| oatpp (Apache-2.0) | `ENDPOINT(METHOD, PATH, NAME, PATH(T, id), QUERY(...), BODY_DTO(...))` in an `ApiController` (codegen/api_controller/base_define.hpp:402) | macros per source; DTOs declared with `DTO_FIELD` and mapped by an ObjectMapper | returns `shared_ptr<OutgoingResponse>`; a bad parameter throws `HttpError` 400 (base_define.hpp:74-170) | per method a `std::list` of patterns scanned linearly, an `unordered_map` of matches per attempt (url/mapping/Router.hpp:114-145) |
| Boost.Beast (BSL-1.0) | no router: "not a client or server" (doc/qbk/01_intro/_intro.qbk:31-33) | - | - | - |
| Boost.URL `example/router` (BSL-1.0) | `router<T>::insert("/user/{id}", value)` (example/router/router.hpp:67-69) | string views in fixed match storage (`matches_storage<20>`) | `find` returns `T const*`, null on no match, `noexcept` | segment tree with a fixed precedence (literal, unique, optional, plus, star); no per-request allocation; value type-erased |
| Pistache (Apache-2.0) | `Routes::Get(router, "/value/:name", bind(...))` (include/pistache/router.h:335) | `request.param(":name").as<T>()` through `istringstream`; a bad cast throws | `writer.send(code, body)`; an escaping exception is a 500 with `what()` as the body (src/common/http.cc:1362-1368) | per-method segment tree with hashed children of `shared_ptr` nodes; a vector of owned strings per request |
| userver (Apache-2.0) | a handler component class; path and methods in the YAML static config | untyped `GetPathArg` / `GetArg` strings | errors thrown as typed exceptions mapped to statuses (handlers/exceptions.hpp:28-46) | `unordered_map` for fixed paths under a shared lock, then a `std::map` tree of wildcards; virtual handlers |
| axum (MIT; matchit MIT AND BSD-3-Clause) | `Router::new().route("/{id}", get(handler))` with plain `async fn` | extractors: every argument but the last implements `FromRequestParts`, the last may take the body (`FromRequest`) (axum/src/handler/mod.rs:225-245); typed by serde (`Path<T>`, `Query<T>`, `Json<T>`) | return `impl IntoResponse`; a failed extractor answers with its `Rejection`: Path parse 400, missing JSON content type 415, JSON data error 422 (extract/rejection.rs:11-85) | matchit radix trie (src/tree.rs:13-32), up to 3 parameters inline; each route a cloned `Arc<BoxCloneSyncService>`, each call a `Pin<Box<dyn Future>>` |
| actix-web (MIT OR Apache-2.0) | `#[get("/hello/{name}")]` or `web::resource(...).route(web::get().to(f))` | `FromRequest` extractors (actix-web/src/extract.rs:67-79), serde-typed | `Responder`; a failed `Path` is 404 by default (src/types/path.rs:113-118) | a `Vec` of resource patterns scanned linearly, dynamic ones compiled to `Regex` (actix-router/src/router.rs:49-60); boxed services |
| Go net/http `ServeMux` (BSD-3-Clause) | `mux.HandleFunc("GET /b/{bucket}/o/{obj...}", f)`: method, host and path in one pattern (src/net/http/server.go:2699-2744) | `r.PathValue(name)`, an unescaped string; nothing typed | handlers write to `ResponseWriter`; 405 with `Allow` when another method matches, else 404 (server.go:2939-2948); the most specific pattern wins, conflicts panic at registration | a decision tree by host, method and segment (routing_tree.go:24-39), children a slice up to 8 then a map |

Smallest documented hello worlds:

| Project | Hello world | Lines |
|---|---|---|
| Crow | README | 12 |
| actix-web | README | 16 |
| axum | its examples/hello-world | 24 |
| Pistache | README handler, no router | 14 |
| Drogon | `registerHandler` fragment / README `main()` with no route | 12 / 13 |
| oatpp | step-by-step tutorial (read through a summarizing fetch, not line by line) | 58 |
| userver | tutorial, six files | 103 |

### What carries over, and what does not

- **Pattern syntax.** Every framework settled on `{name}` captures (Crow's `<int>` and
  Pistache's `:name` are the exceptions). Go puts the method in the pattern string
  ("GET /todos/{id}"), which also reads well as a C++ template argument.
- **Types come from the handler's signature**, not the pattern: axum and actix through
  extractor types, ASP.NET through parameter types, Crow through a constexpr tag
  checked against the signature. Only Crow checks at compile time, and it still erases
  the handler into `std::function`.
- **Rejections are statuses.**
  - A value that does not convert: 400 in ASP.NET and axum, 404 in actix (and in Crow,
    as "no match").
  - A failed route constraint: 404 in ASP.NET.
  - A wrong method: 405 with `Allow` in Go, Crow, Drogon and Pistache.
  - JSON: wrong content type 415, malformed 400.
- **Typed union results** (`Results<Ok<T>, NotFound>`) give both a compile-time check
  and the data for OpenAPI. That is the ASP.NET feature most worth copying, and C++
  can do it without a source generator.
- **Not carried over:**
  - run-time registration;
  - per-request allocation of match vectors and strings (Drogon, Crow, Pistache,
    userver, axum's boxed future);
  - regex matching (Drogon, actix);
  - exceptions as the routing error path (oatpp, Pistache, userver);
  - dependency injection by reflection.
- **What vtr cannot copy from axum/ASP.NET until C++26 reflection** (P2996, not in
  GCC 14 or Clang 20): parameter names. Binding is therefore by position and by wrapper
  type, as axum's `Path<(A, B)>` tuple is. JSON field names need a declaration.

## 4. The design for vtr

### Where it sits

The routing layer is the core of phase 12d's `web` item. It is a library over `http`,
`allocators` and (for coroutine handlers) `coro`, and stays usable without an executor,
TCP or `uring`, as `http` is.

Its own pieces are separate targets, as the item says: routing; JSON binding once
`json` exists; OpenAPI. Each costs nothing when not used.

### Routes are types

`web::get<"/todos/{id}", get_todo>` is a type: a string template argument and a handler
template argument (a function pointer, a member-function pointer, or a captureless
lambda). `web::routes<R...>` is the table; it satisfies `http::handler` and holds a
pointer to the application's state and nothing else.

The pattern is parsed at compile time (probe: `gen::parse`). These are compile errors,
not requests that fail:

- a malformed pattern;
- a capture count or type that does not match the handler's parameters;
- **two routes that can match the same request,** apart from the two rules below.

**Literals take precedence over captures** (the owner, 2026-12-13). This is what
ASP.NET, matchit and any hand-written router do. `GET /users/me` beside `GET
/users/{name}` needs no annotation: the trie tries the literal first. A request that
the literal's routes do not take falls through to the capture's routes. For example, a
deeper path, another method, or a failed header predicate falls through. This is
ASP.NET's behaviour, where the method is a policy over all candidates. matchit's
path-only lookup differs: there the literal's path wins and a wrong method is a 405.

The probe, built with `-DLITERAL_BESIDE_CAPTURE`, shows this:

| Request | Outcome |
|---|---|
| `GET /users/me` | the literal route |
| `PUT /users/me` | 405 (both routes are GET) |
| `GET /users/ada` | the capture |

**Routes that differ only by Accept** form a negotiated group (the owner, 2026-12-13).
This is the one overlap allowed between routes; "Matching on headers and query" below
has the rule.

Every other overlap is an error. Two routes are ambiguous when all of these hold:

- they have the same method and the same number of segments;
- every segment pair overlaps: two equal literals, or two captures of any types (u32
  and str both take digits);
- no header predicate tells them apart (the same header required with different
  values; Accept aside, as above).

The probe checks this. `route_gen.hpp`'s `ambiguous` runs over every pair, and the
error names the two route indices:

| Added route | Conflicts with | Error |
|---|---|---|
| `GET /users/{id:u32}` | `GET /users/{name:str}` (digits are a string too) | `8UL == 12UL` |
| `GET /items` with `x-api-version: 2` | `GET /items` with `accept: application/json` (a request can carry both headers) | `9UL == 12UL` |

The order of declaration does not matter. Precedence (literal, then each capture type)
is fixed by the trie, and the check leaves no other choice to make.

### Binding

Binding follows the handler's parameter types, in this order:

1. **The application state,** `T&` for a `T` given to `run`. This is the only
   "service": vtr has no container. Several state objects are allowed, told apart by
   type. A controller's state is its own object (`this`).
2. **`web::arena&`:** the request's arena, for a handler that allocates. It is the
   arena that phase 13h's "Caller-specified arenas" gives every request: the
   composition passes an `alloc::arena_source` to `http::serve` (a `default_arenas`
   sized from the limits when it gives none), each request draws one before its head is
   parsed, and a handler reaches it as `http::request::arena()` (an `alloc::arena_ref`).
3. **`const http::request&`:** the escape hatch (fields, raw target, body).
4. **Path captures, in order:** a parameter of an integer type, `bool`,
   `std::string_view`, or a type with a `from_text` customization point.
   - Each capture type has two parts. Its **syntax** is checked during matching (u32:
     1 to 10 digits; str: non-empty) and enters the ambiguity check. Its
     **conversion** runs once the route is chosen: `std::from_chars` on the whole
     segment, where an overflow is a 400.
   - The type comes from the handler's signature. A pattern may also annotate it
     (`{id:u32}`, as the trie probe does and as Crow does), and a mismatch with the
     signature is a compile error.
5. **`web::query<"name", T, default>`:** the first occurrence of `name` in the query,
   percent-decoded, converted as a capture; absent or invalid gives the default.
   `web::required_query<"name", T>` makes absent or invalid a 400 instead.
6. **`web::json<T>`, after 12d's `json`:** the body, parsed into `T` with strings
   borrowed from the request buffer or unescaped into the arena. It is allowed only on
   methods with content (as ASP.NET's inference) and only as the last parameter (as
   axum's `FromRequest`).

A `string_view` bound from the path or query points into the request when it has no
escape. With an escape, it points into the arena, decoded there (RFC 3986 2.1).
Either way it is valid for the request's life, which the caller chose by choosing the
arena source. A handler that keeps a value past the request copies it into its state.
That is the one ownership rule a user must know, and the type says it: `string_view`
is borrowed.

### Matching on headers and query

A route can require header values, besides its method and path:
`web::get<"/items", items_json, web::header<"accept", "application/json", 406>>`, or
`web::header<"x-api-version", "2">`. The probe implements header predicates:
`gen::header<Name, Value, FailStatus>`.

**Kinds.** Each kind of predicate is one type with its own comparison:

- `header<N, V>`: equal values;
- `content_type<V>`: the media type before any `;`, compared without case;
- `accepts<V>`: membership in the Accept list (RFC 9110 12.5.1);
- `host<V>`: reads `request_head::host`, which the parser has already extracted, so it
  needs no field scan.

The probe has only exact `header` and a media-type comparison for content-type; the
other kinds are planned.

**Order of tests:**

1. the path, through the trie;
2. the method, at the leaf (this gives 405 with `Allow` for free);
3. the predicates, in declaration order.

A route whose path and method match but whose predicate fails sets that predicate's
failure status: 415 for a content-type, 406 for an accept, 404 by default. That status
is the answer unless another route matches.

**Cost.** The router collects, at compile time, the distinct header names any
predicate tests. Before matching, it reads the request's fields once and keeps the
first value of each of those names. Each comparison is by length, then by bytes
without case, against a constant. A router whose routes have no predicate compiles no
field loop at all (`if constexpr (header_names.size > 0)`). The hand-written twin does
the same with a `switch` on the name's length.

**Query predicates** (`web::query_is<"format", "json">`) work the same way: their names
are known at compile time and are read in one pass over the query string. The probe
does not implement them.

**Exclusivity.** For the ambiguity check, two routes are told apart only by the same
header with different required values.

Accept is the exception. `Accept: */*` satisfies every media type, so two routes that
differ only by Accept are not exclusive. They are what RFC 9110 calls proactive
negotiation, and RFC 9110 12.5.1 defines how to choose: the highest q-value, then the
more specific media range. The owner decided (2026-12-13):

- a route set that differs only by `accepts<...>` is allowed, as one negotiated group;
- the generator emits one negotiation over the group's media types;
- this is the one place where two routes may match one request, and the RFC decides
  between them.

The probe's `GET /items` pair uses exact equality on Accept and does not negotiate.

### Rejections

| Case | Status |
|---|---|
| A capture that has the syntax but does not convert (u32 overflow), a required query that does not convert, or a bad escape | 400 (ASP.NET, axum) |
| A segment without the capture's syntax (`/todos/x` for `{id:u32}`) | no match, so 404 unless another route matches (ASP.NET's constraints, actix) |
| No route matches the path | 404 |
| Path and method match, a header predicate fails | the predicate's status: 415, 406, or 404 |
| The path matches with other methods only | 405, `Allow` built at compile time from the routes sharing the pattern (Go, Crow) |
| HEAD without a HEAD route | runs GET; the server already drops the body |
| An arena that cannot hold a decoded value | 500 (a server limit, not the client's fault; the default arena holds a decoded copy of the whole target, so it happens only with a smaller source) |
| JSON, later | 415 without `application/json`, 400 when malformed, 413 when the arena cannot hold it, 422 when well-formed but not a `T` (axum's split; ASP.NET uses 400 for both) |

The router writes these through one function each, in plain (non-coroutine) code.

### Results

A handler returns one of:

- `std::string_view`: text/plain, 200.
- A `T` with a JSON description: application/json, 200.
- `web::status{404}` or a named helper (`web::not_found()`).
- `web::result<T, Errors...>`: `T` (200, or `web::created(...)` with Location) or one
  of the declared error statuses. This is the analogue of ASP.NET's
  `Results<Ok<T>, NotFound>`: the declared cases are what OpenAPI lists, and returning
  an undeclared status does not compile.

A plain `web::result<T>` allows any status for brevity, as `Results.*` does. It is a
discriminant plus a `T`, not a `std::variant`: no heap, and small (pay-for-use).

The body is written straight into the response buffer: text with `write`, JSON with
12d's writer. Nothing is built in memory first, and nothing outlives the handler but
the response buffer.

Problem details (RFC 9457) are an opt-in result type. They are not the default, since
they cost a JSON writer.

### Errors and exceptions

Today the error paths are values, and the router never throws. Phase 13j moves vtr to
exceptions. Its draft taxonomy (`research/exceptions-api-conventions.md`, layer 5) keeps
"a malformed request is a 400" and stream-level outcomes as values. Routing is in the
same position:

- a 404 or a failed conversion is an expected outcome at line rate, not an exception;
- after 13j, a handler may still throw: the router catches at its boundary, answers
  500, and counts it, as the connection loop does for writes to a reset peer;
- a `web::http_error{status}` that a handler throws on purpose, as oatpp's `HttpError`
  and userver's handler exceptions do, is a question for 13j's E1 decision record, not
  for this design.

### Handlers: functions, lambdas, coroutines

- **Plain functions** are the default, and the hello world uses only them. The router
  calls a buffered `http::handler`, so a table of plain handlers instantiates no
  coroutine code at all.
- **Captureless lambdas** are allowed as plain handlers: `web::get<"/ping", [] { return
  "pong"; }>`. A lambda written as a template argument cannot capture: the template
  argument must be a constant, so a capture is a compile error. The ownership rule
  (CLAUDE.md: "named coroutine functions, not capturing lambdas") is about a coroutine
  lambda whose captures die with the closure while its frame lives on; that cannot
  happen here.
- **Coroutine handlers must be named functions:** `vtr::task<web::result<todo>>
  load(store&, std::uint32_t id)`. A coroutine lambda is refused by the router with a
  `static_assert` (its type names a closure whose call operator is a coroutine). This
  is not because a captureless one would dangle; it keeps the rule a single sentence
  and keeps frames named in the frame budget tool (`tools/frames/frames.py`).
- **What coroutine handlers need from `http`:** a third handler kind, "buffered
  coroutine": `task<void> operator()(const request&, response&)`, the whole body
  buffered as for a plain handler. The streaming kind is too much for a JSON API, and
  the plain kind cannot suspend.
- **Frames:** the router awaits the chosen route at one call site (the switch picks the
  route and returns its `task`, then one `co_await`). Clang elides a callee frame once
  per call site (`.claude/rules/code.md`), so a fold of `co_await`s would copy every
  handler's frame into the router's. Handler frames take the request's arena through
  `std::allocator_arg`, so they live and die with the request. A frame holds only the
  bound values (views and scalars), never a buffer, as `plan/rules.md` ("Coroutine
  frames") requires.
- **Choosing the form:** the router uses the coroutine handler form only when some
  route's handler returns a `task`. A table of plain handlers pays for none of it.

### Controllers and groups

A controller is a struct whose data members are its state and whose member functions
are its handlers. A member type lists its routes under a prefix:
`web::group<"/todos", web::get<"", &todos::list>, web::get<"/{id}", &todos::get>>`.

- `run` takes the controller object; each member handler is called on it.
- Groups nest, and their prefixes join at compile time.
- A group carries filters, like ASP.NET's `MapGroup(...).AddEndpointFilter(...)`.

A filter is a type with `before(const request&, response&) -> bool` (false: the
response is already made, skip the handler) and an optional `after`. Filters fold in
order at compile time, before in order and after in reverse (ASP.NET's order). Only the
routes that list a filter pay for it.

### Generated dispatch, against hand-written

The owner's direction (2026-12-13, through the lead): "use constexpr to build
compile-time routing equivalent to a hand-written high-performance one", routing on
headers and URL. `route_gen.hpp` is a working probe of that.

**What it generates.** Constant evaluation over the routes' parsed patterns yields:

- the distinct literals at each depth;
- the routes left after each choice, as a 256-bit mask;
- the routes that end at each node;
- the header names any predicate tests.

Each trie node is a function template instantiated on its depth and its mask
(`node<D, M>`). Its body is a fold:

1. the segment against each literal (`seg == "todos"`: a length compare, then bytes
   against a constant);
2. then each capture type's syntax, parsed in place on the segment;
3. at the end of the path, the routes ending there: the method, then the predicates.

A literal that matches but finds nothing below falls through to the captures. That is
the only backtracking, one level deep at a time, and the ambiguity check guarantees at
most one route matches.

**What it does not have:**

- no registration at run time;
- no table in memory (the patterns are folded into the code);
- no allocation, no type erasure, no indirect call;
- no regex.

Captures are views into the target, kept in an array of up to 8 on the stack and
converted when the route is chosen.

**The comparison** (`route_trie_probe.cpp`). Twelve routes, written once for the
generator and once by hand (nested `if`s on segments, a `switch` on header-name
length), call the same out-of-line handlers. They cover:

- the root;
- a collection with GET, and POST requiring a JSON content type;
- a literal beside a u32 capture (`/todos/stats`, `/todos/{id:u32}`);
- three methods on one path;
- a four-segment path with two captures;
- a str capture;
- two routes told apart by Accept;
- one gated by `x-api-version`.

Both dispatchers give the same status and `Allow` set for all 32 requests in the list:

- matches;
- 404s, including a trailing slash and a non-numeric id;
- 405s with their `Allow` sets;
- 415, 406;
- 400 on u32 overflow.

Code size of each dispatcher, everything but the handlers (`dispatch_size.py`, from
`nm -C -S`):

| Compiler and flags | Generated | By hand | Generated / by hand |
|---|---|---|---|
| GCC 14 `-O2` | 3,362 B | 3,072 B | 1.09 |
| GCC 14 `-O2 -Os` | 2,536 B | 2,133 B | 1.19 |
| Clang 20 `-O2` | 4,791 B | 3,825 B | 1.25 |
| Clang 20 `-O2 -Os` | 3,366 B | 2,680 B | 1.26 |

Neither side has a static initializer.

Time per request over the 32-request list: the best of 15 rounds of 20,000 passes,
three passes alternating the two dispatchers. The machine was at load 17 to 23, so
these are approximate:

| Compiler | Generated (ns/request) | By hand (ns/request) |
|---|---|---|
| Clang 20 `-O2`, first run | 61.7 to 67.2 | 63.9 to 66.4 |
| Clang 20 `-O2`, second run | 65.3 to 80.3 | 66.8 to 75.6 |
| GCC 14 `-O2`, first run | 85.0 to 90.0 | 72.7 to 75.6 |
| GCC 14 `-O2`, second run | 83.1 to 98.2 | 73.3 to 79.3 |

So the generated dispatcher is as fast as the hand-written one with Clang (the
difference is within the noise), and about 10 to 20% slower with GCC. Its code is 9 to
26% larger.

Likely causes, not yet confirmed by reading the assembly:

- each ending route compares the method string again, where the hand-written code
  compares it once per method;
- the field loop folds over every predicate name with a case-blind compare, where the
  hand-written one switches on the length first;
- the `allow` bookkeeping runs on every method mismatch.

Each has a generator-side fix:

- intern the method once per request into its bit;
- group header names by length into a `switch`;
- gather `Allow` only when nothing matched.

"Equivalent to hand-written" therefore holds for Clang and is within reach for GCC.
Two gaps remain open:

- the benchmark on a quiet machine;
- a `vtr_benchmark` in the routing library comparing the two, as the hot-path rule
  requires. It must be rerun after those fixes.

**Compile-time cost** (`scale.py`): N routes in groups of four shapes under distinct
first literals, at load 20 to 23:

| Routes | GCC 14 compile | GCC `.text` | Clang 20 compile | Clang `.text` | Least `-ftemplate-depth` that compiles (GCC / Clang) |
|---|---|---|---|---|---|
| 10 | 1.06 s | 3,232 B | 1.74 s | 3,823 B | 28 / 24 |
| 50 | 4.06 s | 14,523 B | 4.28 s | 18,503 B | 28 / 24 |
| 200 | 18.6 s | 20,123 B | 31.4 s | 73,617 B | 28 / 24 |

Notes on the table:

- **Template depth is shallow and constant.** Recursion is one level per path segment
  (at most 8). The 24 to 28 comes from libstdc++'s `<type_traits>` and `<tuple>`
  beneath the folds, not from the route count. Both compilers' defaults (900, 1024)
  are far above it.
- **The compile time grows faster than linearly.** Each node rescans every route to
  find its literals and masks. Each node's mangled name carries a 256-bit mask and,
  through the router type, every route's pattern.
- **Clang's step limit.** The first run of 200 routes with Clang failed: it hit the
  constant evaluator's step limit (2^20) in the quadratic ambiguity check.
  Testing segment overlap before comparing method strings brought it under the limit.
- **GCC 14 at 200 routes stops inlining** (20 KB against Clang's 74 KB).

The fix for the compile time is to build the trie once, as one constexpr array of
nodes (each node: its literals, children and ending routes), and instantiate the node
functions on a node index. That makes each node's work a lookup and its name short.
Then measure again. 200 routes is far past any vtr image, and the web app has 4, but a
compile time that grows faster than linearly belongs in the library's README.

### The first probe: binding and the arena

The first probe ([web-minimal-api/route_table_probe.cpp](web-minimal-api/route_table_probe.cpp))
is a plain linear fold over the routes, written to show binding over the live
`http::request` and `response` types and the arena. It covers five routes:

- `GET /`;
- `GET /todos` with a query parameter;
- `GET /todos/{id}`, which returns JSON through a stand-in writer;
- `GET /hello/{name}`, which percent-decodes into the arena and builds its greeting
  there;
- a captureless lambda.

The probe's run gives:

- `/todos/2`: 200 with JSON;
- `/todos/9`: 404 from the handler;
- `/todos/x`: 400. This probe has no capture syntax, so every failed conversion is a
  400. The design and the second probe make it a 404, because the segment does not
  have the capture's syntax;
- `/hello/caf%C3%A9`: "Hello, café!";
- `/hello/bad%2`: 400;
- `POST /todos/2`: 405 with GET allowed;
- `/nothing`: 404.

It compiles under `-fno-exceptions -fno-rtti` and links no `operator new` and no
`__cxa_throw`.

Its router and route functions (the matchers, binders and dispatch, with the handlers
inlined into them) take this much code:

| Compiler | `-O2` | `-O2 -fno-exceptions -fno-rtti` |
|---|---|---|
| Clang 20 | 2,315 B (7 functions) | 2,328 B |
| GCC 14 | 4,342 B (6 functions) | 4,310 B |

That is about 0.5 to 0.9 KB per route at `-O2`, measured with `nm -C -S` over the
`web::` symbols. A shared matcher over the constexpr segment arrays (one instantiation,
not one per route) would cut it. Dispatch time was not measured: the machine was at
load 15 to 18. A benchmark against the web app's hand-written `if` chain is part of the
plan below.

### OpenAPI (later, optional)

The route types hold everything an OpenAPI 3.1 document needs:

- the method;
- the path, with `{name}` already in OpenAPI's syntax;
- the parameters, from the handler's types and the pattern's names;
- the responses, from `web::result<T, Errors...>`;
- the schemas, from the JSON descriptions.

A `constexpr` function can build the document as a static byte array, as `prepare` does
for headers (decision 0028), and `web::openapi<api>` serves it at `/openapi.json`. An
image that does not name it contains none of it.

## 5. The hello world, twice

Neither compiles yet. Everything under `vtr::web` and `vtr::json`, and `vtr_app`, is
proposed. What exists is `std::` and the language.

### Minimal style (34 lines)

```cpp
// hello.cpp: a REST API that builds as a Linux process or a bootable VM image.
#include <vtr/web/app.hpp> // proposed: web (routing), json, the host's run()

namespace web = vtr::web;

struct todo {
  std::uint32_t id;
  std::string_view title;
  bool done;
  static constexpr auto json = vtr::json::fields("id", &todo::id, "title", &todo::title,
                                                 "done", &todo::done); // proposed (12d json)
};

struct store {
  todo items[3] = {{1, "boot", true}, {2, "serve", true}, {3, "ship", false}};
};

std::string_view hello() { return "Hello from vtr!\n"; }

std::span<const todo> list(store& db, web::query<"limit", std::uint32_t, 3> limit) {
  return std::span(db.items).first(std::min<std::size_t>(limit.value, 3));
}

web::result<todo> find(store& db, std::uint32_t id) {
  for (const todo& t : db.items)
    if (t.id == id)
      return t;
  return web::not_found();
}

using api = web::routes<web::get<"/", hello>, web::get<"/todos", list>,
                        web::get<"/todos/{id}", find>>;

int vtr::platform::app_main() { return web::run<api>(store{}); } // section 6
```

`run` keeps the state for the server's life, in static storage rather than in a
coroutine frame.

A span of `T` with a JSON description is written as a JSON array.

The arena is invisible here:

- `find` returns a `todo` whose `title` points into `store`;
- the response is written into the response buffer;
- no capture in these routes has an escape, so nothing is decoded into the arena.

A handler that needs the arena names it, `std::string_view greet(web::arena& a,
std::string_view name)`, as the probe's `greet` does. So does a `web::json<T>` body,
whose unescaped strings go into it. In every case the arena is the one the composition
supplied to the server, or the default sized from `max_head`; `web::run` passes no
source, so the default is used.

### Controller style (35 lines)

```cpp
#include <vtr/web/app.hpp> // proposed

namespace web = vtr::web;

struct todo {
  std::uint32_t id;
  std::string_view title;
  bool done;
  static constexpr auto json = vtr::json::fields("id", &todo::id, "title", &todo::title,
                                                 "done", &todo::done);
};

struct todos { // the controller: its state, its handlers and its routes together
  todo items[3] = {{1, "boot", true}, {2, "serve", true}, {3, "ship", false}};

  std::span<const todo> list() const { return items; }
  web::result<todo, web::not_found_t> get(std::uint32_t id) const {
    for (const todo& t : items)
      if (t.id == id)
        return t;
    return web::not_found();
  }
  web::result<todo, web::not_found_t> finish(std::uint32_t id) {
    for (todo& t : items)
      if (t.id == id)
        return t.done = true, t;
    return web::not_found();
  }

  using routes = web::group<"/todos", web::get<"", &todos::list>,
                            web::get<"/{id}", &todos::get>,
                            web::post<"/{id}/done", &todos::finish>>;
};

int vtr::platform::app_main() { return web::run<todos::routes>(todos{}); }
```

Several controllers combine as `web::run<web::routes<todos::routes, users::routes>>(todos{},
users{})`: each member handler is called on the object of its class.

`web::result<todo, web::not_found_t>` declares the outcomes, as `Results<Ok<Todo>,
NotFound>` does. A later `web::openapi` reads them.

A coroutine handler looks like a plain one with `vtr::task<...>` around the result
type, and must be a named function (section 4).

**Header predicates.** A route with one reads like this:

```cpp
web::post<"", &todos::add, web::content_type<"application/json">>
```

`add` takes a `web::json<new_todo>`, so this route needs 12d's `json`. Neither draft
uses a predicate: both stay within what routing alone provides.

**Ambiguity.** Both drafts pass the check. In the minimal draft, `/todos` and
`/todos/{id}` differ in depth. In the controller draft, `/todos/{id}` and
`/todos/{id}/done` differ in depth too.

## 6. The insta-bootable image

### One CMake call, one command

A new `vtr_app(NAME hello SOURCES hello.cpp DEPS web)` builds the file for the preset
in use:

- **A hosted preset** (`linux-gcc`, `linux-clang`): a Linux process on io_uring sockets.
  The port comes from `--port` (default 8080), and the response carries a `Date` field
  (the host has a wall clock).
- **`kvm-x86_64` or `qemu-aarch64`:** a UEFI image, through `vtr_image`, with the same
  outputs as today: `.elf`, `.efi`, an `.img` ESP.
- **Later** (phase 13g): a GPT-wrapped disk, VHDX for Hyper-V and fixed VHD for Azure,
  from the same target, once 13g's writer exists. qcow2 is not needed: QEMU boots the
  raw ESP.

The entry point is the one the platforms already call, `vtr::platform::app_main()`
(`platforms/x86_64-uefi/README.md`). A hosted "platform" (proposed: a linux-host
composition in `platforms/`) provides a `main(argc, argv)` that parses the host options
and calls it. This keeps the user's file identical across builds. C++ forbids a program
from calling `main` itself, which rules out the alternative of a user `main` that the
image's entry calls.

`web::run<api>(state)` is declared in a host header with one path, `<vtr/web/app.hpp>`,
and each host supplies its own body. `<vtr/platform/platform.hpp>` resolves the same way
today (decision 0036). The host header is composition code, so it lives under
`platforms/`, and `libraries/` never names it: the dependency direction holds.

A new tools/run.py, run as `run.py hello`:

1. configures and builds `kvm-x86_64` if needed;
2. boots `hello.img` with `qemu_run.py`, using user networking and
   `hostfwd=tcp:127.0.0.1:8080-:80`, with no timeout;
3. prints the serial console and "curl http://127.0.0.1:8080/".

It stops the guest on Ctrl-C. It needs `qemu_run.py` to gain a serve mode (no
`--expect`, no timeout, and a host-forward option). The CMake equivalent is a
`hello_run` target.

### What the host wires without the user

What the x86_64-uefi host does, from today's `uefi.cpp`, behind `run`:

- seeds `random::generator` from `platform::entropy` (RDSEED or RDRAND, RNDR on
  AArch64), and refuses to start without it. Secrets and seeds come from entropy, and
  the config has no default for them;
- finds virtio-net on PCI. The NIC is chosen at compile time (decision 0060), virtio by
  default, and e1000e or igb by a `vtr_app` option;
- maps BAR0, wires MSI-X to the executor's interrupt source and builds `net::stack`;
- runs `dhcp::client` (RFC 5227 probe included);
- serves `api` on port 80 with `http::serve`;
- prints the boot line, the address and each 5xx to the serial console;
- uses the buffer pools and frame pools sized as the web app's, and the server's
  default arena source;
- pays nothing for mDNS (a `vtr_app(... MDNS name)` option), `/stats`, TLS or a
  static address unless they are asked for.

### Speed

From the measurements in section 2:

- **About 40% is firmware.** OVMF takes 4 to 6 s of the 10 to 12 s to the first
  response, at this load.
- **About half is the address probe:** link-up to address is about 5.5 s.
- **vtr's platform and stack** take tens of milliseconds.

Two ways to shorten it that keep to the RFCs:

- **Boot without OVMF.** For x86-64, a PVH or Linux-boot-protocol entry that QEMU's
  `-kernel` (and microVM monitors) load directly, as the `aarch64-kernel` profile
  already does for AArch64 (decision 0050). This is a lead: the PVH entry's
  requirements and QEMU's microvm machine are not yet checked against their sources,
  and it belongs in 13g's research.
- **A static address for the forward-only case.** Slirp always gives 10.0.2.15. This
  still probes: RFC 5227 2.1 applies to manually configured addresses too, so it saves
  only DHCP's exchange, under 0.1 s here. It is not worth an option for speed.

The demo's honest claim today is "boots and answers in about 10 s on QEMU/KVM, most of
it firmware and the RFC 5227 probe". That should be re-measured on a quiet machine with
`tools/perf/lock.py` before it goes in a README.

## 7. What it would take

In order, with sizes (S: a day or less of work for one worker; M: a few days; L: a
week or more; estimates) and dependencies:

1. **(S, 13h, done) Caller-specified arenas in `http`** (phase 13h's sub-item): a
   request's arena, reachable from `request` (`request::arena()`, an `alloc::arena_ref`).
   Routing binds `web::arena&` to it. The probe still uses a stack `span_arena` in its
   plain `operator()`.
2. **(S to M, 12d `web`) URI parsing and normalization** (12d's existing sub-item, RFC
   3986): percent-decoding, query splitting and path normalization as a public API,
   fuzzed. Routing uses it, never its own decoder.
3. **(L, 12d `web`) Routing core.**

   What it contains:
   - patterns and the generated trie, built once as a constexpr node array;
   - the ambiguity check;
   - a trailing catch-all capture (`{path...}`, as Go's), which static files need and
     the probe lacks. It is tried after literals and single captures, as in Go and
     ASP.NET. A catch-all beside a capture at the same position is an ambiguity, or
     gets its own rank: this is to be decided with the item;
   - binding of state, arena, request, captures and query;
   - header and query predicates, with Accept as a negotiated group;
   - results (text, status, `web::result`), with 400, 404, 405 and `Allow`, 406, 415,
     and HEAD;
   - groups and member-function handlers (controllers).

   Gates:
   - a `vtr_fuzz` target over the path, query and header matching;
   - a footprint gate (a composition without `web` has none of it);
   - a `vtr_benchmark` against a hand-written dispatcher for the same routes, as
     `route_trie_probe.cpp` has, on both compilers and on a quiet machine. This closes
     the measurement gap in section 4;
   - compile-time numbers at 10, 50 and 200 routes in the README;
   - a test for every rejection;
   - a compile-failure test for each ambiguity kind.

   Depends on 1 and 2. It was M before the owner's direction on generated dispatch and
   header matching. The generator, the negotiated Accept group and the
   compile-failure tests make it L.
4. **(L, compositions) The host and `vtr_app`:**
   - a linux-host composition (io_uring);
   - a host header in x86_64-uefi and aarch64-uefi, absorbing `uefi.cpp`'s setup;
   - a simulated host running the same app file in ctest with fixed seeds and link
     faults (every composition has a twin);
   - `vtr_app` in `cmake/vtr-native.cmake`;
   - the hello example in a new examples/hello-web/ with a QEMU test that sends a
     request (as `m1_test.py` does) and records the boot time.

   The web app can then be rewritten on the router as a check that nothing is lost.
   Depends on 3 for the example; the host itself only on today's `http`.
5. **(S, tools) A new tools/run.py and a serve mode in `qemu_run.py`** (no timeout, host
   forward). Independent; can land first.
6. **(M, `http` then `web`) Coroutine handlers:** the buffered-coroutine handler kind in
   `http`, its frames budget in `libraries/net/http/tests/frames.json`; the router's one-await dispatch
   with frames from the request arena.
7. **(M, after 12d `json`) JSON binding:**
   - `json::fields` descriptions;
   - the `web::json<T>` parameter (415, 400, 413, 422);
   - JSON results and spans of them;
   - the hello world's `todo` with a real writer.
8. **(S to M) Filters on routes and groups** (compile-time chain, before and after).
9. **(M, optional) `web::openapi`:** the document built at compile time from the route
   types.
10. **(S, research, 13g) Direct boot without OVMF on x86-64** (PVH), measured against
    OVMF's 4 to 6 s.
11. **(after 13j's E1) The handler exception boundary:** what the router does with a
    thrown exception, and whether `web::http_error` exists.

**Where it sits.** Items 2, 3 and 6 to 9 are the `web` item of 12d, ahead of its static
files: those want routing (a static-file route is a catch-all, `"/static/{path...}"`).
Item 4 is composition work in `platforms/` and `examples/`, beside phase 13h's
workability items. Item 5 is a 13h tool item. 13i's heap is not needed: nothing here
allocates outside the arena and the pools.

**Before 12d?** Phase 13j precedes 12d so that 12d is written exception-first.

- Items 4 and 5 (the host, `vtr_app`, the run command) could come before 12d, in 13h,
  even with today's hand-written handler. The one-screen image then works with
  `if (rq.path() == ...)` in about 20 lines, and the router slots in later.
- Item 3 has a value-only error surface (rejections are statuses, and 13j's taxonomy
  keeps request outcomes as values), so converting it later would be small. It too
  could come before 12d, after item 1.
- JSON (item 7) cannot come before 12d's `json`.

## 8. Changes this research suggests

These are for the lead and the owner. No plan file is changed here.

- Phase 12d, `web`:
  - add the routing core (item 3), coroutine handlers (item 6), JSON binding (7),
    filters (8) and OpenAPI (9) as sub-items, with the URI item (2) first and routing
    before static files;
  - give the item a one-screen hello world as its acceptance example: built as a Linux
    process and as an image, booted on QEMU in ctest, a request answered.
- Phase 13h:
  - the host composition and `vtr_app` (item 4);
  - a new tools/run.py with `qemu_run.py`'s serve mode (item 5).
- Phase 13g: a research note on direct boot without OVMF on x86-64 (item 10).
- Phase 13j's E1: decide the handler exception boundary in `web` (item 11).
- `http`: the buffered-coroutine handler kind (item 6's first half). Its own sub-item
  under 12d or 13h, wherever `http`'s next change is planned.

The two questions this note raised were decided by the owner on 2026-12-13 (section
4, "Routes are types"):

- a literal segment takes precedence over a capture;
- routes that differ only by Accept form a negotiated group.
