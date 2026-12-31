# GCC's false "store to null pointer" under two sanitizers

GCC 14.2 with `-fsanitize=address,undefined` together and `-DVTR_ASYNC_FRAMES=1` reports
"store to null pointer" at `async_frame.hpp:175` and `:178`. The address is there and the
store is made: the program below prints "made" and "given back: yes". In the code that GCC
makes, the `lea` of the thread-local's address sets no flags, and the `je` behind it reads
those of ASan's shadow check. Clang 20 doesn't report it.

```cpp
#include <cstdio>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/json/writer.hpp>
static bool stored = false;
struct sink {
  int* n;
  bool write(std::string_view s) noexcept { *n += static_cast<int>(s.size()); return true; }
};
[[gnu::noinline]] void look() { stored = vtr_async_current != nullptr; }
vtr::task<void> rows(int& n, int count) {
  look();
  vtr::json::basic_writer<sink> w(sink{&n});
  w.begin_array();
  for (int i = 0; i < count; ++i)
    w.value("a row that is longer than nothing");
  w.end_array();
  co_return;
}
int main() {
  int n = 0;
  (void)vtr::start_detached(rows(n, 3));
  std::printf("%d bytes; the store was %s, and given back: %s\n", n, stored ? "made" : "LOST",
              vtr_async_current ? "no" : "yes");
}
```

Open: whether `bug-reports/gcc/` gets a draft. Nothing was sent anywhere.
