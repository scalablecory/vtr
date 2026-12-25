// A coffee machine without an operating system: it throws a failure from inside, the valve
// closes on the way out, and the caller hears why. Nothing here names a library.

// guide: image
#include <stdexcept>

using say = void (&)(const char*);

struct open_valve {
  say print;
  explicit open_valve(say to) : print(to) { print("valve open"); }
  open_valve(const open_valve&) = delete;
  open_valve& operator=(const open_valve&) = delete;
  ~open_valve() { print("valve closed"); }
};

void brew(int pump_turns, say print) {
  const open_valve valve(print);
  if (pump_turns == 0)
    throw std::runtime_error("the pump does not turn");
  print("coffee");
}

void button_pressed(int pump_turns, say print) {
  try {
    brew(pump_turns, print);
  } catch (const std::exception& e) {
    print(e.what());
  }
}
// guide: end

// Pressed twice, once with a pump that is stuck.
void coffee_machine(say print) {
  button_pressed(300, print);
  button_pressed(0, print);
}
