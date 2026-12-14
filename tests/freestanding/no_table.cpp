// A frame with no unwind entry, for unwind_frames.cpp: this file is built without
// exceptions and without unwind tables (CMakeLists.txt), so the image's table has no
// entry for the function below (on Arm, the linker's EXIDX_CANTUNWIND), and
// tools/footprint/unwind_exempt.json lists it. A backtrace from its callee ends at it, and
// an exception thrown below it finds no handler: std::terminate.
extern "C" {
volatile int vtr_unwind_frames_no_table_calls = 0;

[[gnu::noinline]] void vtr_unwind_frames_no_table(void (*callee)()) noexcept {
  callee();
  // Not a tail call: the frame stays on the stack while the callee runs.
  vtr_unwind_frames_no_table_calls = vtr_unwind_frames_no_table_calls + 1;
}
}
