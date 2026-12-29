# json: JSON straight into your struct, or the line that is wrong

Somebody typed `80800` as the port, or `"8080"` with quotes, or `prot`. All three are
perfectly good JSON. Here you write the struct, and get it filled, with every value in the
range of its type, or the line and the member that are wrong, ready to print.

This is for a program that takes JSON from people and from other programs, a file of
settings, a saved list, a message to a device, and knows what should be in it.

One header serves a program with a heap, with `std::string` and `std::vector`. With
`std::string_view` and `std::span` in their place, [it needs none](#without-a-heap): then
all that a text can take is the memory that you gave, whoever wrote it, and it runs on a
board without an operating system. That is what this library has over others.

**When you have an ordinary computer and speed is what counts, look at
[glaze](https://github.com/stephenberry/glaze) first.** It reads into structs too, also
reads comments, finds the names of enumerations itself, and is, by its own figures,
faster. What you do not get here:

- It builds no tree. To look around in JSON whose shape you do not know, or to change one
  value of a file, take [nlohmann/json](https://github.com/nlohmann/json) (its
  `ordered_json` keeps the order of the members).
- The whole text has to be in memory, and comments are refused.
- A struct cannot hold a `std::unordered_map` or itself.
- It needs C++23 and exceptions: with `-fno-exceptions` it does not compile.
- The highest speed: a `json::reader` goes through some 300 MB of ordinary records a
  second on a laptop of 2014 ([measured](README.md#benchmarks)). For gigabytes, take
  [simdjson](https://github.com/simdjson/simdjson).

## A first program

A server reads its settings from a file that somebody writes by hand.

<!-- example: examples/json_first.cpp -->
```cpp
// Reads a server's settings from a file, or says where the file has a mistake:
// json_first server.json
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <vtr/core/output.hpp>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  unsigned workers = 4;

  static constexpr auto json =
      json::members(json::or_default(&settings::workers), json::refuse_unknown);
};

int main(int argc, char** argv) {
  const char* name = argc > 1 ? argv[1] : "server.json";
  std::ifstream file(name, std::ios::binary);
  std::ostringstream all;
  if (!file || !(all << file.rdbuf())) {
    std::println("{}: cannot be read, or is empty", name);
    return 1;
  }
  const std::string text = all.str();

  const auto wanted = json::read<settings>(text);
  if (!wanted) {
    std::println("{}:{}", name, json::explain(text, wanted.error()));
    return 1;
  }
  std::println("{}, port {}, {} workers", wanted->host, wanted->port, wanted->workers);
  return vtr::end_of_output();
}
```

<!-- output: examples/json_first.out -->
```text
$ cat server.json
{
  "host": "caf\u00e9.example",
  "port": 8080
}
$ ./json_first server.json
café.example, port 8080, 4 workers
$ ./json_first large.json
large.json:3:11: number out of range (/port)
    "port": 80800
            ^
$ ./json_first quotes.json
quotes.json:3:11: value of the wrong type (/port)
    "port": "8080"
            ^
$ ./json_first typo.json
typo.json:3:3: unknown member (/prot)
    "prot": 8080
    ^
$ ./json_first short.json
short.json:3:1: required member missing (/port)
  }
  ^
```

`json::members()` takes the names from the struct: `host`, `port`, `workers`. The struct's
own member has to be called `json`, like the namespace here; C++ keeps the two apart.
`read` gives a `std::expected`: the struct, or why there is none. Four things to know:

- **Every member has to be in the text,** unless you say otherwise with
  `json::or_default(&settings::workers)`: then it may be absent, and keeps the `4` that
  stands in the struct. One `or_default` takes several members. A `std::optional` may be
  absent too, and is empty then, even if you gave it a value.
- **`json::refuse_unknown` is what catches `prot`.** Without it, members that the struct
  does not have are skipped. That is what you want for answers from a service that may
  grow.
- **When you rename a member, you rename it in the JSON,** and one that you add later is
  in the JSON, too. In a program's own file that is fine. For what strangers read, or when
  the names have to differ, list them:
  `json::fields("host", &settings::host, "port", &settings::port)`. What you leave out of
  the list is not touched. `or_default` stands there around its member, behind the name,
  `"workers", json::or_default(&settings::workers)`, and `refuse_unknown` at the end.
- **Text from strangers:** limit its length before you read it
  ([how much memory it takes](#how-much-a-text-can-take)).

What you get owns all that it holds, so the text may go. `<vtr/json/json.hpp>` has all
that this page uses down to [Without a heap](#without-a-heap). Link `vtr::json`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## One word out of a few

A level, a color, a mode: in the file it is a word, and in your program an `enum`. Write
the words once, in a function beside it:

<!-- example: examples/json_names.cpp#names -->
```cpp
enum class level { debug, info, error };
constexpr auto json_names(level) {
  return json::names("debug", level::debug, "info", level::info, "error", level::error);
}

struct logging {
  level everything = level::info;
  std::map<std::string, level> parts;
  static constexpr auto json =
      json::members(json::or_default(&logging::everything, &logging::parts));
};

void take(std::string_view text) {
  if (const auto wanted = json::read<logging>(text))
    std::println("{}", json::to_text(*wanted));
  else
    std::println("logging:{}", json::explain(text, wanted.error()));
}
```

<!-- output: examples/json_names.out -->
```text
{"everything":"info","parts":{"network":"debug"}}
logging:1:46: none of the names debug, info, error (/parts/network)
  {"everything": "error", "parts": {"network": "verbose"}}
                                               ^
```

The mistake says which words there are, and the `json::mistake` has them in `names`.
Upper and lower case differ. Two values with one name, or one value under two, do not
compile. A value that you left out is found when it is written: `to_text` throws
`vtr::invalid_argument`, `value without a name`. For an `enum` inside a class, write
`friend` before the `constexpr`.

## Read lists, save them again

A backup tool has a list of folders, each with a list of its own:

<!-- example: examples/json_backup.cpp#settings -->
```cpp
struct folder {
  std::string path;
  std::vector<std::string> skip;
  static constexpr auto json = json::members();
};

struct settings {
  std::string target;
  std::uint16_t keep_days = 30;
  std::vector<folder> folders;
  static constexpr auto json =
      json::members(json::or_default(&settings::keep_days), json::refuse_unknown);
};

void use(std::string_view file, std::string_view text) {
  const auto wanted = json::read<settings>(text);
  if (!wanted) {
    std::println("{}:{}", file, json::explain(text, wanted.error()));
    return;
  }
  std::println("to {}, for {} days", wanted->target, wanted->keep_days);
  for (const folder& f : wanted->folders)
    std::println("  {}, without {} kinds of files", f.path, f.skip.size());
}
```

And back into a file that a person can read:

<!-- example: examples/json_backup.cpp#save -->
```cpp
settings mine{.target = "/mnt/disk", .folders = {{"/home", {"*.o"}}}};
std::println("{}", json::to_text(mine, json::indented));
```

Here are a good file, a text where a list belongs, a wrong name, a member that is missing,
a comma that is missing, half a file, an empty one, and at the end what is saved:

<!-- output: examples/json_backup.out -->
```text
to /mnt/disk, for 30 days
  /home, without 2 kinds of files
  /etc, without 0 kinds of files
type.json:5:30: value of the wrong type (/folders/1/skip)
      {"path": "/etc", "skip": "*.tmp"}
                               ^
typo.json:1:25: unknown member (/keep_day)
  {"target": "/mnt/disk", "keep_day": 7, "folders": []}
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
{
  "target": "/mnt/disk",
  "keep_days": 30,
  "folders": [
    {
      "path": "/home",
      "skip": [
        "*.o"
      ]
    }
  ]
}
```

| In the struct | In JSON |
|---|---|
| `bool`, `float`, `double`, any whole number type of up to 64 bits | `true`, `12.5`, `-3` |
| `std::string` | text |
| an `enum` with [names](#one-word-out-of-a-few) | one of the names, as text |
| `std::vector<T>` | a list |
| `std::map<std::string, T>` | an object with any names, each once |
| another struct with `json::members` or `json::fields` | an object |
| `std::optional` of one of these | the same, or nothing |
| `json::bounded<T, 8>`, `json::bounded<char, 32>` | a list of up to 8, a text of up to 32 bytes, kept in the struct itself |

`T` is any of these except a `std::optional`. The `std::pmr` containers work too, and a
container is filled as the struct was made with it, so one that has its memory from you
keeps it. A `std::unordered_map` does not compile, as a stranger could choose names that
make it slow.

What your program only writes may have any other list in it, a `std::set` or one of your
own, if it has `size()`, `begin()` and `end()`.

**A longest length** belongs beside the names:
`json::members(json::at_most(20, &wish::name))`. Those are elements of a list, or bytes of
a text, and an `é` has two. What is longer is refused as `array or string too long`, never
cut. A member that may be absent, too, has both words:
`json::or_default(json::at_most(20, &wish::name))`.

A member of any other type does not compile, `char` and `long double` among them; the
compiler's message has `check_member`, with the struct and the type behind it. A struct
has to stand outside of any function. For `members` it may have no base class,
constructor, private member or C array, and at most 32 members; otherwise the compiler
says that you should write `json::fields`. A struct that you cannot change is described by
a function beside it, in its namespace: `constexpr auto json_fields(json::type_t<point>)`,
which returns the same `json::members()` or `json::fields(...)`.

`explain` gives the line and the column, what is wrong, the member's name, counting lists
from 0, and the line itself with a mark. You get the first mistake only. A missing comma
is noticed at what comes next, and a missing member at the `}` of the object that has not
got it. Of a long line only 72 characters around the mistake are shown, and what
could speak to a terminal is a `?`, so the text may come from anybody. The parts are in
the `json::mistake`, if your program wants them: `code`, `offset`, `line`, `column` and
`pointer`.

`to_text(mine)`, without `json::indented`, writes it all on one line. An empty
`std::optional` is left out; `json::members(json::null_when_empty(&page::next))` writes
`"next":null` instead. It throws when your struct holds what JSON has not: a NaN, an
infinity or an `enum`'s value without a name (`vtr::invalid_argument`), or a text that is
not UTF-8 (`vtr::malformed_data`). What came out of a text never does, only what your
program put in, a default value of yours included. A `float` or a `double` gets the fewest
digits that read back as the same one, so 100000.0 becomes `1e+05`, which a whole number
member refuses.

**To save a file, write to a new one beside it and rename that,** so that a full disk or a
lost connection to it leaves the old one whole.

## Take one value out of a large answer

A service sends far more than you need. Name the value that you want:

<!-- example: examples/json_forecast.cpp#now -->
```cpp
void print_now(std::string_view text) {
  if (const auto degrees = json::read_at<double>(text, "/now/temperature"))
    std::println("now {} degrees", *degrees);
  else
    std::println("answer:{}", json::explain(text, degrees.error()));
}
```

And go through a list without keeping it, however long it is:

<!-- example: examples/json_forecast.cpp#hours -->
```cpp
struct hour {
  std::string at;
  double temperature = 0;
  static constexpr auto json = json::members();
};

void print_frost(std::string_view text) {
  for (const auto& next : json::each<hour>(text, "/hours")) {
    if (!next)
      std::println("answer:{}", json::explain(text, next.error()));
    else if (next->temperature < 0)
      std::println("{} degrees at {}", next->temperature, next->at);
  }
}
```

<!-- output: examples/json_forecast.out -->
```text
now -3.5 degrees
answer:1:1: required member missing (/now/temperature)
  {"error": "no such place"}
  ^
answer:3:81: unexpected end of text (/now)
   {"speed": 7.2, "from": "NW"}, "temperature": -3
                                                  ^
-4 degrees at 09:00
-6.5 degrees at 15:00
-1 degrees at 09:00
answer:1:48: value of the wrong type (/hours/1)
  {"hours": [{"at": "09:00", "temperature": -1}, "12:00"]}
                                                 ^
-4 degrees at 09:00
answer:7:55: unexpected end of text (/hours/2/sky)
  at": "15:00", "temperature": -6.5, "sky": "clear
                                                  ^
```

The first three lines and the marks below them are `print_now` with a good answer, with
another one, and with one that was cut off after the `-3` of `-3.5`. Then `print_frost`:
the good answer, a list with a text in it, and one that was cut off.

- **The name of a value is a path,** a JSON Pointer: `/now/temperature`, `/hours/0/at` for
  the first of a list, `""` for all of it. A `/` in a name is written `~1`, a `~` as `~0`.
  A value that is not there is `missing_member`, at the beginning of the object that has
  not got it.
- **`read_at` checks the whole text,** also behind the value. So half an answer is never
  believed, as you see, unless the answer is nothing but a number: `80`, cut from `8080`,
  is good JSON. To take two values, read a struct with both; `sky` and all that
  the struct does not have is skipped.
- **`each` reads as you go, so you may have used some elements before it finds a
  mistake.** The mistake is the last round. A loop that has seen none has seen a whole,
  good text. If that matters, as it does when each round pays somebody, look through the
  text once before: a first loop that only checks costs time and no memory.
- `each` keeps a view of the text. Hold the text in a variable of your own; one that ends
  with the line does not compile, if it is a `std::string`.

A list that is not there is a mistake, and an empty one has no round.

## Without a heap

On a board, or in a server that wants to know what each request takes, give the memory
yourself. This thermostat takes its plan out of a message:

<!-- example: examples/json_board.cpp#plan -->
```cpp
struct step {
  std::string_view at;
  float celsius = 0;
  static constexpr auto json = json::members();
};

struct plan {
  std::string_view name;
  std::span<const step> steps;
  static constexpr auto json = json::members(json::at_most(24, &plan::steps));
};

void take(std::string_view message) {
  json::room<plan, 512> memory; // whatever a message of 512 bytes says
  const auto wanted = json::read<plan>(message, memory);
  if (!wanted) {
    const std::string_view where = wanted.error().pointer;
    std::printf("refused%.*s: %s\n", static_cast<int>(where.size()), where.data(),
                json::describe(wanted.error()));
    return;
  }
  std::printf("%.*s\n", static_cast<int>(wanted->name.size()), wanted->name.data());
  for (const step& s : wanted->steps)
    std::printf("  %.1f from %.*s\n", static_cast<double>(s.celsius), static_cast<int>(s.at.size()),
                s.at.data());
}
```

- **`std::string_view` and `std::span` are for what you only look at,** as `std::string`
  and `std::vector` are for what you keep. A text stays where it is in the message, and is
  put into `memory` only if it has an escape, such as `\u00e9`. The elements of a list are
  put there, once and at their exact size. So keep both, the message and `memory`, as long
  as you use the struct. `read(text)` without the memory does not take such a struct.
- **`json::room<plan, 512>` has room for a plan out of any message of up to 512 bytes,**
  whoever wrote it. The size is computed while compiling: here it is 1,160 bytes, with
  room for all 24 steps. A longer message is read as well, until the room is full: then
  the error says `no memory left for the value`. `memory.clear()` makes it free for the
  next message.
- The `pointer` of an error lies in the room, too. Only when the message brings long names
  of its own can there be no place left for it: then it is empty, and `pointer_lost` is
  true.
- Anything with `allocate(bytes, align)` can stand in place of a room, such as an
  [arena](../../core/arena/USAGE.md). With `alloc::arena_from(alloc::default_heap)` it
  grows by itself, and you need not know how long a message gets.

`<vtr/json/bind.hpp>` has `read`, `read_next` and `write`, `<vtr/json/members.hpp>` the
call of the same name, and `<vtr/json/memory.hpp>` the room.

A `json::reader` goes through a text piece by piece, and stops where you want to read a
struct. This keeps one hour at a time:

<!-- example: examples/json_board.cpp#hours -->
```cpp
struct hour {
  json::bounded<char, 5> at;
  float celsius = 0;
  static constexpr auto json = json::members();
};

// Empty: the text is broken or has no hours, and `in` knows which.
std::optional<hour> coldest(json::reader& in) {
  std::optional<hour> found;
  if (!in.find("hours") || in.next() != json::token::begin_array)
    return std::nullopt;
  while (in.more()) {
    json::room<hour, 100> memory;
    const auto next = json::read_next<hour>(in, memory);
    if (!next)
      return std::nullopt;
    if (!found || next->celsius < found->celsius)
      found = *next;
  }
  return found;
}
```

<!-- output: examples/json_board.out -->
```text
café
  21.0 from 06:00
  16.5 from 22:30
refused/steps/0/celsius: value of the wrong type
coldest at 15:00: -6.5
byte 69: value of the wrong type
byte 41: unexpected end of text
no hours
```

`find` goes to a member of the object that comes next, and skips the others. `more` says
whether the list goes on. It is false after a mistake as well, so the loop ends; ask
`in.failure()` afterwards. **Only what the reader went past is checked:** this program
does not look at what stands behind the list. To check that too, go on until `in.next()`
gives `json::token::end`, or `json::token::error` if it is not good. Look for both, as
`end` never comes after an `error`.

A `find` that comes to nothing has read the whole object. Take a new reader to look for
something that may come earlier.

For all that has no struct, `in.next()` reads one piece and says what it is:
`begin_object`, `key`, `string`, `number`, `literal_true`, `literal_false`, `null`,
`begin_array`, `end_array`, `end_object`, `end`, or `error`. `in.text()` has its
characters, a text without its quotes and with its escapes as they stand;
`in.string_value(buffer)` gives the real one, and `json::to_double(in.text())` a number.
`in.skip()` goes to the end of a list, an object, or the value after a `key`.

## Write as you go

`write` takes the same structs, and writes into an array of yours:

<!-- example: examples/json_write.cpp#answer -->
```cpp
struct reading {
  std::string_view sensor;
  double celsius = 0;
  std::optional<std::string_view> note;
  static constexpr auto json = json::members();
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
beginning of the JSON and no more, and `failure()` says why.

For more than an array holds, say where the text goes. That is any type with this `write`,
which takes all of the bytes or gives `false`. Between `begin_array` and `end_array` you
write one element at a time, so a long list never has to be in memory as a whole:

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
{"station":"roof \"north\"","days":[{"sensor":"roof","celsius":1.5},{"sensor":"roof","celsius":3},{"sensor":"roof","celsius":4.5}]}
```

After the first failure nothing more is written, and the calls after it do no harm; a long
loop can ask `failure()` and stop. `value` takes text, numbers, `true`, `false` and
`nullptr`, and the writer sets commas and quotes. A `float` that you give to `value` is
written with the digits of a `double`; `single` has the short ones. When you forget an
`end_object`, `complete()` is false and `failure()` is empty: look before you use
`*failure()`. If you write the same name twice into an object, it is there twice.
`json::basic_writer<file_sink, json::writer_options{.indent = 2}>` writes for people.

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
| `too_long` | `array or string too long` | more than `at_most` or a `json::bounded` allows; for a list, `pointer` ends with the first that is too many |
| `unknown_name` | `none of the names` | a word that the `enum` has no value for, or in the wrong case; `explain` adds which there are |
| `unnamed_value` | `value without a name` | writing a value of an `enum` that its `json::names` leaves out |
| `missing_member` | `required member missing` | also when only `Port` is there, as names have to match exactly; with `json::refuse_unknown` that is `unknown_member` |
| `duplicate_member` | `member named twice` | a member of the struct, or a name of a map, twice in one object; skipped ones are not checked for this |
| `unknown_member` | `unknown member` | a name that is not in the struct, with `json::refuse_unknown` |
| `invalid_utf8` | `invalid UTF-8` | reading or writing text that was saved as Latin-1. What `read` gives you is always good UTF-8, and can be written again |
| `too_deep` | `nesting too deep` | lists in lists in lists: for `read`, 16 levels more than the struct itself has are allowed; for a `json::reader`, 64 in all |
| `overflow` | `no memory left for the value` when reading, `output buffer full` when writing | the room you gave is too small, or your `write` gave `false`. A full disk often shows only at `fflush` or `fclose`, when `complete()` is already true: check those too, as `write_report` does |
| `not_finite` | `number is not finite` | writing a NaN or an infinity, which JSON does not have |

A failed `read` gives you no half-filled struct, and all of the text is checked, also what
is skipped. An absent `std::optional` and one that is `null` look the same afterwards,
unless you gave it `or_default`: then only `null` empties it. `to_text` leaves an empty
one out, so when that is read again, it has the default. **When the heap is full, the
containers throw `std::bad_alloc`,** as they do in your own code, and `to_text` throws
`vtr::out_of_space`.

When you call the writer in an order that gives no JSON, for example `value` in an object
without `key` before it, the program ends as it does for a failed `assert`: that is a
mistake in the program and not in its data. It also ends at the 65th list or object inside
the others. If your data decides how deep it goes, ask the writer's `depth()` first.

### How much a text can take

The text decides how much memory is taken, but its length bounds it. For each byte of a
text built to take the most:

| The list | Bytes taken for each byte of text |
|---|---|
| `std::vector<int>`, from `[0,0,...]` | 2 |
| `std::vector<double>`, the same | 4 |
| `std::vector<std::string>`, from `["","",...]` | 11 |
| structs of 1,012 bytes **that need no member**, from `[{},{},...]` | 336 |

The last is the one to look out for: 64 KB become 21 MB. One member that has to be there
mends most of it, `at_most` all of it. `json::most_memory<settings>(64 * 1024)` computes
the bound for your struct, for a `static_assert` beside the longest length that you allow.
**It cannot count what your own default values take:** a member `std::string note =
long_text;` takes that memory again for each struct in a list. There is no limit that you
did not set.

What the numbers are hardly matters for the time: 64 KB of `8e307` took 0.3 ms to read (a
Ryzen 9 5950X with other work on it), and 64 KB of numbers with twenty digits, built to be
slow, would take about 6 ms. A text can hold a zero byte, as `\u0000`, which ends a C
string early.

**Stack:** it does not depend on the text. `read` keeps the struct twice while it works,
and up to three times in a build without optimization. With a small struct that has a
`double` it took up to 3.3 KB in all on x86-64; we have not measured it on a
microcontroller. A `json::bounded<item, 1000>` is as large as 1000 items, whether they are
there or not.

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

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web servers read every JSON body with it, and its parser is fuzzed and tested with
the cases of [JSONTestSuite](https://github.com/nst/JSONTestSuite). It is experimental: a
name may still change.
