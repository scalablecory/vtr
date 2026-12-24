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

Three calls do the work, and each has its own way to say that there is no more memory:

| | gives | no memory |
|---|---|---|
| `make<T>(...)` | a `T*`, made from the arguments | `nullptr` |
| `make_array<T>(n)` | a `std::span<T>`, all zero or default | `data()` is `nullptr` |
| `copy(text)` | an `optional<string_view>` of the copy | empty |

What they give is yours until the arena ends or you call `party.release()`. An
`arena_memory` is where arenas take their memory from, 4096 bytes at a time, and it keeps
one such page for the next arena. Make one for each thread, and an arena for each job.

To read 20 pairs of short texts into an arena and drop them again took 0.13 to 0.21 µs
here, and with a `std::vector` of `std::string`s 0.63 to 1.02 (Ryzen 9 5950X, Clang 20 and
GCC 14 at `-O2`, on a busy machine). `std::pmr::monotonic_buffer_resource` is the
standard's arena, at 0.24 to 0.27. **Take that one if you want containers in it:** a
`std::pmr::vector` works there and not here. This one is for programs that must not throw
when memory runs out, have no standard heap, or want to take a part back, as in the next
program.

Link `vtr::arena`. The header is `<vtr/arena/arena.hpp>`, and the namespace `vtr::alloc`.

## Take a part back

You do not know how long a list gets before you have read it, so link its parts:

<!-- example: examples/guest_list.hpp#read -->
```cpp
struct guest {
  std::string_view name;
  const guest* before; // the one who came before on the list
};

// Adds the names of a line such as "Anna,Ben" to those before. nullptr: a name is missing
// between two commas, or there is no memory.
inline const guest* read_line(vtr::alloc::arena& notes, std::string_view line, const guest* last) {
  while (!line.empty()) {
    const std::size_t end = std::min(line.find(','), line.size());
    const auto name = notes.copy(line.substr(0, end));
    if (!name || name->empty())
      return nullptr;
    last = notes.make<guest>(*name, last);
    if (last == nullptr)
      return nullptr;
    line.remove_prefix(std::min(end + 1, line.size()));
  }
  return last;
}
```

A line can turn out to be broken when half of it is in the list. `mark` remembers where
the arena was, and `rewind` drops all that came after:

<!-- example: examples/arena_guests.cpp#rewind -->
```cpp
alloc::arena notes(memory);
const guest* last = nullptr;
for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
  const auto before = notes.mark();
  const guest* longer = read_line(notes, line, last);
  if (longer == nullptr) {
    notes.rewind(before); // Chris and Dora were already in: out again
    std::printf("not understood: %s\n", line);
    continue;
  }
  last = longer;
}
for (const guest* g = last; g != nullptr; g = g->before)
  std::printf("%.*s\n", static_cast<int>(g->name.size()), g->name.data());
```

<!-- output: examples/arena_guests.out -->
```text
not understood: Chris,Dora,,Emil
Finn
Ben
Anna
```

Chris and Dora are gone, and their bytes are used again. Your own pointers do not rewind:
`last` still points to Ben only because the broken line went into `longer`.

The newest piece can also be made longer or shorter where it is, `extend(piece, 100, 150)`
from 100 bytes to 150, which says `false` if something came after it or the page is full.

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

Of the room, 48 bytes are the arena's own. Without `&memory`, the arena has the room and
nothing else, and then says no.

A piece that does not fit into a page gets a block of its own size, so there is no
largest one. **An arena has no limit either**: it grows until the computer has no more
memory. If strangers send you the text, limit what you read, not the arena.

A program with a page pool for its network packets can let the arenas use it too:
`alloc::arena_memory memory{.pages = &pool};` takes any `vtr::buffer_pool`, from
[`vtr::pools`](../pools/USAGE.md).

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
use. Copy what must live longer into a `std::string`. In a test, `test_memory`, as below,
overwrites what goes back.

- **You put a `std::string` or a `std::vector` in.** It does not compile: "an arena runs
  no destructor". Put a `string_view` of a `copy` there, or a span from `make_array`.
- **You asked for none.** `make_array<T>(0)` succeeds with an empty span, so ask whether
  `data()` is `nullptr`, not whether the span is empty.
- **You rewind to a mark that is no longer there**, after `release` or an earlier rewind.
  The program ends with `vtr panic: arena: rewind to a position already rewound past`, but
  only if a block went back in between. Within one page nothing happens at all.
- **An arena lives as long as the program.** It never gets smaller by itself. Release it
  after each round of work.
- **Two threads use one arena, or two arenas on one `arena_memory`.** Nothing is locked,
  and nothing notices. Give each thread its own memory.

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
  const guest* last = read_line(notes, "Anna,Ben", nullptr);
  return last != nullptr && last->name == "Ben" && last->before->name == "Anna";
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

`takes` counts the allocations, `live` those that have not gone back. Each is a block of
its own here, overwritten with `0xdd` and freed when it goes back, so AddressSanitizer
finds a piece that is used too late.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web server keeps each request in one of these. For that it is complete; as a
general tool it lacks containers.

- `const guest* before; // the one who came before on the list` breaks 4: a list that
  grows has to be linked by hand, and comes out last first. Wanted:
  `alloc::arena_vector<guest>`, or that a `std::vector` takes an arena.
- `if (badges.data() == nullptr)` breaks 1: three calls say no in three ways, and an empty
  span is a trap. Wanted: `if (!badges)`, for all three.
- `winner = first_party.copy("Anna").value_or("");` breaks 3: the text looks like any
  other `string_view`, and reads as somebody else's name later. Wanted: a debug build that
  overwrites what goes back, as `test_memory` does.
