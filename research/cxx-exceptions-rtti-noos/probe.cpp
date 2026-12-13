// Runtime probe for research/cxx-exceptions-rtti-noos.md. One source, three programs:
//   -DPROBE_RC    the error travels as a return value (the project's style today)
//   -DPROBE_EH    the same error thrown through a frame with a destructor and caught
//   -DPROBE_RTTI  dynamic_cast down a two-class hierarchy
// Each exits 0 when the behaviour was right (the right value and one cleanup run), 1
// otherwise; sys_<arch>.S provides _start and probe_exit, stubs.c the C library the
// toolchain's runtime asks for. Built and run by run_link.sh.

extern "C" [[noreturn]] void probe_exit(int);
#if defined(PROBE_REGISTER_FRAMES)
extern "C" void probe_register_frames();
#endif

namespace {
volatile int cleanups = 0;
struct guard {
  ~guard() { cleanups = cleanups + 1; }
};
}  // namespace

#if defined(PROBE_EH)
struct error {
  int code;
};
extern "C" [[gnu::noinline]] int leaf(int x) {
  if (x > 2) throw error{x};
  return x;
}
#if defined(PROBE_MIX)
// middle() is in probe_mix.cpp, built -fno-exceptions: a library frame the throw crosses.
extern "C" int middle(int x);
extern "C" void count_cleanup() { cleanups = cleanups + 1; }
#else
[[gnu::noinline]] int middle(int x) {
  guard g;
  return leaf(x) + 1;
}
#endif
static int run(int x) {
  try {
    return middle(x);
  } catch (const error& e) {
    return 100 + e.code;
  }
}
static constexpr int expected = 103;
static constexpr int expected_cleanups = 1;
#elif defined(PROBE_RC)
struct result {
  int value;
  int error;
};
[[gnu::noinline]] result leaf(int x) {
  if (x > 2) return {0, x};
  return {x, 0};
}
[[gnu::noinline]] result middle(int x) {
  guard g;
  result r = leaf(x);
  if (r.error) return r;
  return {r.value + 1, 0};
}
static int run(int x) {
  result r = middle(x);
  return r.error ? 100 + r.error : r.value;
}
static constexpr int expected = 103;
static constexpr int expected_cleanups = 1;
#elif defined(PROBE_RTTI)
struct base {
  virtual int kind() const { return 0; }
};
struct one : base {
  int kind() const override { return 1; }
};
struct two : base {
  int value = 7;
  int kind() const override { return 2; }
};
one first_object;
two second_object;
[[gnu::noinline]] base* pick(int x) {
  if (x > 2) return &second_object;
  return &first_object;
}
static int run(int x) {
  if (two* t = dynamic_cast<two*>(pick(x))) return t->value;
  return 0;
}
static constexpr int expected = 7;
static constexpr int expected_cleanups = 0;
#else
#error "define PROBE_RC, PROBE_EH or PROBE_RTTI"
#endif

// The runtime's own static initialisers (libsupc++'s emergency pool) run as in an image.
extern "C" void (*__init_array_start[])();
extern "C" void (*__init_array_end[])();
extern "C" unsigned long probe_malloc_bytes;
extern "C" volatile unsigned long probe_init_bytes = 0;

extern "C" void probe_start() {
  for (auto* f = __init_array_start; f != __init_array_end; ++f) (*f)();
  probe_init_bytes = probe_malloc_bytes;
#if defined(PROBE_REGISTER_FRAMES)
  probe_register_frames();
#endif
  volatile int arg = 3;
  int r = run(arg);
  probe_exit(r == expected && cleanups == expected_cleanups ? 0 : 1);
}
