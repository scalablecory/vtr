// Expected exit status: 42.
#include <coroutine>
#include <cstring>

struct object {
  struct promise_type {
    object get_return_object() { return {42}; }
    std::suspend_never initial_suspend() { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
    // Clears the coroutine state instead of freeing it: a later read of it gives 0.
    static void operator delete(void* p, std::size_t n) { std::memset(p, 0, n); }
  };
  int value;
};

object coroutine() { co_return; }

int main() { return coroutine().value; }
