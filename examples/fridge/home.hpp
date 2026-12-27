// A fridge for a home, where nobody types an address into it: it finds the computer that runs the
// house, its hub, and reports there. A hub that runs Home Assistant says "_home-assistant._tcp" to
// everybody in the network, and takes reports at /api/webhook/ and a name that its owner chose.
//
// Whoever says that it is a hub is believed: it learns how cold the fridge is.
#pragma once

#include "fridge.hpp"

#include <optional>
#include <vtr/exec/when_all.hpp>
#include <vtr/neighbors/service_browser.hpp>

// Sends the temperature every ten seconds to the hub that is there, and to one that comes at once.
template <vtr::net::network Network>
vtr::task<void> report_to_hub(Network& net, vtr::net::service_browser& hubs, fridge& inside,
                              vtr::io::cancel_token stop) {
  using namespace vtr::literals;
  vtr::web::client web(net);
  std::optional<vtr::net::service> hub;
  while (true) {
    const auto news = co_await hubs.next(10_s, stop);
    if (news)
      hub = news->what == vtr::net::service_change::gone ? std::nullopt : std::optional(*news);
    else if (news.error() == vtr::io::error::canceled)
      co_return;
    if (!hub) {
      inside.show("no hub in this house");
      continue;
    }
    try {
      const auto answer = co_await web.post(hub->url("/api/webhook/fridge-3"), inside.degrees(),
                                            {.within = 15_s}, stop);
      if (answer)
        inside.show(answer->ok() ? hub->name : answer->reason());
    } catch (const vtr::failure& e) { // it does not answer, or there is no cable
      inside.show(e.what());
    }
  }
}

// The fridge at home, until `stop`. A house has one hub, and room is taken for one.
template <vtr::net::network Network>
vtr::task<void> live_at_home(Network& net, fridge& inside, vtr::io::cancel_token stop = {}) {
  vtr::net::service_browser hubs(net, "_home-assistant._tcp", {.most = 1});
  vtr::io::linked_cancel_source both(stop);
  co_await vtr::exec::when_all(both.source(), hubs.run(both.token()),
                               report_to_hub(net, hubs, inside, both.token()));
}
