# GCC 14: a local constant that shadows a namespace-scope function, in a pack lambda

- **Observed:** 2026-12-15. GCC 14.2.0 (Ubuntu 14.2.0-4ubuntu2~24.04.2, `/usr/bin/g++-14`)
  crashes; GCC 13.3 (`/usr/bin/g++`) and Clang 20 (`/usr/bin/clang++-20`) compile it.
- **Found by:** hello-web, when `examples/hello-web/hello.cpp` defined a function named
  `count` at namespace scope: the instantiation of json's
  `libraries/formats/json/include/vtr/json/detail/bind_read.hpp` (`binder::object`, whose
  local `constexpr std::size_t count` sizes the `seen` array that a lambda over an index
  pack reads) failed with `internal compiler error: in tsubst_expr, at cp/pt.cc:21495`.
- **Reproduced:** yes, with no vtr headers, at -O0 and -O2:

```cpp
#include <cstddef>
#include <utility>

int count(int&);  // remove this line and GCC 14 compiles the file

template <class T>
struct binder {
  template <class M>
  bool object(M&) {
    constexpr std::size_t count = sizeof(M);
    bool seen[count == 0 ? 1 : count]{};
    bool ok = true;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)(([&] { return seen[I]; }() && ...));
    }(std::make_index_sequence<count>{});
    return ok;
  }
};

int main() {
  int m = 0;
  return binder<int>{}.object(m);
}
```

`/usr/bin/g++-14 -std=c++23 -c repro.cpp` reports the ICE at the array's declaration.

## What triggers it

All of these at once: a member function template; a local `constexpr` constant whose
value depends on the template parameter; an array whose bound is an expression of that
constant; a generic lambda over an index pack, with a nested lambda in a fold that reads
the array; and a function of the same name as the constant at namespace scope, visible at
the point of instantiation. Without the namespace-scope function it compiles.

## What we do

Work around it; GCC is used as it is (no patch, no report from here: bugzilla refuses
automated clients). hello.cpp names its coroutine `stocked`, not `count`. An
application may name a function `count`, so json works around it in `binder::object`: a
rename alone would not do, since any local name can collide (a `static constexpr`
description named `desc`, read as `desc.size` in the bound, crashes the same way beside a
function `desc`). The bound and the index packs use a qualified variable template,
`detail::member_count<M>`, which no application function shadows; the repro above with
that change compiles. `json_fields_test` declares functions `count`, `desc` and `seen` at
namespace scope, and with the old header GCC 14.2 crashes compiling it, so the linux-gcc
build is the regression check.
