# [WinEH] A value that differs by throwing call is lost on its way to an outer cleanup: a destructor acts twice

Status: not reported by us; the defect is known as
[#230940](https://github.com/llvm/llvm-project/issues/230940) (2026-10-11), with a
proposed fix in [#230942](https://github.com/llvm/llvm-project/pull/230942), open and
without a review when this was written (2026-12-28). Their example has a wrong number
after a nested rethrow. This one adds a program where a destructor acts twice. The text
was written with an AI assistant.

Clang for `x86_64-pc-windows-msvc`, from `-O1` on, can lose a variable's value while an
exception passes a `try` whose handlers do not take it. A guard that has been told to
stand down then acts all the same in its destructor. No warning is given.

## Verify in one minute

`example.cpp` needs no header. It should exit with 1, the number of times that the guard
acted.

```cpp
__declspec(noinline) void run(int key) {
  guard g;       // bool on = true; end() acts once and clears it; ~guard() calls end()
  other o;       // its constructor may throw
  try {
    if (key) {
      g.end();   // acts, and clears `on`
      fail();    // throws an int
    }
    fail();
  } catch (long) {
  }
}
```

In a Visual Studio x64 command prompt:

```bat
clang++ --target=x86_64-pc-windows-msvc -std=c++20 -O1 example.cpp -o example.exe
example.exe
echo %errorlevel%
cl /nologo /std:c++20 /EHsc /O2 example.cpp
example.exe
echo %errorlevel%
```

Clang prints 2, `cl` prints 1.

## Results

Exit status; 1 is right. All were run on 2026-12-28. On Linux with
`'-D__declspec(x)=__attribute__((x))'`.

| Compiler, target | no optimization | O1 | O2 | O3 | Os |
|---|---|---|---|---|---|
| Clang 20.1.2, x86_64-pc-windows-msvc | 1 | **2** | **2** | **2** | **2** |
| Microsoft cl 19.37.32825, x64 | 1 | 1 | 1 | | |
| Clang 20.1.2, x86_64-pc-linux-gnu | 1 | 1 | 1 | 1 | 1 |
| GCC 14, x86_64-linux-gnu | 1 | 1 | 1 | 1 | 1 |

- Only read, not run: LLVM main at `f092be1bf5dd` (2026-12-28) has the same two functions.
  The issue says that 23.1.3 and main at `25a8bb510a51` fail.
- Not known: the first version that fails, and other targets. No older Clang was at hand.

## Cause

`llvm/lib/CodeGen/WinEHPrepare.cpp`, which gives each PHI at the entry of a handler or a
cleanup a slot on the stack. `run`, before the pass
(`-O1 -mllvm -print-before=win-eh-prepare -mllvm -print-after=win-eh-prepare`), is right.
`%12` is `on`, as it was at the call that threw:

```llvm
11:                                               ; preds = %10, %6
  %12 = phi i8 [ 1, %10 ], [ 0, %6 ]
  %13 = catchswitch within none [label %14] unwind label %23
23:                                               ; preds = %11
  %24 = cleanuppad within none []
  call void @"??1other@@QEAA@XZ"(ptr %2) [ "funclet"(token %24) ]
  cleanupret from %24 unwind label %25
25:                                               ; preds = %23, %1
  %26 = phi i8 [ %12, %23 ], [ 1, %1 ]
  %27 = cleanuppad within none []
  %28 = trunc nuw i8 %26 to i1
  br i1 %28, label %29, label %32                 ; ~guard(): act?
```

After the pass (`%2` is the slot of `%26`, `%3` that of `%12`):

```llvm
  store i8 1, ptr %2, align 1                     ; at the start, for the edge from %1
25:                                               ; preds = %13
  %26 = cleanuppad within none []
  call void @"??1other@@QEAA@XZ"(ptr %4) [ "funclet"(token %26) ]
  store i8 poison, ptr %2, align 1                ; should be a load of %3
  cleanupret from %26 unwind label %27
```

The store of poison is dropped, and the outer cleanup finds the 1 from the start.

1. `demotePHIsOnFunclets` goes through the blocks in order. A `catchswitch` block has no
   room for a load, so for `%12` `insertPHILoads` puts one before each use, and passes
   over uses in PHIs of other pads: "we'll insert loads and stores for it separately".
2. For `%26`, later, `insertPHIStores` writes `store %12` at the end of the inner cleanup.
   That is a new, ordinary use of `%12`, which nobody gives a load any more.
3. At the end `%12` is replaced by poison, "lingering uses on other EH PHIs" as the
   comment has it, and with them this store.

With the blocks in the other order, `%26` first, the code is right. So a small change of
the source, such as a `throw;` in the handler, can hide it.

It takes: two or more calls in a `try` with different values of a variable; no handler for
what is thrown; between the `try` and the variable's use an object with a destructor, or
an outer `try`; and an optimizer that keeps the variable in a register.

## Proposed fix

The pull request above, which first writes all stores and then replaces the uses. We did
not build it.

## Workaround

- Give the value no second state on the way out: a guard without a flag, whose scope ends
  where it should act.
- `volatile` on the flag, or its address given to a function that is not inlined, keeps it
  in memory.

## Where it is in this repository

A pass that looks for the pattern in the optimized code (`find_lost_values.cpp`) found
every case that the variants of the example showed at run time, and none of those that ran
right. What it said of the tree's Windows builds is in `plan/tools.md`, at "LLVM #230940".
