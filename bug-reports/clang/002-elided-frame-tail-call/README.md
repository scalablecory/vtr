# [coroutines] CoroElide leaves `tail` on calls that reach the elided frame through memory: wrong code at -O2

Status: not reported. The text was written with an AI assistant.

When the heap allocation of a coroutine's frame is elided, the frame becomes an `alloca`
of the caller. A call that was marked `tail` while the frame was on the heap keeps the
mark unless one of its operands may point to the frame. The mark says that the callee does
not touch the caller's stack. A callee that finds the coroutine's handle in memory, as
every event loop does, resumes it there, and the optimizer drops or moves the caller's
accesses to the frame. The program crashes, or never sees that the coroutine has ended.

## Verify in one minute

`example.cpp`, 34 lines, needs only `<coroutine>`. It should exit with 42.

```cpp
std::coroutine_handle<> waiting; // await_suspend() stores the handle here

task coroutine() { co_await suspend{}; }

[[gnu::noinline]] void resume_waiting() { waiting.resume(); }

int main() {
  task t = coroutine();
  t.frame.resume(); // up to the co_await
  resume_waiting(); // to the end
  bool done = t.frame.done();
  t.frame.destroy();
  return done ? 42 : 1;
}
```

```sh
clang++ -std=c++20 -O2 example.cpp -o example && ./example; echo $?   # 139, should be 42
```

## Results

Exit status of the program; 42 is right, 139 is a segmentation fault. All were run on
2026-12-26, for `x86_64-linux-gnu`.

| Compiler | `-O0` | `-O1` | `-O2` | `-O3` | `-O2 -fno-optimize-sibling-calls` |
|---|---|---|---|---|---|
| Clang 20.1.2 (Ubuntu) | 42 | 42 | **139** | **139** | 42 |
| Clang main `d4d4ef3c8748` | 42 | 42 | **139** | **139** | 42 |
| GCC 14 | 42 | 42 | 42 | 42 | 42 |

- With `-fsanitize=address,undefined` at `-O1`, Clang 20.1.2 and GCC 14 exit with 42 and
  report nothing.
- Another local variable in `main` whose address escapes before the call hides the defect:
  the call is then not marked `tail`.
- Not known: the first version that fails, and other targets.

## The program is well-defined

- `t` owns the coroutine from its creation to `destroy()`, so its state lives as long as
  it is used.
- `resume()` is called on a suspended coroutine both times
  ([coroutine.handle.resumption]). The second handle is the one that `await_suspend` was
  given for the same coroutine.
- `done()` is called while it is suspended at its final suspend point
  ([coroutine.handle.observers]), where it is true.
- That a compiler may leave out the allocation ([dcl.fct.def.coroutine]/9) changes nothing
  that the program may observe.

## Cause

`main` just before CoroElide (`-O2 -mllvm -print-before=coro-elide -mllvm
-print-after=coro-elide -mllvm -filter-print-funcs=main`, Clang main, shortened). The frame
`%4` is on the heap, and `tail` is right:

```llvm
  %4 = tail call noalias nonnull ptr @llvm.coro.begin(token %0, ptr %3)
  store ptr @_Z9coroutinev.resume, ptr %4, align 8
  tail call void %5(ptr nonnull %4)          ; t.frame.resume(), stores %4 in @waiting
  tail call void @_Z14resume_waitingv()      ; resumes @waiting
  %6 = load ptr, ptr %4, align 8             ; done()
```

Just after it. The frame is an `alloca`. The first call has lost `tail`, the second has
not:

```llvm
  %0 = alloca [24 x i8], align 8
  store ptr @_Z9coroutinev.resume, ptr %0, align 8
  call void @_Z9coroutinev.resume(ptr nonnull %0)
  tail call void @_Z14resume_waitingv()
  %4 = load ptr, ptr %0, align 8
```

At the end `main` stores nothing into the frame any more, neither what `resume()` calls
nor where it goes on, and `done()` is false:

```llvm
  %1 = alloca [24 x i8], align 8
  store ptr %1, ptr @waiting, align 8
  tail call void @_Z14resume_waitingv()
  ret i32 1
```

1. `llvm/docs/LangRef.md`, `call`: "Both markers imply that the callee does not access any
   value derived from the caller's stack frame".
2. `removeTailCallAttribute` in `llvm/lib/Transforms/Coroutines/CoroElide.cpp` (line 104
   of `d4d4ef3c8748`) is there to restore that. It clears the mark only where
   `operandReferences` (line 90) finds a pointer operand that may alias the frame. A
   callee can also reach the frame through memory: here through a global variable, in a
   real program through the object that a device or a timer keeps.

## Possible fix

Not built and not tried: `removeTailCallAttribute` clears `tail` on every call that is not
`musttail`, or on every one that may run after the frame's address has escaped. The first
is simple, and costs what an ordinary escaping `alloca` in the function costs.
`llvm/test/Transforms/Coroutines/coro-heap-elide.ll` tests the marks on calls that have
the frame as an operand; a call without operands would belong beside them.

## Related

- [D94834](https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20210125/875499.html):
  no elision where `musttail` calls would pass the address of the frame.
- A search of the issues for "coroutine tail call alloca elide", and two web searches, on
  2026-12-26 found no report of this case.

## Workaround

Keep the loop that resumes others out of the function that creates the coroutine, and give
it the coroutine's owner by reference: `[[gnu::noinline]] void loop(task& t)`. The call
then has a stack address among its operands and is not marked `tail`.
`-fno-optimize-sibling-calls` also helps, for a whole file.
