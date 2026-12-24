# 0230: Throw traces on Windows

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13g
- Governs: `hal/windows/throw-trace-windows/`, `libraries/core/throw-trace/`

## Context

throw-trace (decisions 0105 and 0107) keeps the stack of every throw by the thrown object's
address. In an image and on Linux it replaces `__cxa_throw` and ends a record through the
object's destructor. Microsoft's runtime has neither: a C++ throw is a system exception, and
the object behaves differently.

- The object is on the stack of the thread that throws, not on a heap. Its address is
  reused at once.
- `std::current_exception` copies it to the heap, and `std::rethrow_exception` copies it
  back to the stack of whoever rethrows. One exception is up to three objects.
- `throw;` raises the same object again, and passes no object to the runtime's throw.

So a record has to follow the copies, and has to end when each of them does.

## Alternatives

1. **A vectored exception handler** (`AddVectoredExceptionHandler`), which the system calls
   for every exception. It needs no linker feature, and sees throws from other DLLs too. But
   it runs for every exception of the process, access violations and a debugger's included.
   Adding it allocates, at run time, in a program that may throw before. It sees neither the
   copies' ends nor a caught exception's end. Records could only be overwritten in turn, so
   an exception held for long would lose its trace, which decision 0107 rules out.
2. **Patching the runtime's code when the program starts**: writable code pages, which
   security products and Windows' own mitigations refuse.
3. **Replacing the runtime's functions when the program is linked**, as images do. The
   linker sends every call of a name to the replacement, those inside the runtime too when it
   is linked statically. Nothing runs that no throw asked for, and a program that does not
   select the capture has none of it. Chosen.

## Decision

- **1. The linker replaces seven functions**, with lld-link's `/wrap`. The names, checked
  with toolset 14.37.32822:
  - `_CxxThrowException`: every throw. Takes the stack and keeps it by the object.
  - `__DestructExceptionObject`: the end of a caught exception, also where an SEH
    `__except` takes it.
  - `__ExceptionPtrCurrentException`, `__ExceptionPtrRethrow`, `__ExceptionPtrDestroy` and
    `__ExceptionPtrAssign`: what a `std::exception_ptr` calls.
  - `RaiseException`: the only function that is told the address of a rethrown copy.

  Three more are used and not replaced: `__current_exception`, and
  `__FrameHandler3::CxxCallCatchBlock` and `__FrameHandler4::CxxCallCatchBlock`, whose
  addresses tell the runtime's frames from the program's.
- **2. A missing name stops the link.** The replacement calls the original by a name that
  only the linker defines, so a runtime that renames a function gives an undefined symbol,
  never a program without traces.
- **3. The runtime is the static one, and the linker LLD.** The calls inside a runtime DLL
  cannot be replaced, and records would then stay for good. Microsoft's link.exe has no
  `/wrap`, and only warns of an option it does not know. Both are refused when the build is
  configured, and the first again when the capture is compiled and linked.
- **4. One table for the process, under one lock**, with `hosted_slots` records: 32 on
  Windows, where one exception takes two or three while it is held and rethrown, against 16
  on Linux. Nothing is allocated. The stack is taken before the lock is, and nothing outside
  the capture's own source is called while it is held.
- **5. A record also ends without the runtime's word.** An exception can end unseen: its
  thread ends in the handler, or a handler of another runtime takes it. Its object was on the
  stack. So a throw first frees the records of objects below its own frame on the stack in
  use, where nothing lives; a thread that ends frees those on its stack; and a throw or a
  rethrow at an address replaces what is there, also when it has no trace to put.
- **6. The runtime's frames for a handler are left out.** A handler here is called on top of
  the stack that threw, through three functions of the runtime and the system, and the
  function it belongs to is on the stack once more. Those four are not kept. The rest is what
  Linux shows.
- **7. No source of the runtime is copied.** The capture has the names and signatures that
  linking needs, and the offsets of the public exception record. The layout of a
  `std::exception_ptr` is in no header; it is read as decision 0107's causes read it, each
  word checked against another before it is followed.

## Consequences

- web's error page shows traces on Windows, the awaiting coroutines included.
- Not traced: a throw inside a DLL with a runtime of its own.
- Two of LLD 20's `/wrap` habits need an `/INCLUDE` each in the capture's source: a wrapped
  function that no program part has loaded yet gives a false link error, and the wrapped
  `RaiseException`, which the runtime calls through its import, is dropped as unused. A later
  LLD can make them needless, not harmful.
- A new toolset is a new check of the names (item 2) and of the tests of
  `throw_trace_windows_test`, which fail where a function has the same name and does
  something else.
- Revisit when Microsoft's linker gets a like option, or when the DLL runtime is needed.

## Evidence

2026-12-23, toolset 14.37.32822, LLD 20.1.2, Windows 11 build 26300. Records in use at the
peak, by test: `web_error_test` 7, `throw_trace_causes_test` 4, `windows_error_page_test` 4,
`throw_trace_awaited_test` 2, `dns_connect_trace_test` 2; `throw_trace_test` fills the table
on purpose. All of those run on one thread. The cost of a throw is in the component's README.
