// A client that speaks HTTP/3 to the house of lamp_house.hpp, whose certificate it knows from the
// server's file: many requests at once on one connection, and what came of each.
#pragma once

#include "http2_caller.hpp"
#include "quic_caller.hpp"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/web/h3.hpp>

namespace lamp_house {

// One connection. Its requests are in `app`, which a test may add to while `run` goes on.
class http3_caller : public quic_caller::line_to<made_up_network> {
public:
  explicit http3_caller(made_up_network& net) : line_to(net, certificate_in(file_of(net))) {
    app.at_once = true;
  }

  void add(const wanted& one) {
    http3::testing::exchange it;
    it.method = one.method;
    it.path = one.path;
    it.authority = one.host;
    it.body = one.body;
    if (!one.password.empty())
      it.fields.emplace_back("authorization", web::testing::detail::basic_field(one.password));
    app.requests.push_back(std::move(it));
  }
};

// Asks for all of them at once on a connection of its own, which it closes after the last answer.
// One that has no answer after `patience` has the status 0.
inline task<std::vector<http3::testing::exchange>>
ask_over_quic(made_up_network& net, std::vector<wanted> all, time::duration patience = 1_min) {
  http3_caller one(net);
  for (const wanted& it : all)
    one.add(it);
  io::cancel_source enough;
  const exec::executor::deadline limit(net.loop(), enough, net.loop().now() + patience);
  co_await one.run(8080, enough.token());
  co_return std::vector<http3::testing::exchange>(one.app.requests.begin(), one.app.requests.end());
}
inline std::size_t with_status(const std::vector<http3::testing::exchange>& all,
                               std::uint16_t status) {
  std::size_t count = 0;
  for (const auto& one : all)
    count += one.status == status ? 1 : 0;
  return count;
}

} // namespace lamp_house
