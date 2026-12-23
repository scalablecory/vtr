// example.cpp for Linux: the class has trivial_abi and a destructor, and the coroutine's body
// has a throw, which never runs. Expected exit status: 42.
#include <coroutine>
#include <cstring>

struct [[clang::trivial_abi]] object {
  struct promise_type {
    object get_return_object() { return {42}; }
    std::suspend_never initial_suspend() { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
    // Clears the coroutine state instead of freeing it: a later read of it gives 0.
    static void operator delete(void* p, std::size_t n) { std::memset(p, 0, n); }
  };
  ~object() {}
  int value;
};

object coroutine(bool fail) {
  if (fail)
    throw 1;
  co_return;
}

int main() { return coroutine(false).value; }
