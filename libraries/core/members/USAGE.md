# members: do something with each member of a struct

C++23 cannot ask a struct what its members are called. This library can, for plain
structs, so that a function of yours works with any of them, and nobody keeps a list of
the members beside the struct.

To read or write JSON you do not need it: [`json`](../../formats/json/USAGE.md) has it
inside.

## A first program

What did somebody change in the settings? Each member that differs is printed under its
own name:

<!-- example: examples/members_changed.cpp -->
```cpp
// What did somebody change? Two values of one struct are compared member by member, and each
// one that differs is printed under its own name. The struct knows nothing of it, and a member
// that is added to it later is compared too.
#include <cstdio>
#include <string>
#include <tuple>
#include <utility>
#include <vtr/members/members.hpp>

namespace members = vtr::members;

struct settings {
  std::string folder = "/srv/files";
  int workers = 4;
  bool verbose = false;
};

std::string shown(const std::string& text) { return '"' + text + '"'; }
std::string shown(bool on) { return on ? "yes" : "no"; }
std::string shown(int number) { return std::to_string(number); }

template <class T>
void print_changes(const T& before, const T& after) {
  static_assert(members::fault_of<T>() == members::fault::none,
                "print_changes takes a plain struct of at most 32 members");
  constexpr std::size_t count = members::count_of<T>;
  const auto old = members::tie_members<count>(before);
  const auto now = members::tie_members<count>(after);
  const auto look = [&]<std::size_t I>() {
    constexpr auto name = members::name_of<T, I>;
    if (std::get<I>(old) != std::get<I>(now))
      std::printf("%.*s: %s, was %s\n", static_cast<int>(name.size()), name.data(),
                  shown(std::get<I>(now)).c_str(), shown(std::get<I>(old)).c_str());
  };
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    (look.template operator()<I>(), ...);
  }(std::make_index_sequence<count>{});
}

int main() {
  const settings before;
  settings after;
  after.workers = 16;
  after.verbose = true;
  print_changes(before, after);
}
```

<!-- output: examples/members_changed.out -->
```text
workers: 16, was 4
verbose: yes, was no
```

`tie_members` gives references to the members, in their order, and `name_of` their names.
Include `<vtr/members/members.hpp>` and link `vtr::members`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set a member by its name

Names come from outside, too: from a command line, a file, a table. Started as
`members_set workers=16 verbose colour=red`, this looks for each word among the members:

<!-- example: examples/members_set.cpp#set -->
```cpp
// Whether `name` is a member of `into` that takes `value`.
template <class T>
bool set(T& into, std::string_view name, std::string_view value) {
  static_assert(members::fault_of<T>() == members::fault::none, "set() takes a plain struct");
  const auto all = members::tie_members<members::count_of<T>>(into);
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    return ((members::name_of<T, I> == name && take(std::get<I>(all), value)) || ...);
  }(std::make_index_sequence<members::count_of<T>>{});
}
```

<!-- output: examples/members_set.out -->
```text
"colour=red" is no setting: workers=N, keep_days=N or verbose
16 workers, 30 days, verbose
```

`take` is an overload for each type that a member may have. A struct with a member of
another type does not compile, and the message names that type.

## When it goes wrong

A struct with a base, a constructor, a private member, an array written with brackets or
more than 32 members cannot be taken apart. Ask `fault_of<T>()` first, in a
`static_assert` with a message of yours, as `print_changes` does: without it the compiler
complains inside this library. For an array take `std::array`.

A name changes when somebody renames the member. Where the names leave the program (in a
file, in a database), that is a change of the file's form.

## Testing your program

All of this is done while compiling, so a `static_assert` can hold a test:
`static_assert(members::name_of<settings, 1> == "workers");` keeps a name that others
rely on.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

GCC 14 and Clang 20 are tested. Another compiler is refused with a message if it writes
its signatures differently.
