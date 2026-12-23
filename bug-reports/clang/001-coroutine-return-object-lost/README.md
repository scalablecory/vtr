# [clang][coroutines] Caller gets its return object from the freed coroutine frame when get_return_object returns the coroutine's own type

Status: not reported. The text and the patch were written with an AI assistant.

Clang can place the slot of a coroutine's return value in the coroutine frame. The caller
then receives what the frame holds after the coroutine has completed and freed it. No
warning is given. This happens for `x86_64-pc-windows-msvc` with a plain class, and, on
LLVM main, also on Linux with a `trivial_abi` class. Pull request #213580 fixed the case
where `get_return_object()` returns another type; the case where it returns the coroutine's
own type remains.

## Verify in one minute

`example.cpp`, 20 lines. The program should exit with 42.

```cpp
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
```

On Windows, in a Visual Studio x64 command prompt:

```bat
clang++ --target=x86_64-pc-windows-msvc -std=c++20 -O0 example.cpp -o example.exe
example.exe
echo %errorlevel%
cl /nologo /std:c++20 /EHsc /Od example.cpp
example.exe
echo %errorlevel%
```

Clang prints 0, `cl` prints 42.

On Linux, with a build of LLVM main (`linux.cpp` adds `trivial_abi`, a destructor and a
`throw` that never runs):

```sh
clang++ -std=c++20 -O0 linux.cpp -o linux && ./linux; echo $?      # 0, should be 42
```

## Results

Exit status of the program; 42 is right. The first three columns were compiled with
`-O0`, `-O1 -fno-inline` and `-O2 -fno-inline`, or `/Od`, `/O1 /Ob0` and `/O2 /Ob0`.

| Compiler, target | File | no optimization | O1, not inlined | O2, not inlined | O2 |
|---|---|---|---|---|---|
| Clang 20.1.2, x86_64-pc-windows-msvc | `example.cpp` | **0** | **0** | **0** | 42 |
| Clang main `d4d4ef3c8748`, x86_64-pc-windows-msvc | `example.cpp` | **0** | **0** | **0** | 42 |
| Microsoft cl 19.37.32825, x64 | `example.cpp` | 42 | 42 | 42 | 42 |
| Clang 20.1.2, x86_64-pc-linux-gnu | `example.cpp` | 42 | 42 | 42 | 42 |
| Clang main `d4d4ef3c8748`, Linux | `example.cpp` | 42 | 42 | 42 | 42 |
| GCC 14.2.0, x86_64-linux-gnu | `example.cpp` | 42 | 42 | 42 | 42 |
| Clang 20.1.2, x86_64-pc-linux-gnu | `linux.cpp` | 42 | 42 | 42 | 42 |
| Clang main `d4d4ef3c8748`, Linux | `linux.cpp` | **0** | **0** | 42 | 42 |
| GCC 14.2.0, x86_64-linux-gnu | `linux.cpp` | 42 | 42 | 42 | 42 |
| Clang main with `fix.patch`, both targets | all | 42 | 42 | 42 | 42 |

- All of the above was run on 2026-12-22. Both Clang rows for Windows use Microsoft's
  library 14.37 and LLD 20. On Linux, `example.cpp` is also right under ASan and UBSan with
  both compilers.
- `example.cpp` is right at `-O1` and `-O2` because `get_return_object` is inlined and the
  slot disappears. A `get_return_object` that is not inlined fails there as well.
- Only read, not run: the direct path has no mark in the sources of 22.1.8, 23.1.0 and
  23.1.8. The cleanup that exposes Linux (below) is in 23.1.0 and not in 22.1.8.
- Not known: the first version that fails on Windows, and other targets.

## What the standard says

C++23 (N4950), and the same paragraph numbers in C++20 (N4861):

- [[dcl.fct.def.coroutine]/7](https://timsong-cpp.github.io/cppwp/n4950/dcl.fct.def.coroutine#7):
  "The expression *promise*.get_return_object() is used to initialize the returned
  reference or prvalue result object of a call to a coroutine." The object belongs to the
  caller; it is not part of the coroutine state.
- [/11](https://timsong-cpp.github.io/cppwp/n4950/dcl.fct.def.coroutine#11): the coroutine
  state is destroyed when control flows off the end of the coroutine. That ends the
  promise, not the result object.
- [/10](https://timsong-cpp.github.io/cppwp/n4950/dcl.fct.def.coroutine#10):
  `get_return_object_on_allocation_failure()` supplies the return value only if the
  allocation function returns null. This matters for `uninitialized.cpp`, below.

## Cause

Line numbers are of commit `d4d4ef3c8748842256b4bfa5625201bb81afbc85` (2026-12-23).

`example.cpp` for Windows, before the coroutine is split (`-O0 -Xclang
-disable-llvm-passes -S -emit-llvm`, arguments shortened):

```llvm
  %retval = alloca %struct.object, align 4
  invoke void @"?get_return_object@..."(ptr %__promise, ptr sret(%struct.object) %retval)
  ...
  %coerce.dive = getelementptr inbounds nuw i8, ptr %retval, i64 0
  %15 = load i32, ptr %coerce.dive, align 4
  ret i32 %15
```

After (`-O0 -S -emit-llvm`), `%0` is the frame. The load comes after `operator delete(%0)`:

```llvm
  %retval.reload.addr = getelementptr inbounds i8, ptr %0, i64 20
  call void @"?get_return_object@..."(ptr %__promise.reload.addr, ptr sret(%struct.object) %retval.reload.addr)
  ...
  %coerce.dive = getelementptr inbounds nuw i8, ptr %retval.reload.addr, i64 0
  %3 = load i32, ptr %coerce.dive, align 4
  ret i32 %3
```

1. The slot is local because the function returns the class in a register. In the
   Microsoft ABI a member function returns the same class through a hidden pointer, so the
   slot's address is passed to `get_return_object` and escapes.
2. CoroSplit puts an escaped alloca on the frame to be safe
   (`llvm/lib/Transforms/Coroutines/SpillUtils.cpp`, comment at line 129), unless it is
   marked `coro.outside.frame` (line 451).
3. `GetReturnObjectManager` in `clang/lib/CodeGen/CGCoroutine.cpp` sets that mark on the
   return value in `EmitGroConv` (line 883), used when `get_return_object()` returns another
   type. `EmitGroInit` (line 788) handles the same type (`DirectEmit`) and does not.

On Linux the same member function returns in a register and the slot does not escape. On
main, `EmitDirectReturnObjectCleanup` (line 758) adds a cleanup that passes the slot to the
class's destructor, and it escapes there too. A class with a destructor has a local slot
only if it is `trivial_abi`.

`uninitialized.cpp` is the same defect with `get_return_object_on_allocation_failure()` in
the promise. That function writes the slot before the frame exists, so the splitter keeps
the stack slot as well and copies it. `get_return_object` writes the copy, the caller
gets the stack slot, which nobody wrote. On Windows it exits with garbage at `-O0` and `-O1
-fno-inline`, with both Clang versions.

## Proposed fix

`fix.patch`, against the commit above: `EmitGroInit` sets the same mark, through a helper it
shares with `EmitGroConv`. It adds the test `coro-gro6.cpp`.

- With it, the three programs here return 42 at every level, on both targets.
- `coro-gro6.cpp` fails without the fix, in both of its checks, and passes with it.
- The 82 coroutine tests in `clang/test/CodeGenCoroutines` and `clang/test/SemaCXX` pass.
  The rest of check-clang was not run.

What could be wrong with it: the mark promises that the slot is not used after a
suspension. Only the ramp function reads it. The new cleanup is outside the one that ends
the coroutine, so a resumed coroutine should not reach it either. A `trivial_abi` class that
counts constructions and destructions gave the same counts as GCC for a coroutine that
completes, one that throws before it suspends and one that throws after it was resumed.
The test covers Windows only.

## Related

- [#213580](https://github.com/llvm/llvm-project/pull/213580) (merged 2026-08-10, closes
  #49843): the same mark for the conversion path. It is not in 23.1.8.
- [#206392](https://github.com/llvm/llvm-project/pull/206392) (merged 2026-06-29): the
  cleanup that makes the slot escape on Linux.
- [#186728](https://github.com/llvm/llvm-project/pull/186728): the same kind of defect with
  another slot. Windows writes a caught exception to a stack slot that the splitter had
  moved to the frame.
- [#127499](https://github.com/llvm/llvm-project/issues/127499): the same for a parameter,
  cured with the same mark.
- A search of open and closed issues and pull requests on 2026-12-22 found no report of
  this case.

## Workaround

Return another type from `get_return_object()`, for example the coroutine handle, and let
the coroutine's class convert from it. Clang 20.1.2 is then right for Windows at `-O0`,
`-O1` and `-O2`. `always_inline` on `get_return_object()` is not enough: at `-O0` the result
is still wrong.
