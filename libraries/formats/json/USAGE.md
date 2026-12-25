# json: JSON straight into your struct, from memory that you name

Somebody typed `80800` as the port, or `"8080"` with quotes, or `prot`. All three are
perfectly good JSON. Here you say once what your struct looks like in JSON, and get either
the struct, with every value in the range of its type, or the place in the text and what
is wrong there.

It allocates nothing from the heap and throws nothing. Beside the text itself it uses the
memory that you gave it and some stack, whoever wrote the text, and the same code runs on
a board without an operating system. That is what it is for.

**On an ordinary computer, look at [glaze](https://github.com/stephenberry/glaze) first.**
It reads into structs too, takes `std::string`, `std::vector` and maps, finds the members
of a struct by itself, reads comments, writes indented JSON and is, by its own figures,
faster. What you do not get here:

- A struct cannot hold a `std::string`, a `std::vector`, a map or an enumeration. Text and
  lists have a largest length that you choose, or you go through a list
  [one element at a time](#go-through-a-list-of-any-length).
- It builds no tree. To look around in JSON whose shape you do not know, or to change one
  value of a file, take [nlohmann/json](https://github.com/nlohmann/json) (its
  `ordered_json` keeps the order of the members).
- The whole text has to be in memory, comments are refused, and it writes everything on
  one line.
- The highest speed: a `json::reader` goes through some 300 MB of ordinary records a
  second on a laptop of 2014 ([measured](README.md#benchmarks)). For gigabytes, take
  [simdjson](https://github.com/simdjson/simdjson).

## A first program

<!-- example: examples/json_first.cpp -->
```cpp
// Reads a server's settings, and says what is wrong with those that it cannot use.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/json/bind.hpp>

namespace json = vtr::json;

struct settings {
  std::string_view host;
  std::uint16_t port = 0;
  std::optional<int> workers;

  static constexpr auto json = json::fields("host", &settings::host, "port", &settings::port,
                                            "workers", &settings::workers, json::refuse_unknown);
};

void start(std::string_view text) {
  auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const auto wanted = json::read<settings>(text, notes);
  if (!wanted) {
    const std::string_view where = wanted.error().pointer;
    std::printf("settings%.*s: %s\n", static_cast<int>(where.size()), where.data(),
                json::describe(wanted.error().code));
    return;
  }
  std::printf("%.*s, port %d, %d workers\n", static_cast<int>(wanted->host.size()),
              wanted->host.data(), wanted->port, wanted->workers.value_or(4));
}

int main() {
  start(R"({"host": "example.org", "port": 8080})");
  start(R"({"port": 443, "workers": 16, "host": "caf\u00e9.example"})");
  start(R"({"host": "example.org", "port": 80800})");
  start(R"({"host": "example.org", "port": "8080"})");
  start(R"({"host": "example.org", "prot": 8080})");
  start(R"({"host": "example.org"})");
  start(R"({"host": "example.org", port: 8080})");
}
```

<!-- output: examples/json_first.out -->
```text
example.org, port 8080, 4 workers
café.example, port 443, 16 workers
settings/port: number out of range
settings/port: value of the wrong type
settings/prot: unknown member
settings/port: required member missing
settings: unexpected character
```

`json::fields` lists each member's name in JSON and the member. The struct's own member
has to be called `json`, like the namespace here; C++ keeps the two apart. `read` gives a
`std::expected`: the struct, or why there is none. Three things to know:

- **Every member has to be in the text, except a `std::optional`.** A default such as
  `port = 0` does not change that. A `std::optional` that is not in the text, or is
  `null`, comes out empty even if you gave it a default; so give the default where you use
  it, as `value_or(4)` does.
- **`json::refuse_unknown` is what catches `prot`.** Without it, members that the struct
  does not have are skipped. That is what you want for answers from a service that may
  grow.
- **`host` points into the text, or into `notes`.** It is not copied, unless it has an
  escape such as `\u00e9`: then the finished text is put into `notes`. So keep both, the
  text and `notes`, as long as you use the struct. The `pointer` of an error is in `notes`
  too. A function that returns the struct or the error takes the arena from its caller,
  unless all texts in the struct are `json::bounded`, which hold their text themselves.

`notes` is an [arena](../../core/arena/USAGE.md): memory for many small things that go
together. This one takes nothing before the first text with an escape, then a page from the
heap, and gives it back at the end. One arena can serve several reads.

Where there is no heap, or a limit is wanted, give the arena a room of your own:
`std::byte room[256]; vtr::alloc::arena notes(room);`. A room of 100 bytes more than the
text is long always holds the texts of one struct. When it is too small, the error is
`output buffer full`; when only the `pointer` has no room, `pointer` is empty and
`pointer_lost` is true.

Link `vtr::json` and `vtr::arena`. `<vtr/json/bind.hpp>` includes all of this library that
the guide uses.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Read lists and structs in structs

A backup tool has a list of folders, each with a list of its own:

<!-- example: examples/json_where.cpp#settings -->
```cpp
struct folder {
  std::string_view path;
  json::bounded<std::string_view, 8> skip;
  static constexpr auto json = json::fields("path", &folder::path, "skip", &folder::skip);
};

struct settings {
  std::string_view target;
  std::optional<std::uint16_t> keep_days;
  json::bounded<folder, 20> folders;
  static constexpr auto json = json::fields("target", &settings::target, "keep_days",
                                            &settings::keep_days, "folders", &settings::folders);
};

void print(const settings& s) {
  std::printf("to %.*s, for %d days\n", static_cast<int>(s.target.size()), s.target.data(),
              s.keep_days.value_or(30));
  for (const folder& f : s.folders)
    std::printf("  %.*s, without %d kinds of files\n", static_cast<int>(f.path.size()),
                f.path.data(), static_cast<int>(f.skip.size()));
}
```

| In the struct | In JSON |
|---|---|
| `bool`, `double`, any whole number type of up to 64 bits | `true`, `12.5`, `-3` |
| `std::string_view` | text, not copied |
| `json::bounded<char, 32>` | text of up to 32 bytes, kept in the struct; `.view()` gives it |
| `json::bounded<T, 8>` | a list of up to 8, for `for`, `[i]` and `.size()` |
| another struct with `json::fields` | an object |
| `std::optional` of one of these | the same, or nothing |

`T` is any of these except a `std::optional`. A longer text or list is refused, never cut.
To fill one yourself, there are `push_back(x)` and, for text, `assign(x)`; both give
`false`, and change nothing, when there is no room for it.

A member of any other type does not compile, `float` and `char` among them; the compiler
then says that `readable` is not satisfied. A member that you leave out of `json::fields`
can be anything, and is not touched. A struct has to stand outside of any function. One
that you cannot change is described by a function beside it, in its namespace:
`constexpr auto json_fields(json::type_t<point>)`, which returns the same `json::fields`.

## Show the line that is wrong

For a file that a person edits, show the place. `offset` counts the bytes before it, and
`pointer` names the member, counting lists from 0; where a comma or a bracket is wrong, it
names the list or object around that, and the outermost has no name:

<!-- example: examples/json_where.cpp#complain -->
```cpp
void complain(const char* file, std::string_view text, const json::read_failure& why) {
  const std::string_view before = text.substr(0, why.offset);
  const auto line = 1 + std::ranges::count(before, '\n');
  const std::size_t start = before.rfind('\n') + 1; // 0 in the first line
  const std::size_t column = why.offset - start;
  std::printf("%s:%d:%d: %s", file, static_cast<int>(line), static_cast<int>(column + 1),
              json::describe(why.code));
  if (!why.pointer.empty())
    std::printf(" (%.*s)", static_cast<int>(why.pointer.size()), why.pointer.data());
  std::puts("");
  const std::string_view rest = text.substr(start);
  const std::string_view shown = rest.substr(0, rest.find('\n'));
  if (!shown.empty())
    std::printf("  %.*s\n  %*s\n", static_cast<int>(shown.size()), shown.data(),
                static_cast<int>(column + 1), "^");
}

bool use(const char* file, std::string_view text) {
  auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const auto wanted = json::read<settings>(text, notes);
  if (wanted)
    print(*wanted);
  else
    complain(file, text, wanted.error());
  return wanted.has_value();
}
```

Here are a good file, a text where a list belongs, a member that is missing, a comma that
is missing, half a file and an empty one:

<!-- output: examples/json_where.out -->
```text
to /mnt/disk, for 30 days
  /home, without 2 kinds of files
  /etc, without 0 kinds of files
type.json:5:30: value of the wrong type (/folders/1/skip)
      {"path": "/etc", "skip": "*.tmp"}
                               ^
missing.json:4:21: required member missing (/folders/0/skip)
      {"path": "/home"}
                      ^
comma.json:3:3: unexpected character
    "folders": []
    ^
half.json:3:8: unexpected end of text
    "fold
         ^
empty.json:1:1: unexpected end of text
```

You get the first error only. A missing comma is noticed at what comes next, and a missing
member at the end of its object. The column counts bytes, so the mark is off after a tab
or an `é`, and a file that is one long line is printed as one: this is for files of your
own, not for what strangers send.

## Take one value out of a large answer

A service sends far more than you need. A `json::reader` walks through a text piece by
piece, and allocates nothing either:

<!-- example: examples/json_forecast.cpp#find -->
```cpp
// Goes to the value of the member `name` of the object that is next. false: there is none.
bool find(json::reader& in, std::string_view name) {
  if (in.next() != json::token::begin_object)
    return false;
  while (in.next() == json::token::key) {
    if (json::raw_equals(in.text(), name))
      return true;
    in.skip();
  }
  return false;
}

// The temperature now. Empty: there is none, or the text is broken before its end.
std::optional<double> temperature_now(std::string_view text) {
  json::reader in(text);
  if (!find(in, "now") || !find(in, "temperature") || in.next() != json::token::number)
    return std::nullopt;
  const auto degrees = json::to_double(in.text());
  return degrees ? std::optional(*degrees) : std::nullopt;
}
```

Each `next()` reads one piece and says what it is: `begin_object`, `key`, `string`,
`number`, `literal_true`, `literal_false`, `null`, `begin_array`, `end_array`,
`end_object`, `end`, or `error`. From then on:

- `in.offset()` is where that piece starts, and `in.text()` its characters: a number, or a
  text without its quotes and with its escapes as they stand. `raw_equals` compares such a
  text with a real one, and `in.string_value(buffer)` gives the real one.
- `in.skip()` goes to the end of a value: after a `key`, of the value that follows; after
  a `begin_object` or `begin_array`, of that object or list. After anything else it does
  nothing. It gives the piece that it ended with.
- After an `error`, `in.failure()` says why, `in.offset()` where, and every further
  `next()` is `error` too.

After `find`, the value is what comes next, so `find` again goes one deeper: this is
`now.temperature`. **A `number` or a `string` that you get is a whole one.** Where the
text was cut off after `-3`, you get `error`, as it may be the beginning of `-3.5`. Only a
text that is nothing but a number cannot show that its end is missing.

A reader only goes forward, so take a new one to look for something that may come before.
What comes later is not looked at: an answer that is broken further on is accepted, and of
two members with the same name you get the first. To know that all of it is good JSON, go
on until `next()` gives `end`, or `error` if it is not. Look for both: after an `error`,
`end` never comes, and a loop that waits for it runs forever.

## Go through a list of any length

The same reader finds where each object of a list starts and ends, and `read` turns it
into a struct. Nothing here grows with the list:

<!-- example: examples/json_forecast.cpp#hours -->
```cpp
struct hour {
  json::bounded<char, 5> at;
  double temperature = 0;
  static constexpr auto json = json::fields("at", &hour::at, "temperature", &hour::temperature);
};

struct fault {
  json::error code;
  std::size_t offset; // in the whole text
};

// The coldest hour of the forecast. `missing_member`: it has no list "hours", or an empty one.
std::expected<hour, fault> coldest(std::string_view text) {
  json::reader in(text);
  if (!find(in, "hours") || in.next() != json::token::begin_array)
    return std::unexpected(fault{in.failure().value_or(json::error::missing_member), in.offset()});
  std::optional<hour> found;
  while (in.next() != json::token::end_array) {
    const std::size_t start = in.offset();
    const json::token last = in.skip();
    if (last == json::token::error)
      return std::unexpected(fault{*in.failure(), in.offset()});
    if (last != json::token::end_object) // a text or a number in the list
      return std::unexpected(fault{json::error::wrong_type, start});
    const std::string_view element = text.substr(start, in.offset() + in.text().size() - start);
    auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);
    const auto next = json::read<hour>(element, notes);
    if (!next)
      return std::unexpected(fault{next.error().code, start + next.error().offset});
    if (!found || next->temperature < found->temperature)
      found = *next;
  }
  if (!found)
    return std::unexpected(fault{json::error::missing_member, in.offset()});
  return *found;
}
```

<!-- output: examples/json_forecast.out -->
```text
now -3.5 degrees
cut off after -3: no temperature
coldest at 15:00: -6.5 degrees
no forecast, byte 42: value of the wrong type
no forecast, byte 11: value of the wrong type
no forecast, byte 25: required member missing
no forecast, byte 336: unexpected end of text
```

`notes` is new for each hour, so nothing may point into it later: `at` is a
`json::bounded`, which holds its text itself. `sky` is not in the struct and is skipped.
Every object is looked at twice, once to find its end and once to read it.

What stands after the list is not looked at. **When the text comes from a stranger, first
`read` a struct with the rest that you need,** such as the name of the place, and without
`json::refuse_unknown`: `read` skips the list but checks the whole text, so you know that
all of it is good JSON before you go through the list. Only a list that is there twice
goes unnoticed; the reader then takes the first.

In a list of numbers or texts there is nothing to `read`: use `in.text()` or
`in.string_value(buffer)` directly. The second gives a `std::expected`, which has no value
when the buffer is too small, and its text may lie in the buffer until you use that again.
A file with one JSON object on each line needs none of this either: give each line to
`read`.

## Write JSON

`write` takes the same `json::fields`. It writes into an array of yours:

<!-- example: examples/json_write.cpp#answer -->
```cpp
struct reading {
  std::string_view sensor;
  double celsius = 0;
  std::optional<std::string_view> note;
  static constexpr auto json = json::fields("sensor", &reading::sensor, "celsius",
                                            &reading::celsius, "note", &reading::note);
};

void print_answer(const reading& r) {
  char text[80];
  json::writer answer{json::buffer_sink{text}};
  json::write(answer, r);
  if (answer.complete())
    std::printf("%.*s\n", static_cast<int>(answer.out().size()), text);
  else
    std::printf("no answer: %s\n", json::describe(*answer.failure()));
}
```

Look at `complete()` before you use the text. When it is false, what is there is the
beginning of the JSON and no more. `failure()` says why, after a `write` like this one.
When you write the pieces yourself, as below, and forget an `end_object`, `complete()` is
false too, and `failure()` is empty: look before you use `*failure()`.

For more than an array holds, say where the text goes. That is any type with this `write`,
which takes all of the bytes or gives `false`. With a heap, a `std::string`:

<!-- example: examples/json_write.cpp#string -->
```cpp
struct string_sink {
  std::string* text;
  bool write(std::string_view bytes) noexcept {
    try {
      text->append(bytes);
      return true;
    } catch (...) { // no memory left
      return false;
    }
  }
};

std::optional<std::string> to_text(const reading& r) {
  std::string text;
  json::basic_writer out(string_sink{&text});
  json::write(out, r);
  return out.complete() ? std::optional(std::move(text)) : std::nullopt;
}
```

Between `begin_array` and `end_array` you can write one element at a time, so a long list
never has to be in memory as a whole:

<!-- example: examples/json_write.cpp#report -->
```cpp
struct file_sink {
  std::FILE* file;
  bool write(std::string_view bytes) noexcept {
    return std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  }
};

bool write_report(std::FILE* file, int days) {
  json::basic_writer report(file_sink{file});
  report.begin_object();
  report.key("station");
  report.value("roof \"north\"");
  report.key("days");
  report.begin_array();
  for (int day = 1; day <= days; ++day)
    json::write(report, reading{"roof", day * 1.5, {}});
  report.end_array();
  report.end_object();
  return report.complete() && std::fflush(file) == 0;
}
```

<!-- output: examples/json_write.out -->
```text
{"sensor":"cellar","celsius":11.25}
{"sensor":"cellar","celsius":11.3,"note":"door\topen"}
no answer: number is not finite
no answer: output buffer full
{"sensor":"attic","celsius":30,"note":"windows shut since the third of the month, and no wind"}
{"station":"roof \"north\"","days":[{"sensor":"roof","celsius":1.5},{"sensor":"roof","celsius":3},{"sensor":"roof","celsius":4.5}]}
```

After the first failure nothing more is written, and the calls after it do no harm; a long
loop can ask `failure()` and stop. `value` takes text, numbers, `true`, `false` and
`nullptr`.

The writer sets commas and quotes, and escapes what has to be. An empty `std::optional` is
left out. A `std::array` and a `std::span<const T>` can be written, but not read. A
`double` gets
the fewest digits that read back as the same one, so 100000.0 becomes `1e+05`, which a
whole number member refuses when it is read. If you write the same name twice into an
object, it is there twice.

## When it goes wrong

`json::describe(code)` has a text for each code, and a program can compare the code, for
example with `json::error::too_long`. What a user meets most:

| `json::error::` | Text | What was there |
|---|---|---|
| `unexpected_character` | `unexpected character` | a comma too many or too few, a comment, a name without quotes, a byte order mark at the start of the file |
| `trailing_content` | `content after the value` | the same, or one `}` too many, after the last `}` |
| `unexpected_end` | `unexpected end of text` | an empty file, or half of one; cut inside a number or an `é`, it can be `invalid_number` or `invalid_utf8` |
| `control_character` | `unescaped control character in a string` | a closing quote that is missing: the place is the end of the line |
| `invalid_escape` | `invalid escape in a string` | a Windows path such as `"C:\Users"`, which has to be `"C:\\Users"`. `"C:\new"` is accepted, with a line break in it |
| `invalid_number` | `invalid number` | `08`, `1.` |
| `wrong_type` | `value of the wrong type` | `"8080"` for a number, or `null` for a member that is no `std::optional` |
| `out_of_range` | `number out of range` | 70000 or -1 for a `std::uint16_t`, `1e400` for a `double` |
| `not_integer` | `number is not an integer` | `80.5`, but also `80.0` and `8e1`, for a whole number |
| `too_long` | `array or string too long` | more than a `json::bounded` holds; for a list, `pointer` ends with the first that is too many |
| `missing_member` | `required member missing` | also when only `Port` is there, as names have to match exactly; with `json::refuse_unknown` that is `unknown_member` |
| `duplicate_member` | `member named twice` | a member of the struct twice in one object; skipped ones are not checked for this |
| `unknown_member` | `unknown member` | a name that is not in the struct, with `json::refuse_unknown` |
| `invalid_utf8` | `invalid UTF-8` | reading or writing text that was saved as Latin-1. What `read` gives you is always good UTF-8, and can be written again |
| `too_deep` | `nesting too deep` | lists in lists in lists: for `read`, 16 levels more than the struct itself has are allowed; for a `json::reader`, 64 in all |
| `overflow` | `output buffer full` | reading: the arena has no more memory, as when its room is too small. Writing: the array is, or your `write` gave `false`. A full disk often shows only at `fflush` or `fclose`, when `complete()` is already true: check those too, as `write_report` does |
| `not_finite` | `number is not finite` | writing a NaN or an infinity, which JSON does not have |

A failed `read` gives you no half-filled struct, and all of the text is checked, also what
is skipped. An absent `std::optional` and one that is `null` look the same afterwards.

When you call the writer in an order that gives no JSON, for example `value` in an object
without `key` before it, the program ends as it does for a failed `assert`: that is a
mistake in the program and not in its data. It also ends at the 65th list or object inside
the others. If your data decides how deep it goes, ask the writer's `depth()` first.

**Text from strangers:** limit how long it may be before you read it. The
[tests](README.md#verification) go through the kinds of cases that JSONTestSuite has, and
through random and broken texts. But some short numbers take far longer than others: 64 KB
of `1e-300` took 20 ms to read, 64 KB of `12.50` 0.4 ms (a Ryzen 9 5950X with other work
on it). A text can hold a zero byte, as `\u0000`, which ends a C string early.

**Stack:** `read` keeps the struct twice while it works, and up to three times in a build
without optimization. With a small struct that has a `double` it took up to 3.3 KB in all
on x86-64, most of it to read the number, and writing one takes about as much; we have not
measured it on a microcontroller. A `json::bounded<item, 1000>` is as large as 1000 items,
whether they are there or not.

## Testing your program

There is nothing to replace: text goes in, a struct or an error comes out. A test gives
your function the texts that people get wrong, as the programs above do, and one that is
cut off in the middle.

`static_assert(json::readable<settings>);` below a struct tells you at once if it holds a
type that cannot be read.

For HTTP, [`vtr::web-json`](../../net/web-json/README.md) gives your handlers a struct as
an argument, and answers JSON that does not fit with a 400 that has the text of the error
and its `pointer`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it does, it does completely and tested: reading into structs, naming the error,
writing. vtr's web library takes and gives JSON through it. But a program has to bring
much of its own: the arena, the way to a member, the place where the text goes.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto notes = vtr::alloc::arena_from(vtr::alloc::default_heap);` breaks 1: an arena, in
  a program whose texts need none. Wanted:
  `const auto wanted = json::read<settings>(text);`, which keeps what it needs beside the
  struct.
- `static constexpr auto json = json::fields("host", &settings::host, "port", &settings::port,`
  breaks 1: every name stands there twice. Wanted: `json::fields<settings>()`, once
  compilers can list the members of a struct.
- `wanted->workers.value_or(4)` breaks 3: the default is not where the member is. Wanted:
  `int workers = 4;` and a word in `json::fields` that lets it be absent.
- `json::describe(wanted.error().code)` breaks 2: it says `output buffer full` when the
  arena has no more memory for reading, and when your `write` gave `false`. Wanted: a text
  that names which.
- `const auto line = 1 + std::ranges::count(before, '\n');` breaks 4: every program that
  reads a file needs this function. Wanted: `json::place_of(text, wanted.error())`, with a
  line and a column.
- `bool find(json::reader& in, std::string_view name) {` breaks 4: the way to one value is
  yours to write. Wanted: `in.find("now")`.
- `const std::string_view element = text.substr(start, in.offset() + in.text().size() - start);`
  breaks 3: from the reader to a struct the way goes through offsets, and over each object
  twice. Wanted: `json::read_next<hour>(in, notes)`.
- `struct string_sink {` breaks 1: everybody with a heap writes these ten lines. Wanted:
  `const std::string text = json::to_text(r);`.
- "containers that allocate" breaks 4: most programs keep their data in `std::string` and
  `std::vector`. Wanted: both as members, where there is a heap.
- "Pretty-printing, a document tree" breaks 4: settings that a person will read again
  should not be one line. Wanted: an indentation in `json::writer_options`.
