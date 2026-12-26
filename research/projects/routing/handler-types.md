# Web handlers as types that carry their own route

Today, `examples/hello-web/hello.cpp` (three of its 19 routes):

```cpp
web::html dashboard() {
  return {hello_web::dashboard};
}

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

// ... 60 lines later
using api = web::routes<
  web::get<"/", dashboard, web::accepts<"text/html">>,
  web::get<"/items/{id}", find>,
  web::get<"/metrics", web::metrics_json>
>;
```

With handler types:

```cpp
struct dashboard : web::get<"/", web::accepts<"text/html">> {
  static web::html operator()() { return {hello_web::dashboard}; }
};

struct find : web::get<"/items/{id}"> {
  static web::result<item, web::not_found_t> operator()(store& db, std::uint32_t id) {
    if (id < db.count)
      return db.items[id];
    return web::not_found();
  }
};

// ... 60 lines later
using api = web::routes<
  dashboard,
  find,
  web::get<"/metrics", web::metrics_json>
>;
```

It is the same `web::get`, moved from the table to the first line of the handler. Both
kinds stand in one table, and the compiler prints the table's paths when asked (section
3).

- **Observed:** 2026-12-26, vtr at cbbd0acbe. GCC 16's page as last modified 2026-09-20;
  Clang's status page as read on 2026-12-26 (it shows no date).
- **Sources:** the files named below; GCC 16's changes
  (https://gcc.gnu.org/gcc-16/changes.html, "C++26"); Clang's C++ status
  (https://clang.llvm.org/cxx_status.html, the C++26 table); P3394R4, "Annotations for
  Reflection" (https://wg21.link/p3394r4).
- **Reproduced:** yes, on 2026-12-26 with GCC 14.2.0 and Clang 20.1.2 (Ryzen 9 5950X,
  WSL2, shared with other builds). The prototype is a commit of its own on this study's
  branch, titled "Prototype, not for main: web handlers that are types and carry their
  route": a header (vtr/web/handler_types.hpp), its test, hello-web rewritten, and the
  headers of the other designs. No decision is taken here.

## 1. The recommendation

1. **Let a type derive from its route** (`struct find : web::get<"/items/{id}">`), with a
   `static` call operator, and let `web::routes<...>` list such types beside the lines it
   takes today.
2. **Keep functions and the table** as an equal spelling: for a first program, for a
   lambda, and for a library's handler, whose path the application chooses.
3. **Give the overview back** with `web::route_text<api>`: the list of the routes, made by
   the compiler, for a message, a test or a page.
4. **A handler type holds nothing.** The store and the clock stay parameters, as today.
5. **Few annotations:** the options that exist, then `web::summary<"...">`, then options
   on a group. Who may call is better as a parameter (section 5).

**The strongest argument against it.** The table is the one place that says what the
program answers, with method, path, handler and media type in 19 lines that line up. It is
what the README, the showcase and the website show. With handler types the source of `api`
is a list of names, and a reader who asks "what is at /items?" searches the file or builds
it. A path can now also be written and not served: a type that nobody lists is a 404 that
no compiler reports, where today a path exists only in the table. And hello-web gets
longer: 170 lines instead of 161 (143 if today's one-line functions stood on one line, as
the types' do), since `api` still names each handler. For handlers of one line, in one
file, the table is the better text. Types win where a handler has a body of its own, more
than a path to say, or a file of its own. A second argument is time: C++26 can annotate
plain functions (section 6), and then no functor is needed for this.

So the mixture: `lamps.hpp` and every first example keep functions and a table; programs
whose handlers have bodies take the types. hello-web lies between. The owner's words ask
for the types there, and the study's advice is to move it, with `route_text` as the source
of the website's picture, so that the overview stays where visitors see it.

## 2. What hurts today

Counted in `hello.cpp`: 19 lines of table, 13 for its own handlers and 6 for a library's.

- **Far from its handler.** From a handler's first line to its line in the table are 23 to
  84 lines, 63 on average. A capture's name (`{id}`) and the parameter it binds are read
  together and stand apart.
- **Repeated.** Each of the 13 names is written where it is defined and again in the table
  (with types too), and the path often says it once more (`"/log.js", log_panel`). All
  four `web::accepts` of the table repeat what the handler returns: `web::html` is
  text/html, a `std::string_view` text/plain, a `time_status` application/json.
- **web-app** (`examples/web-app/app.hpp`) writes
  `web::get<"/", &greeting<Timers>::hello>` in two tables, because one build has a second
  route.
- **Cannot be said at all** in a route: a summary, who may call it, a time limit, an
  option for a whole group. A body limit exists for JSON (`web::json_limit`). Caching has
  an accepted design in the result's type (decision 0115: `web::with<item, cached>`),
  which is not built.

What does not hurt: the errors of a wrong table are good, and binding by parameter type
needs no annotation at all.

## 3. The designs

Each was compiled as the whole of hello-web, and as `lamps.hpp` with its test (the same
output), by both compilers. The full text is at the end.

| | 1. derive (recommended) | 2. member | 3. resource | 4. from outside |
|---|---|---|---|---|
| First line of a handler | `struct find : web::get<"/items/{id}"> {` | `struct find {`, then `using route = web::get<"/items/{id}">;` | `struct one_item : web::at<"/items/{id}"> {` | the function as today; the route after its end |
| hello-web, lines (today 161) | 170 | 183 | 167 | 147 |
| Two routes for one handler | in the table: `web::at<"/old", find>` | `using route = web::routes<...>` | in the table: `web::get<"/old", &one_item::get>` | in the table |
| One path, two methods | two types | two types | **one type, `get` and `post`** | two functions |
| One path, two media types | two types | two types | two types | two functions |
| A forgotten or misspelled annotation | an error | an error | **a misspelled method is silent** | an error |
| Call in a test | `find{}(db, 1)` | `find{}(db, 1)` | `one_item::get(db, 1)` | `find(db, 1)` |

The line counts are of the whole file, without the include that the prototype needs, with
a line for each name in the table of 1, 2 and 3 (4 lists its functions in rows).

- **1, derive.** Method, path and options on the line that names the handler; `grep ':
  web::'` lists the routes of a source tree. The cost is the word `operator()()`.
- **2, member.** The same content a line lower. `route` is also the name of `web::route`
  itself, which the prototype had to exclude. It is the only one that holds two routes,
  and nobody in the tree needs two.
- **3, resource.** The nicest for `/items`, where GET and POST belong together, and it has
  no `operator()`. Its options hold for all its methods. A function `psot` compiles and is
  never served, which no message can catch in C++23.
- **4, from outside** (a variable template specialized for each function). The handler
  stays a plain function. The route stands after the body and names the function again;
  the specialization must come before the table. It is the table's line, cut in pieces.

### The questions about design 1

- **Which paths does this program have?** `web::route_text<api>` is a constant text.
  `static_assert(false, web::route_text<api>);` makes either compiler print, for
  hello-web:

  ```
  GET     /              hello  accept: text/plain
  GET     /              dashboard  accept: text/html
  GET     /theme.css     theme
  GET     /dashboard.js  dashboard_panel
  GET     /items/{id}    find
  GET     /items         list
  POST    /items         add
  GET     /now           now
  GET     /ntp           vtr::web::time_status_page  accept: text/plain
  ...
  ```

  The text is the same for today's table and for the types, on both compilers. (A message
  that is not a literal is C++26; both compilers take it now, with a warning.) A program
  that wants the overview in its source writes it down and has it checked:
  `static_assert(web::route_text<api> == "...")`. A page or a line at start-up can show it
  too. A program that does not name it has none of it.
- **Another path or a prefix:** `web::at<"/old/{id}", find>` keeps the method and the
  options; `web::group<"/v1", find, add>` works as today. `web::get<"/again", hello{}>`
  gives a new method, path and options.
- **A library's handler:** stays a function with its path in the table
  (`web::get<"/metrics", web::metrics_json>`). The six of hello-web did not change.
- **Functions and lambdas:** as today, in the same table.
- **State.** With a `static` call operator no object of the type ever exists: nobody
  constructs it, it has no lifetime. What a handler needs is a parameter (`store&`), made
  by the application and handed to `web::run`, one for the server. A type with members is
  what a member function is today: `web-app`'s `greeting`, an object given to the router,
  one for the server, its call operator not `static`. The prototype takes both. An object
  for each request is not offered: it would hide a construction in every request, and the
  request's arena and a coroutine's own variables do that work.
- **Coroutines:** `fail` is one, unchanged but for `static`. Its frame is in the request's
  arena as before; its resume function has the same 327 bytes.
- **What was lost:** the error page names the function that threw, and now writes
  `fail::operator()(...)` where it wrote `fail(...)`. The page can cut that word. It also
  quotes the source line of the throw, which for `fail_plain` is now the whole operator on
  one line. Two of `hello_web_twin`'s 120 cases fail for that, and pass with the new words
  in their patterns.

### What the compilers say

The first error of three wrong programs for each design, paths and `error:` left out. "A
capture is missing" means the handler takes an id that the path does not name.

| Design | Mistake | GCC 14 | Clang 20 |
|---|---|---|---|
| all four, and today | a capture is missing | static assertion failed: web: a pattern's captures and its handler's capture parameters differ in number | the same, "due to requirement 'capture_params<std::tuple<unsigned int>>::count == parsed.captures'" |
| 1 | two routes on one type | static assertion failed: web: a handler type derives from one route; give it another path in the table: web::at<"/other", handler> | the same |
| 1 | no call operator | static assertion failed: web: a handler type has one call operator, neither overloaded nor a template: static R operator()(parameters) | the same |
| 1 | `web::get<"/b", find>` with a type | type/value mismatch at argument 2 in template parameter list for ... | template argument for non-type template parameter must be an expression |
| 1 | `404` as an option | static assertion failed: web: after a route's path come its handler, if the table gives it, then options (web::accepts and the like) | the same |
| 1, 2, 3 | no route on the type (2: the member misspelled; 3: no path) | static assertion failed: web: a table holds web::route, web::group and web::routes, or types derived from them | the same |
| 2 | the route as a value, not a type | as the line above | as the line above |
| 3 | `psot` for `post` | **compiles** | **compiles** |
| 4 | no route for the function | invalid use of incomplete type 'struct vtr::web_outside::with<find, std::nullptr_t>' | implicit instantiation of undefined template 'vtr::web_outside::with<&find, std::nullptr_t>' |
| 4 | the route after the table | as the line above | as the line above, then: explicit specialization of 'web::route' after instantiation |

Two things to mend if design 1 is built: the message for a type without a route should say
"derive it from web::get<...>", and `web::get<"/b", find>` is the mistake that people will
make, with a message that a library cannot write.

## 4. The prototype, measured

A handler type becomes the `web::route` that the table line would have been, its handler
the address of the `static` call operator. `routes.hpp`, `router.hpp` and the matcher did
not change by a line. The test asserts that both spellings give the same type of table,
and compares the matcher over 50 requests.

**Size**, hello_web on kvm-x86_64, against cbbd0acbe:

| | .text | .rodata | .data |
|---|---:|---:|---:|
| today | 1,345,930 | 150,368 | 26,304 |
| handler types | 1,345,898 (-32) | 134,032 (-16,336) | 26,320 (+16) |
| today, with `struct api : web::routes<...> {};` | 1,345,930 | 120,672 (-29,696) | 26,304 |
| handler types, with the same | 1,345,898 (-32) | 120,672 (-29,696) | 26,320 (+16) |

- **.text, -32:** the functions together are 6 bytes smaller. A call operator defined in
  its class is inline, so `fail_plain` (43 bytes) went into the function that calls it for
  the error page (27 to 64). The other 26 bytes are padding between functions.
- **.data, +16:** padding; no symbol of it changed its size.
- **.rodata** is not a gain of this design. The names of types that carry the whole table
  are in the image, and `hello` is shorter than `web::route<...>`. A table with a name of
  its own has the short names either way, and then the two are equal. **hello-web can have
  those 29,696 bytes today**, by writing its table as `lamps.hpp` does.

**Compile time**, seconds, the shapes of `libraries/net/web/benchmarks/compile_time.py`
with a handler of its own for each route, best of 5, both kinds in turn. The machine was
not quiet (a load average falling from about 17 to 5 on 32 threads), so differences of a
few hundredths say nothing; at 200 routes the types cost about 3%.

| Routes | GCC table | GCC types | Clang table | Clang types |
|---:|---:|---:|---:|---:|
| 1 | 0.90 | 0.97 | 1.22 | 1.23 |
| 10 | 1.18 | 1.18 | 1.54 | 1.49 |
| 50 | 2.13 | 2.18 | 2.71 | 2.75 |
| 200 | 6.26 | 6.47 | 8.03 | 8.27 |

The object's .text is the same to the byte at every size, on both compilers.

## 5. What annotations could say beyond the path

In the order in which a user would want them:

1. **What the route takes:** `accepts`, `content_type`, `header`, `json_limit`. They
   exist, and they move with the handler. This is most of the gain. Better still, two
   routes at one path could be told apart by what their handlers return, and hello-web
   would need no `accepts` at all.
2. **A summary:** `web::summary<"One item by its number">`. With the method, the path, the
   parameters and `web::result<item, web::not_found_t>` it is what an OpenAPI description
   needs. It costs an image nothing until something reads it. It belongs beside the
   handler; in the table it would make each line two.
3. **An option for a group:**
   `web::group<"/admin", web::host<"admin.local">, users, logs>`.
4. **A time limit** for a coroutine handler. Only where a handler waits for others.
5. **Who may call.** As a parameter, not an annotation: a handler that takes
   `web::signed_in who` cannot forget the check, and has the name it needs. An annotation
   can be forgotten on one type of thirty, and nothing fails.
6. **Caching:** in the result, as decision 0115 has it, since a 200 and a 404 differ in
   it.
7. **Rate limits, tags, versions:** no user in the tree.

Proposed: 1 with this design, then 2 and 3, each when a program uses it. The prototype
has 1.

## 6. C++26

- **Neither compiler here has any of it** (tried, `-std=c++26`): GCC 14.2.0 and Clang
  20.1.2 refuse `^^int`, `[[=a{1}]]` and `#include <meta>`, define no feature macro for
  reflection, and do not know `-freflection`.
- **GCC 16** has reflection (P2996R13) and annotations (P3394R4), with
  `-std=c++26 -freflection`. **Clang**'s page says "No" for both. vtr's images are built
  with Clang, so they wait for it.
- **The move.** An annotation is a constant of a structural type, on a type or on a
  function. `web::get<"/items/{id}">{}` is one already, and so is
  `web::accepts<"text/html">` (both compilers take them as template arguments). So this
  could be written, untested here for want of a compiler:

  ```cpp
  [[=web::get<"/items/{id}">{}]]
  web::result<item, web::not_found_t> find(store& db, std::uint32_t id) { ... }
  ```

  Handler types would go on compiling, with the same words. But functions would then carry
  their routes without `struct` and `operator()`, and a table could be read from a
  namespace. Design 1 is the bridge to that, and nobody has to cross back over it.

## 7. What a migration would touch

- **`web`:** `routes.hpp` (the verbs take "a handler, then options" as values; the options
  become constants of the same names, so
  `web::get<"/", hello, web::accepts<"text/plain">>` stays as it is), `predicates.hpp`,
  `events.hpp`, one overload in `detail/table.hpp`, the error page's names, README, USAGE,
  CHANGELOG, tests for the refusals above. Code that names an option as a type, outside a
  verb, would change; a search of the tree's sources found none.
- **`web-json`:** nothing; `json_limit` moves with the other options.
- **hello-web:** `hello.cpp`; its copies in the README and the showcase; three patterns in
  the twin's error-page cases; four entries of its `mutations.json`; the pictures of the
  error page and the recording, where they show names or source lines. Its tests on QEMU
  were not run with the prototype.
- **The website:** `examples/website/routes.py` reads the table from the text of
  `hello.cpp` and stops at a bare name. It would have to read the handlers' first lines,
  or `route_text`.
- **web-app:** `greeting` and `stats_page` derive from their routes, and their `hello` and
  `show` become call operators. Not tried; the test's `counter` is the same kind of
  object.
- **Guides:** `lamps.hpp`, `house.hpp` and the first examples stay. USAGE gets one
  section.

Existing programs need no change.

## The designs in full

The data (`item`, `store`), the helpers (`take`, `ship`, `order_failed`, `oops`) and
`app_main` are as today and left out. In `lamps`, the 17 lines inside `list` are as today.

### Design 1: derive

```cpp
struct hello : web::get<"/", web::accepts<"text/plain">> {
  static std::string_view operator()() { return "Hello from vtr!\n"; }
};

struct dashboard : web::get<"/", web::accepts<"text/html">> {
  static web::html operator()() { return {hello_web::dashboard}; }
};

struct theme : web::get<"/theme.css"> {
  static web::style operator()() { return {hello_web::theme_css}; }
};

struct dashboard_panel : web::get<"/dashboard.js"> {
  static web::script operator()() { return {hello_web::dashboard_js}; }
};

struct metrics_panel : web::get<"/metrics.js"> {
  static web::script operator()() { return {hello_web::metrics_js}; }
};

struct log_panel : web::get<"/log.js"> {
  static web::script operator()() { return {hello_web::log_js}; }
};

struct waterfall_panel : web::get<"/waterfall.js"> {
  static web::script operator()() { return {hello_web::waterfall_js}; }
};

struct find : web::get<"/items/{id}"> {
  static web::result<item, web::not_found_t> operator()(store& db, std::uint32_t id) {
    if (id < db.count)
      return db.items[id];
    return web::not_found();
  }
};

struct list : web::get<"/items"> {
  static std::span<const item> operator()(store& db) { return {db.items, db.count}; }
};

struct add : web::post<"/items"> {
  static web::result<web::created_with<item>, web::insufficient_storage_t>
  operator()(store& db, item posted) {
    if (db.count == 8)
      return web::insufficient_storage();
    posted.id = db.count;
    return web::created(db.items[db.count++] = posted);
  }
};

struct now : web::get<"/now"> {
  static web::result<web::time_reading, web::unavailable_t> operator()(web::wall_clock& clock) {
    if (const auto time = clock.now())
      return web::reading(*time);
    return web::unavailable(clock.next_poll_s());
  }
};

struct fail : web::get<"/fail"> {
  static web::handler_task<std::string_view> operator()(store& db, web::arena&) {
    try {
      co_await ship(db);
    } catch (const vtr::state_conflict&) {
      std::throw_with_nested(order_failed{});
    }
    co_return "shipped\n";
  }
};

struct fail_plain : web::get<"/fail/plain"> {
  static std::string_view operator()() { throw oops{}; }
};

using api = web::routes<
  hello,
  dashboard,
  theme,
  dashboard_panel,
  find,
  list,
  add,
  now,
  web::get<"/ntp", web::time_status_page, web::accepts<"text/plain">>,
  web::get<"/ntp", web::time_status_json, web::accepts<"application/json">>,
  web::get<"/stability", web::stability_json>,
  web::get<"/metrics", web::metrics_json>,
  metrics_panel,
  web::events<"/log", web::log_stream>,
  log_panel,
  waterfall_panel,
  web::get<"/cert", web::tls_identity_page>,
  fail,
  fail_plain
>;
```

```cpp
struct list : web::get<""> {
  static web::result<std::string_view, web::unavailable_t>
  operator()(house& home, web::arena& arena, web::query<"lit", bool, false> lit) {
    // as today
  }
};

struct one : web::get<"/{id}"> {
  static web::result<std::string_view, web::not_found_t> operator()(house& home, std::uint32_t id) {
    if (id >= home.lamps.size())
      return web::not_found();
    return std::string_view(home.lamps[id].on ? "on\n" : "off\n");
  }
};

web::result<std::string_view, web::not_found_t> turn(house& home, std::uint32_t id, bool on) {
  if (id >= home.lamps.size())
    return web::not_found();
  if (home.lamps[id].on != on) {
    home.lamps[id].on = on;
    ++home.changes;
  }
  return std::string_view(on ? "on\n" : "off\n");
}

struct turn_on : web::post<"/{id}/on"> {
  static auto operator()(house& home, std::uint32_t id) { return turn(home, id, true); }
};
struct turn_off : web::post<"/{id}/off"> {
  static auto operator()(house& home, std::uint32_t id) { return turn(home, id, false); }
};

struct lamp_api : web::routes<web::group<"/lamps", list, one, turn_on, turn_off>> {};
```

### Design 2: member

```cpp
struct hello {
  using route = web::get<"/", web::accepts<"text/plain">>;
  static std::string_view operator()() { return "Hello from vtr!\n"; }
};

struct dashboard {
  using route = web::get<"/", web::accepts<"text/html">>;
  static web::html operator()() { return {hello_web::dashboard}; }
};

struct theme {
  using route = web::get<"/theme.css">;
  static web::style operator()() { return {hello_web::theme_css}; }
};

struct dashboard_panel {
  using route = web::get<"/dashboard.js">;
  static web::script operator()() { return {hello_web::dashboard_js}; }
};

struct metrics_panel {
  using route = web::get<"/metrics.js">;
  static web::script operator()() { return {hello_web::metrics_js}; }
};

struct log_panel {
  using route = web::get<"/log.js">;
  static web::script operator()() { return {hello_web::log_js}; }
};

struct waterfall_panel {
  using route = web::get<"/waterfall.js">;
  static web::script operator()() { return {hello_web::waterfall_js}; }
};

struct find {
  using route = web::get<"/items/{id}">;
  static web::result<item, web::not_found_t> operator()(store& db, std::uint32_t id) {
    if (id < db.count)
      return db.items[id];
    return web::not_found();
  }
};

struct list {
  using route = web::get<"/items">;
  static std::span<const item> operator()(store& db) { return {db.items, db.count}; }
};

struct add {
  using route = web::post<"/items">;
  static web::result<web::created_with<item>, web::insufficient_storage_t>
  operator()(store& db, item posted) {
    if (db.count == 8)
      return web::insufficient_storage();
    posted.id = db.count;
    return web::created(db.items[db.count++] = posted);
  }
};

struct now {
  using route = web::get<"/now">;
  static web::result<web::time_reading, web::unavailable_t> operator()(web::wall_clock& clock) {
    if (const auto time = clock.now())
      return web::reading(*time);
    return web::unavailable(clock.next_poll_s());
  }
};

struct fail {
  using route = web::get<"/fail">;
  static web::handler_task<std::string_view> operator()(store& db, web::arena&) {
    try {
      co_await ship(db);
    } catch (const vtr::state_conflict&) {
      std::throw_with_nested(order_failed{});
    }
    co_return "shipped\n";
  }
};

struct fail_plain {
  using route = web::get<"/fail/plain">;
  static std::string_view operator()() { throw oops{}; }
};
```

The table is design 1's. `lamps`, but for `turn`, which is design 1's too:

```cpp
struct list {
  using route = web::get<"">;
  static web::result<std::string_view, web::unavailable_t>
  operator()(house& home, web::arena& arena, web::query<"lit", bool, false> lit) {
    // as today
  }
};

struct one {
  using route = web::get<"/{id}">;
  static web::result<std::string_view, web::not_found_t> operator()(house& home, std::uint32_t id) {
    if (id >= home.lamps.size())
      return web::not_found();
    return std::string_view(home.lamps[id].on ? "on\n" : "off\n");
  }
};

struct turn_on {
  using route = web::post<"/{id}/on">;
  static auto operator()(house& home, std::uint32_t id) { return turn(home, id, true); }
};
struct turn_off {
  using route = web::post<"/{id}/off">;
  static auto operator()(house& home, std::uint32_t id) { return turn(home, id, false); }
};

struct lamp_api : web::routes<web::group<"/lamps", list, one, turn_on, turn_off>> {};
```

### Design 3: resource

```cpp
struct hello : web::at<"/", web::accepts<"text/plain">> {
  static std::string_view get() { return "Hello from vtr!\n"; }
};

struct dashboard : web::at<"/", web::accepts<"text/html">> {
  static web::html get() { return {hello_web::dashboard}; }
};

struct theme : web::at<"/theme.css"> {
  static web::style get() { return {hello_web::theme_css}; }
};

struct dashboard_panel : web::at<"/dashboard.js"> {
  static web::script get() { return {hello_web::dashboard_js}; }
};

struct metrics_panel : web::at<"/metrics.js"> {
  static web::script get() { return {hello_web::metrics_js}; }
};

struct log_panel : web::at<"/log.js"> {
  static web::script get() { return {hello_web::log_js}; }
};

struct waterfall_panel : web::at<"/waterfall.js"> {
  static web::script get() { return {hello_web::waterfall_js}; }
};

struct one_item : web::at<"/items/{id}"> {
  static web::result<item, web::not_found_t> get(store& db, std::uint32_t id) {
    if (id < db.count)
      return db.items[id];
    return web::not_found();
  }
};

struct items : web::at<"/items"> {
  static std::span<const item> get(store& db) { return {db.items, db.count}; }

  static web::result<web::created_with<item>, web::insufficient_storage_t>
  post(store& db, item posted) {
    if (db.count == 8)
      return web::insufficient_storage();
    posted.id = db.count;
    return web::created(db.items[db.count++] = posted);
  }
};

struct now : web::at<"/now"> {
  static web::result<web::time_reading, web::unavailable_t> get(web::wall_clock& clock) {
    if (const auto time = clock.now())
      return web::reading(*time);
    return web::unavailable(clock.next_poll_s());
  }
};

struct fail : web::at<"/fail"> {
  static web::handler_task<std::string_view> get(store& db, web::arena&) {
    try {
      co_await ship(db);
    } catch (const vtr::state_conflict&) {
      std::throw_with_nested(order_failed{});
    }
    co_return "shipped\n";
  }
};

struct fail_plain : web::at<"/fail/plain"> {
  static std::string_view get() { throw oops{}; }
};

using api = web::routes<
  hello, dashboard, theme, dashboard_panel, one_item, items, now,
  web::get<"/ntp", web::time_status_page, web::accepts<"text/plain">>,
  web::get<"/ntp", web::time_status_json, web::accepts<"application/json">>,
  web::get<"/stability", web::stability_json>,
  web::get<"/metrics", web::metrics_json>,
  metrics_panel,
  web::events<"/log", web::log_stream>,
  log_panel, waterfall_panel,
  web::get<"/cert", web::tls_identity_page>,
  fail, fail_plain
>;
```

`lamps`, but for `turn`:

```cpp
struct list : web::at<""> {
  static web::result<std::string_view, web::unavailable_t>
  get(house& home, web::arena& arena, web::query<"lit", bool, false> lit) {
    // as today
  }
};

struct one : web::at<"/{id}"> {
  static web::result<std::string_view, web::not_found_t> get(house& home, std::uint32_t id) {
    if (id >= home.lamps.size())
      return web::not_found();
    return std::string_view(home.lamps[id].on ? "on\n" : "off\n");
  }
};

struct turn_on : web::at<"/{id}/on"> {
  static auto post(house& home, std::uint32_t id) { return turn(home, id, true); }
};
struct turn_off : web::at<"/{id}/off"> {
  static auto post(house& home, std::uint32_t id) { return turn(home, id, false); }
};

struct lamp_api : web::routes<web::group<"/lamps", list, one, turn_on, turn_off>> {};
```

### Design 4: from outside

In the prototype the table's own lines are `vtr::web`'s, since `web::get` is a value here.

```cpp
std::string_view hello() { return "Hello from vtr!\n"; }
template <> constexpr auto web::route<hello> = web::get<"/", web::accepts<"text/plain">>;

web::html dashboard() { return {hello_web::dashboard}; }
template <> constexpr auto web::route<dashboard> = web::get<"/", web::accepts<"text/html">>;

web::style theme() { return {hello_web::theme_css}; }
template <> constexpr auto web::route<theme> = web::get<"/theme.css">;

web::script dashboard_panel() { return {hello_web::dashboard_js}; }
template <> constexpr auto web::route<dashboard_panel> = web::get<"/dashboard.js">;

web::script metrics_panel() { return {hello_web::metrics_js}; }
template <> constexpr auto web::route<metrics_panel> = web::get<"/metrics.js">;

web::script log_panel() { return {hello_web::log_js}; }
template <> constexpr auto web::route<log_panel> = web::get<"/log.js">;

web::script waterfall_panel() { return {hello_web::waterfall_js}; }
template <> constexpr auto web::route<waterfall_panel> = web::get<"/waterfall.js">;

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}
template <> constexpr auto web::route<find> = web::get<"/items/{id}">;

std::span<const item> list(store& db) { return {db.items, db.count}; }
template <> constexpr auto web::route<list> = web::get<"/items">;

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 8)
    return web::insufficient_storage();
  posted.id = db.count;
  return web::created(db.items[db.count++] = posted);
}
template <> constexpr auto web::route<add> = web::post<"/items">;

web::result<web::time_reading, web::unavailable_t> now(web::wall_clock& clock) {
  if (const auto time = clock.now())
    return web::reading(*time);
  return web::unavailable(clock.next_poll_s());
}
template <> constexpr auto web::route<now> = web::get<"/now">;

web::handler_task<std::string_view> fail(store& db, web::arena&) {
  try {
    co_await ship(db);
  } catch (const vtr::state_conflict&) {
    std::throw_with_nested(order_failed{});
  }
  co_return "shipped\n";
}
template <> constexpr auto web::route<fail> = web::get<"/fail">;

std::string_view fail_plain() { throw oops{}; }
template <> constexpr auto web::route<fail_plain> = web::get<"/fail/plain">;

using api = web::routes<
  web::of<hello, dashboard, theme, dashboard_panel, find, list, add, now>,
  vtr::web::get<"/ntp", web::time_status_page, vtr::web::accepts<"text/plain">>,
  vtr::web::get<"/ntp", web::time_status_json, vtr::web::accepts<"application/json">>,
  vtr::web::get<"/stability", web::stability_json>,
  vtr::web::get<"/metrics", web::metrics_json>,
  web::of<metrics_panel>,
  web::events<"/log", web::log_stream>,
  web::of<log_panel, waterfall_panel>,
  vtr::web::get<"/cert", web::tls_identity_page>,
  web::of<fail, fail_plain>
>;
```

`lamps`: its functions are today's, and these lines take the place of its table:

```cpp
template <> constexpr auto web::route<list> = web::get<"">;
template <> constexpr auto web::route<one> = web::get<"/{id}">;
template <> constexpr auto web::route<turn_on> = web::post<"/{id}/on">;
template <> constexpr auto web::route<turn_off> = web::post<"/{id}/off">;

struct lamp_api : web::routes<web::of_under<"/lamps", list, one, turn_on, turn_off>> {};
```
