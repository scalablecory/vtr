// `ends` counts how often a guard acted: once. Clang for Windows exits with 2 when it optimizes.
int ends = 0;

struct guard {
  bool on = true;
  void end() {
    if (on) {
      on = false;
      ++ends;
    }
  }
  ~guard() { end(); }
};

struct other {
  __declspec(noinline) other() {
    if (ends)
      throw 3;
  }
  __declspec(noinline) ~other() {}
};

__declspec(noinline) void fail() { throw 1; }

__declspec(noinline) void run(int key) {
  guard g;
  other o;
  try {
    if (key) {
      g.end();
      fail();
    }
    fail();
  } catch (long) {
  }
}

int main(int argc, char**) {
  try {
    run(argc);
  } catch (int) {
  }
  return ends;
}
