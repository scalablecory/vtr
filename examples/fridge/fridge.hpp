// A fridge that reports its temperature. The work is written once, for a network of any kind:
// linux.cpp runs it on Linux and Windows, image.cpp on a PC without an operating system, and
// tests/fridge_test.cpp on networks that exist only in the test.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/client.hpp>

// The fridge: its thermometer and its display. `on_display` is given what the display says from
// now on. The thermometer is made up, for want of one: 4.0 to 4.9 degrees, another at each look.
class fridge {
public:
  explicit fridge(void (*on_display)(std::string_view)) noexcept : show_(on_display) {}
  // The temperature now, in degrees; valid until the next call.
  std::string_view degrees() noexcept {
    text_[2] = static_cast<char>('0' + looks_++ * 3 % 10);
    return {text_, 3};
  }
  void show(std::string_view line) noexcept { show_(line); }

private:
  void (*show_)(std::string_view);
  std::uint32_t looks_ = 0;
  char text_[4] = "4.0";
};

// guide: report
// Sends the temperature every ten seconds until `stop`. One that fails is told, and passes.
template <vtr::net::network Network>
vtr::task<void> report(Network& net, fridge& inside, vtr::io::cancel_token stop = {}) {
  using namespace vtr::literals;
  vtr::web::client web(net);
  bool goes_on = true;
  while (goes_on) {
    try {
      const auto answer = co_await web.post("http://lab.example/fridges/3", inside.degrees(),
                                            {.within = 15_s}, stop);
      if (answer)
        inside.show(answer->ok() ? "sent" : answer->reason());
    } catch (const vtr::failure& e) { // no such name, nobody answers, no cable
      inside.show(e.what());
    }
    const auto slept = co_await net.loop().sleep_for(10_s, stop);
    goes_on = slept.has_value();
  }
}
// guide: end
