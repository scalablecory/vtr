# arena: take many small things, give them back at once

A request comes in. You read names out of it, make a list, build an answer, and a moment
later none of that is needed any more. An arena is memory for exactly this: it hands out
one piece after the other, very fast, and gives all of it back in one go. There is nothing
to free piece by piece, so there is nothing to forget.

## A first program

<!-- example: examples/arena_example.cpp -->
```cpp
// Name badges for two parties. All that one party needed goes back in one go.
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena.hpp>

using namespace vtr;

struct badge {
  std::string_view name;
  int table;
};

void print_badges(alloc::arena& party, int guests) {
  const auto badges = party.make_array<badge>(static_cast<std::size_t>(guests));
  if (badges.data() == nullptr)
    return; // the computer has no more memory
  for (int i = 0; i < guests; ++i) {
    char text[20]; // used again for each guest, so the arena keeps a copy
    const int length = std::snprintf(text, sizeof text, "guest %d", i + 1);
    const auto name = party.copy({text, static_cast<std::size_t>(length)});
    if (!name)
      return; // here too
    badges[static_cast<std::size_t>(i)] = {*name, 1 + i % 2};
  }
  for (const badge& b : badges)
    std::printf("[%.*s, table %d] ", static_cast<int>(b.name.size()), b.name.data(), b.table);
  std::printf("%d bytes\n", static_cast<int>(party.used()));
}

int main() {
  alloc::arena_memory memory; // one for the program
  for (const int guests : {3, 2}) {
    alloc::arena party(memory);
    print_badges(party, guests);
  } // badges and names go back here
}
```

<!-- output: examples/arena_example.out -->
```text
[guest 1, table 1] [guest 2, table 2] [guest 3, table 1] 93 bytes
[guest 1, table 1] [guest 2, table 2] 62 bytes
```

Four calls hand out memory, and each has its own way to say that there is no more:

| | gives | no memory |
|---|---|---|
| `make<T>(...)` | a `T*`, made from the arguments | `nullptr` |
| `make_array<T>(n)` | a `std::span<T>`, all zero or default | `data()` is `nullptr` |
| `copy(text)` | an `optional<string_view>`, to read | empty |
| `allocate(bytes)` | a `void*` to raw bytes, right for any ordinary type | `nullptr` |

For text that you want to change, take a `make_array<char>`. What they give is yours until
the arena ends or you call `party.release()`. `used()` counts the bytes handed out, and
`held()` those that the arena has taken for it.

An `arena_memory` is where arenas take their memory from, 4096 bytes at a time, and it
keeps one such page for the next arena. Make one for each thread, and an arena for each
job. **The memory must live longer than its arenas**, so make it first; nothing reports it
when it does not. An arena cannot be copied or moved: a function that returns something
from one takes the caller's `alloc::arena&`, as `print_badges` does.

An allocation takes [about 12 instructions](README.md#benchmarks) with Clang 20, and
giving all of them back one call. `std::pmr::monotonic_buffer_resource` is the standard's
arena. **Take that one if you want containers in it:** a `std::pmr::vector` works there
and not here. This one is for programs that must not throw
when memory runs out, have no standard heap, or want to take a part back, as in the next
program.

Link `vtr::arena`. The header is `<vtr/arena/arena.hpp>`, and the namespace `vtr::alloc`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take a part back

You do not know how long a list gets before you have read it, so link its parts:

<!-- example: examples/guest_list.hpp#read -->
```cpp
struct guest {
  std::string_view name;
  const guest* before; // the one who came before on the list
};

// Adds the names of a line such as "Anna,Ben" to the list. false: a name is empty, or there
// is no memory; the list is then as it was.
inline bool read_line(vtr::alloc::arena& notes, std::string_view line, const guest*& list) {
  const guest* longer = list;
  for (;;) {
    const std::size_t end = line.find(',');
    const auto name = notes.copy(line.substr(0, end));
    if (!name || name->empty())
      return false;
    longer = notes.make<guest>(*name, longer);
    if (longer == nullptr)
      return false;
    if (end == line.npos) {
      list = longer;
      return true;
    }
    line.remove_prefix(end + 1);
  }
}
```

A line can turn out to be broken when half of it is in the list. `mark` remembers where
the arena was, and `rewind` drops all that came after:

<!-- example: examples/arena_guests.cpp#rewind -->
```cpp
alloc::arena notes(memory);
const guest* list = nullptr;
for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
  const auto before = notes.mark();
  if (!read_line(notes, line, list)) {
    notes.rewind(before); // Chris and Dora were already in the arena: out again
    std::printf("not understood: %s\n", line);
  }
}
for (const guest* g = list; g != nullptr; g = g->before)
  std::printf("%.*s\n", static_cast<int>(g->name.size()), g->name.data());
```

<!-- output: examples/arena_guests.out -->
```text
not understood: Chris,Dora,,Emil
Finn
Ben
Anna
```

Chris and Dora are gone, and their bytes are used again. **Your own pointers do not
rewind.** `list` is right only because `read_line` changes it when the whole line is good,
and not before.

The newest piece can also grow where it is: `extend(piece, 100, 150)` makes 100 bytes at
the pointer `piece` into 150. It says `false` when something came after that piece, when
the page is full, and always when the piece did not fit into a page to begin with; then
allocate a new one and copy.

## Start on the stack

Most jobs are small. Give the arena some room of your own, and it takes a page only when
that is full:

<!-- example: examples/arena_room.cpp#room -->
```cpp
alloc::arena_memory memory;
alignas(16) std::array<std::byte, 1024> table; // on the stack
alloc::arena desk(table, &memory);

for (int letter = 1; letter <= 3; ++letter) {
  if (desk.allocate(400) == nullptr)
    return 1; // the computer has no more memory
  std::printf("%d bytes used of %d\n", static_cast<int>(desk.used()),
              static_cast<int>(desk.held()));
}
```

<!-- output: examples/arena_room.out -->
```text
400 bytes used of 1024
800 bytes used of 1024
1200 bytes used of 5120
```

Of the room, 48 bytes are the arena's own. The room must live longer than the arena, as
the memory must. Without `&memory`, the arena has the room and nothing else, and then
says no.

## Limit what strangers can take

A piece that does not fit into a page gets a block of its own size, and an arena grows
until the computer has no more memory. So the limit belongs on what you let in. The
length of a request is not enough: `items=20000000` is 14 bytes, and an array of so many
numbers takes 80 MB. **Each count that somebody sends needs a limit of its own**, before
the arena sees it:

<!-- example: examples/arena_order.cpp#count -->
```cpp
constexpr std::size_t most_lines = 100;

// Room for the lines of an order. data() is nullptr: too many lines, or no memory.
std::span<int> order_lines(alloc::arena& notes, std::size_t count) {
  if (count > most_lines)
    return {};
  return notes.make_array<int>(count);
}
```

Where all requests together must not use more than their share, give the arenas a pool of
pages and nothing else. The pool alone is no limit: when it is empty, the arena takes its
pages from the heap. `take` is where it asks, and this one always says no:

<!-- example: examples/arena_order.cpp#pages -->
```cpp
static vtr::fixed_buffer_pool<4096, 2> pages;
alloc::arena_memory memory{
    .pages = &pages,
    .take = [](void*, std::size_t, std::size_t) noexcept -> void* { return nullptr; }};
alloc::arena notes(memory);

int pieces = 0;
while (pieces < 100 && notes.allocate(1000) != nullptr)
  ++pieces;
std::printf("%d pieces of 1000 bytes, and then no more\n", pieces);
```

<!-- output: examples/arena_order.out -->
```text
an order of 3 lines: taken
an order of 20000000 lines: refused
8 pieces of 1000 bytes, and then no more
```

A piece larger than a page is then refused too. `pages` takes any `vtr::buffer_pool`, from
[`vtr::pools`](../pools/USAGE.md), so a program with a pool for its network packets can
let the arenas use that one.

## When it goes wrong

**Somebody keeps a piece after its arena has gone.** That is the one great danger:

<!-- example: examples/arena_late.cpp#late -->
```cpp
alloc::arena_memory memory;
std::string_view winner;
{
  alloc::arena first_party(memory);
  winner = first_party.copy("Anna").value_or("");
} // the name goes back here
alloc::arena second_party(memory);
(void)second_party.copy("Otto");
std::printf("the winner is %.*s\n", static_cast<int>(winner.size()), winner.data());
```

<!-- output: examples/arena_late.out -->
```text
the winner is Otto
```

Nothing reports it, and AddressSanitizer does not either, because the page is still in
use. Copy what must live longer into a `std::string`, or into an arena that lives longer.
In a test, `test_memory`, as below, overwrites the pages that go back, but not a room of
your own.

- **You put a `std::string` or a `std::vector` in.** It does not compile: "an arena runs
  no destructor". Put a `string_view` of a `copy` there, or a span from `make_array`.
- **You asked for none.** `make_array<T>(0)` succeeds with an empty span, so ask whether
  `data()` is `nullptr`, not whether the span is empty.
- **You rewind to a mark that is no longer there**, after `release` or an earlier rewind.
  The program ends with `vtr panic: arena: rewind to a position already rewound past`, but
  only if a page went back in between. Within one page nobody notices, and pieces that you
  still use are handed out again. A mark of another arena is not noticed either, and one
  of an empty arena drops all that yours has.
- **The memory or the room is gone before the arena.** The arena then reads and writes
  where something else may be. Only a pool of pages that goes first ends the program.
- **An arena lives as long as the program.** It never gets smaller by itself. Release it
  after each round of work.
- **Two threads share an arena or an `arena_memory`.** Nothing is locked, and nothing
  notices. Give each thread its own memory. On one thread, any number of arenas can use
  the same one at the same time.

## Testing your program

What does your code do when there is no memory? `test_memory`, from
`<vtr/arena/testing/memory.hpp>`, can refuse any one allocation, so try them all:

<!-- example: examples/arena_guests_test.cpp#test -->
```cpp
// Whether "Anna,Ben" is read when the allocation with this number fails. 0: none fails.
bool reads(alloc::testing::test_memory& memory, std::size_t fails) {
  memory.takes = 0;
  memory.fail_at = fails;
  alloc::arena notes(memory);
  const guest* list = nullptr;
  return read_line(notes, "Anna,Ben", list) && list->name == "Ben" && list->before->name == "Anna";
}

int main() {
  alloc::testing::test_memory memory;
  const bool right = reads(memory, 0);
  const std::size_t allocations = memory.takes;

  int refused = 0;
  for (std::size_t fails = 1; fails <= allocations; ++fails)
    refused += reads(memory, fails) ? 0 : 1;
  std::printf("read: %s; without memory, %d of %d said so; blocks left over: %d\n",
              right ? "yes" : "no", refused, static_cast<int>(allocations),
              static_cast<int>(memory.live));
}
```

<!-- output: examples/arena_guests_test.out -->
```text
read: yes; without memory, 4 of 4 said so; blocks left over: 0
```

`takes` counts the allocations, `live` those that have not gone back. Here each piece is a
block of its own, so that each can fail; a real arena takes far fewer. When a block goes
back it is overwritten with `0xdd` and freed, so AddressSanitizer finds a piece that is
used too late.

A function under test takes an `alloc::arena&` or an `alloc::arena_memory&`, and a
`test_memory` can be passed for the second. For an arena with a room of its own, which
wants a pointer, name it first: `alloc::arena_memory& m = memory;`, then `&m`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web server keeps each request in one of these. For that it is complete; as a
general tool it lacks containers.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const guest* before; // the one who came before on the list` breaks 4: a list that
  grows has to be linked by hand, and comes out last first. Wanted:
  `alloc::arena_vector<guest>`, or that a `std::vector` takes an arena.
- `if (badges.data() == nullptr)` breaks 1: three calls say no in three ways, and an empty
  span is a trap. Wanted: `if (!badges)`, for all three.
- `winner = first_party.copy("Anna").value_or("");` breaks 3: the text looks like any
  other `string_view`, and reads as somebody else's name later. Wanted: a debug build that
  overwrites what goes back, as `test_memory` does.
