// example.cpp with get_return_object_on_allocation_failure, which changes the symptom: the
// caller gets a stack slot nobody wrote. Expected exit status: 42.
#include <coroutine>
#include <new>

struct object {
  struct promise_type {
    object get_return_object() { return {42}; }
    static object get_return_object_on_allocation_failure() { return {1}; }
    std::suspend_never initial_suspend() { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
  };
  int value;
};

object coroutine() { co_return; }

int main() { return coroutine().value; }
