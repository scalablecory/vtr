#include <coroutine>
#include <cstdint>

struct task {
  struct promise_type {
    task get_return_object() { return {}; }
    std::suspend_never initial_suspend() { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
  };
};

struct alignas(8) aligned_type {
  char bytes[8];
};

int misaligned(const volatile void* p) { return reinterpret_cast<std::uintptr_t>(p) % 8 != 0; }

task coroutine(int& result) {
  volatile char before = 0;
  alignas(8) volatile char variable[8] = {};
  volatile aligned_type object = {};
  co_await std::suspend_never{};
  result = misaligned(variable) + 2 * misaligned(&object) + before;
}

int main() {
  int result = 0;
  coroutine(result);
  return result;
}
