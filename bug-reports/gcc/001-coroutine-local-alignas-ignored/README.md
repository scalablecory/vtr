# [c++][coroutines] alignas on a coroutine's local variable is ignored, also for an alignment of 8

Status: not reported. The text was written with an AI assistant.

GCC gives a local variable of a coroutine a place in the coroutine frame by the variable's
type alone. An `alignas` on the variable is dropped without a warning, so the variable can
stand at any address that its type allows. `alignas` on the type works. An array of `char`
declared with `alignas(8)` is found at an odd address.

This is not the known defect of a frame that is allocated with too little alignment for an
over-aligned type (PR 104177): here the alignment is one that every allocation has.

## Verify in one minute

`example.cpp`, 30 lines. The program should exit with 0. 1 means that the variable with
`alignas(8)` is misaligned, 2 that the object whose type has it is.

```cpp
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
```

```sh
g++ -std=c++20 -Wall -Wextra example.cpp -o example && ./example; echo $?      # 1, should be 0
```

## Results

Exit status of the program at `-O0`, `-Og`, `-O1`, `-O2` and `-O3`; 0 is right.

| Compiler, target | all five levels | warnings with `-Wall -Wextra` |
|---|---|---|
| GCC 13.3.0, x86_64-linux-gnu | **1** | none |
| GCC 14.2.0, x86_64-linux-gnu | **1** | none |
| Clang 20.1.2, x86_64-pc-linux-gnu | 0 | none |

- All of the above was run on 2026-12-24. GCC 13 for aarch64-linux-gnu also gives 1, run at
  `-O0` only, under QEMU.
- Only read, not run: `gcc/cp/coroutines.cc` of 15.1.0, of the branches for 15 and 16, and
  of the main branch on 2026-12-24 makes the frame's field in the same way, so no release
  with a fix is known.
- Not known: the first version that fails.

## What the standard says

C++23 (N4950):

- [[dcl.align]/1](https://timsong-cpp.github.io/cppwp/n4950/dcl.align#1): "An
  *alignment-specifier* may be applied to a variable or to a class data member". The
  exceptions are bit-fields, function parameters and exception declarations. Coroutines
  are not among them.
- [/4](https://timsong-cpp.github.io/cppwp/n4950/dcl.align#4): "The alignment requirement of
  an entity is the strictest nonzero alignment specified by its *alignment-specifier*s, if
  any".
- [/2](https://timsong-cpp.github.io/cppwp/n4950/dcl.align#2): an extended alignment that is
  not supported in the context makes the program ill-formed. Ignoring it is no choice.
- [[basic.align]/2](https://timsong-cpp.github.io/cppwp/n4950/basic.align#2): "A
  fundamental alignment is represented by an alignment less than or equal to the greatest
  alignment supported by the implementation in all contexts". 8 is one here
  (`alignof(std::max_align_t)` is 16).

## Cause

Line numbers are of GCC 14.2.0's `gcc/cp/coroutines.cc`.

`register_local_var_uses` makes the frame's field for each local variable (line 3963) with
`coro_make_frame_entry` (line 3857), which is given the variable's type and builds a
`FIELD_DECL` of it. The variable's own `DECL_ALIGN` and `DECL_USER_ALIGN` are not passed
on, and nothing sets them on the field. A comment just before the call, on the main branch
too, says that this is open:

```c
      /* TODO: Figure out if we should build a local type that has any
	 excess alignment or size from the original decl.  */
```

By reading and not tried: setting the field's alignment from the variable
(`SET_DECL_ALIGN`, `DECL_USER_ALIGN`) would do for alignments up to that of the frame's
allocation. Above it PR 104177 has to be cured too.

## Related

GCC's bug tracker refuses automated reading, so its reports were read in search results and
in a mail archive only. Look at the two pages before anything is filed.

- [PR 114900](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=114900), "Overaligned locals in
  coroutines are not properly aligned" (2024-04-30, against 13.2.0): **it already names
  this defect** in passing, that GCC does nothing about an `alignas(n)` on a local variable.
  Its example uses an alignment of 8192. By the search results it was closed as a duplicate
  of PR 104177.
- [PR 104177](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=104177), "coroutine frame is not
  being allocated with the correct alignment": the frame's allocation. A
  [patch of 2024-09-18](https://mid.mail-archive.com/gcc-patches@gcc.gnu.org/msg351566.html)
  aligns the frame as its type asks. By the text of it, it does not touch a variable's own
  alignment, and a search of `coroutines.cc` on main does not find it.

So a new report would have to say why it is not that duplicate: a cure of the allocation
alone leaves the example above wrong. A comment on PR 104177 may serve better.

## Workaround

Put the `alignas` on a type, and make the variable of that type:

```cpp
struct alignas(8) aligned_type {
  char bytes[8];
};
```

It holds up to the alignment that the frame's allocation has.
