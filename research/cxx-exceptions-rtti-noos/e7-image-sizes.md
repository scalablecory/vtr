# Image sizes before and after exceptions cross co_await (13j's E7)

What E7 cost the M1 images, in two steps measured apart:

1. **The executor loop made `noexcept`** (`exec::run`, `event_loop`, `drain`,
   `start_detached`, `make_detached`), as decision 0096 item 6 requires. After E6 one
   cleanup landing pad in `exec::run` ended in `_Unwind_Resume` and linked the whole
   two-phase unwinder into every image that runs the loop.
2. **`task<T>` propagates** (decision 0096 item 5): the promise keeps
   `std::current_exception()` in an `exception_ptr`, the awaiter rethrows it; `when_all`
   and `task_scope` keep their first child's; a detached task's escaping exception goes
   to its hook or panics. The store and the rethrow are out-of-line helpers shared by
   every coroutine (`detail::keep_current_exception`, `detail::rethrow_kept`), which
   saved about 2 KB per image against inlining them.

- **Observed:** 2026-12-14. "Base" is main after E6 (`7f8d3f2e`), built from a copy of
  that tree; "loop" is step 1 alone; "E7" is both. Built per preset with
  `research/cxx-exceptions-rtti-noos/e7_sizes.py`'s targets in each tree, ccache warm.
  Sizes do not depend on load.
- **Reproduced:** `e7_sizes.py measure OUT.json ELF...` per tree, then
  `e7_sizes.py compare BASE.json LOOP.json E7.json`. Groups as in `e6-image-sizes.md`;
  "unwinder" sums the symbols of `vtr::unwind` and `_Unwind_*`, "runtime" those of
  `vtr::cxxabi`, `__cxa_*`, the personality routines and `std::exception_ptr`'s members
  (`llvm-nm-20 -S`). Hosted programs are built by linux-clang and use libstdc++'s
  runtime, which is not counted.

## The images, base → loop → E7

| Image | text | unwind tables | LSDAs | unwinder | runtime | image | delta |
|---|---|---|---|---|---|---|---|
| kvm-x86_64/web_app_uefi | 293334 → 274550 → 309734 | 33280 → 31844 → 35320 | 1628 → 1556 → 3000 | 21510 → 3058 → 22743 | 2049 → 2049 → 3179 | 351450 → 330582 → 372878 | +21428 (+6.1%) |
| kvm-x86_64/web_app_uefi_tls | 557807 → 556751 → 578943 | 58360 → 58216 → 60372 | 3188 → 3144 → 5120 | 22597 → 21591 → 22800 | 2895 → 2895 → 3664 | 666355 → 665095 → 692555 | +26200 (+3.9%) |
| qemu-aarch64/web_app_uefi | 271760 → 253144 → 288144 | 22924 → 21876 → 24080 | 1936 → 1856 → 3352 | 21036 → 3132 → 22180 | 1688 → 1688 → 3228 | 317372 → 297508 → 337944 | +20572 (+6.5%) |
| qemu-aarch64-kernel/web_app_kernel | 287164 → 287164 → 322164 | 22772 → 22772 → 25056 | 1824 → 1816 → 3308 | 3324 → 3324 → 22444 | 1740 → 1740 → 3280 | 362656 → 362648 → 403168 | +40512 (+11.2%) |
| qemu-aarch64-kernel/web_app_rpi_3b | 373484 → 354868 → 400108 | 29472 → 28416 → 30916 | 4344 → 4240 → 7128 | 21404 → 3324 → 22444 | 1740 → 1740 → 3280 | 433684 → 413788 → 466320 | +32636 (+7.5%) |
| qemu-cortex-m/gpsdo_hat_fw | 70988 → 70988 → 70988 | 2164 → 2164 → 2164 | 0 | 4054 | 258 | 86912 → 86912 → 86912 | 0 |
| linux-clang/web_app_linux | 153581 → 153261 → 160749 | 16236 → 15932 → 17004 | 1472 → 1444 → 2616 | n/a | n/a | 186217 → 185557 → 195753 | +9536 (+5.1%) |
| linux-clang/web_app_tap | 238262 → 237926 → 248806 | 26524 → 26468 → 27676 | 1768 → 1736 → 3092 | n/a | n/a | 283802 → 283370 → 297542 | +13740 (+4.8%) |

## What the numbers say

- **The `noexcept` loop is worth 19 to 21 KB** to every image whose only landing pad
  that resumed was the loop's (`web_app_uefi` on both architectures, `web_app_rpi_3b`):
  the unwinder falls to the 3 KB that `_Unwind_Backtrace` and the frame decoder keep.
  `web_app_uefi_tls` keeps it: `tls::server`'s `answer` and `finish` and
  `tls::detail::core::set_write_key` throw `std::bad_variant_access` (an inlined
  `std::get` or `std::visit` on a variant that may be valueless; a standard-library throw decision 0096 item 11 keeps out of library code;
  E9's security sub-item).
- **Propagation brings the unwinder back for good**: `std::rethrow_exception` raises,
  and the coroutine bodies gain cleanup pads that end in `_Unwind_Resume` (in kvm
  `web_app_uefi`, the `.resume` functions of `http::connection`, `mdns::responder`,
  `web_app::app` and `when_all_run`). This is
  the accepted cost of item 5, so a footprint gate forbidding `_Unwind_Resume` holds
  only until E7, and it is not added. What guards the loop instead is
  `executor_exception_test`'s `static_assert`s that `run`, `drain`, `event_loop`,
  `start_detached` and `spawn` are `noexcept`.
- **Against the base (E6), E7 costs 20 to 26 KB on the UEFI and rpi images, and 40 KB on
  `web_app_kernel`**, which had no unwinder before. Of an image's growth over the loop
  step, about 19 KB is the unwinder and 1 to 1.5 KB the runtime (`exception_ptr`,
  dependent exceptions); the rest, 13 to 16 KB, is the compositions' own coroutines:
  each coroutine's handler (a call to `keep_current_exception`), a landing pad per
  await of a task, and in the `.destroy` clones the release of each elided promise's
  `exception_ptr`. LSDAs double (1.5 KB more). The hosted programs, which link the
  shared libstdc++, show this part alone: 9.5 and 13.7 KB (5%).
- **Frames grow by one pointer per promise**: 8 bytes on 64-bit, 4 on the 32-bit
  targets. The coroutine-chain frame in `coro_bench` (linux-clang) went from 56 to 64
  bytes; the measurement is in the coro README's Benchmarks.
- **Clang elides fewer frames (HALO).** CoroElide no longer places an awaited task's
  frame inside a caller whose `unhandled_exception` returns, and every `task`'s does now
  (`halo_probe.cpp` here: the callee's promise does not matter, the caller's does; a
  rethrowing `await_resume`, the `exception_ptr` member and destroying the callee before
  the rethrow change nothing). So a Clang build allocates a frame per awaited call
  again, as GCC always did: `coro_bench`'s child await went from 5.8 to 7.5 to 10.6 ns,
  the chain of eight awaits from 152 to 228 ns, `http_pipeline_bench` 7 to 10% slower,
  and `http::connection::one_request`'s frame from about 5.9 KB to 4.2 KB, its callees'
  frames now separate. The frame pools of the M1 compositions and twins still suffice
  (`m1_sim*` check `fallbacks()` is 0; `http_frames` passes), as they were sized for
  GCC's separate frames too. Benchmarks taken at a load of 1.6 to 2.0 (provisional).
- **The exception pool is the limit to size**, not the frames: an exception stored in a
  promise, a `when_all` or a `task_scope`, or held in an `exception_ptr` across a
  suspension, keeps one of the core's four slots, and each rethrow through an await
  takes a second slot (the dependent record) until the next frame's handler ends. So
  two exceptions held across suspensions while a third propagates fill the pool, and a
  third held one makes the propagation panic ("exception pool exhausted"):
  `coro_exceptions_qemu` and `coro_exceptions_exhaust_qemu` show both on every no-OS
  preset.
