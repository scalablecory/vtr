# unwind tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/unwind/tests/mutations.json`; the
`hal/` save and restore and the ABI layers with the QEMU test as oracle): all killed but
two. A 64-bit host cannot reach the search table's count bound (the reader's bounds refuse
the same read; it guards a 32-bit `size_t`), and the Cortex-M restore sets the Thumb bit,
which every installed pc already has.

## On the host

Over hand-written tables, for every architecture (`unwind_*_test.cpp`):

- LEB128 and pointer forms; CIE and FDE parsing with every malformed, truncated and
  unsupported case; every call frame instruction; every expression operation and bound;
  the search table and the scan.
- Walks on x86-64, AArch64 and RV32 stacks: trap frames, expression rules, loops and broken
  loads.
- The two-phase engine with a scripted personality: raise, resume, forced unwind,
  backtrace, every fatal path.
- The EHABI: `unwind_ehabi_table_test` has every entry form and unwinding instruction and
  every malformed, truncated and unsupported encoding; `unwind_ehabi_raise_test` its
  engine, and the exception frame a backtrace crosses, in each of its forms and refusals.

`hal/x86_64`'s `x86_64_unwind_frames_test` walks the host test binary's own
compiler-emitted tables and resumes a caller with its callee-saved values intact and the
word below its stack pointer unwritten. `tools/tests/test_unwind_restore.py` checks that
every architecture's restore switches the stack pointer last and then only jumps.

## In images

- `unwind_frames_qemu` (`tests/freestanding/unwind_frames.cpp`) boots on kvm-x86_64,
  qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and qemu-cortex-m: a backtrace, a
  two-phase raise through compiler-emitted landing pads to a `catch (...)`, a forced
  unwind, an unhandled raise and a backtrace ending at a frame with no table, on real
  frames, through `cxxabi`'s personality routine.
- `interrupt_hook_qemu` (`tests/freestanding/interrupt_hook.cpp`, all five) backtraces
  from inside an interrupt handler: the walk passes one frame marked as interrupted and
  returns into `main`, and on all but Cortex-M it finds the interrupted code's stack
  pointer, callee-saved registers and return register, which a spin in assembly sets. The
  hook's `print_trace()` names the same functions through `symbolize.py`.
  `interrupt_hook_throw_qemu` throws there into `std::terminate`, and
  `interrupt_hook_unused_footprint` holds an image without a hook to none of this. The
  mutations are in the four HALs' specs.
- `guides_panic_qemu` boots the usage guide's program on kvm-x86_64 and checks that
  `symbolize.py` names the functions of its trace and of its crash.
