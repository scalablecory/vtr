// The library frame of the mixing probe (probe.cpp -DPROBE_EH -DPROBE_MIX): built
// -fno-exceptions, as every vtr library is (decision 0004), with or without unwind
// tables. A throw from leaf() crosses it on its way to the catch in probe.cpp.
extern "C" int leaf(int x);
extern "C" void count_cleanup();

namespace {
struct guard {
  ~guard() { count_cleanup(); }
};
}  // namespace

extern "C" [[gnu::noinline]] int middle(int x) {
  guard g;
  return leaf(x) + 1;
}
