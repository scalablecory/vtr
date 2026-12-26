// A client and one server on the loopback interface, for tls-connect's tests.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

namespace fixture {

using namespace vtr;
using net::testing::made_up_names;
using credentials = tls::testing::test_credentials;
using stream_type = net::system_network::stream_type;
using listener_type = net::system_network::listener_type;
using secure = tls::secure_stream<stream_type>;
using secure_server = tls::testing::secure_peer<stream_type>;

inline constexpr io::ipv6_address loopback = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);

// What a failure is and says, as "authentication_failure: its certificate has expired".
inline std::string told(const vtr::failure& e) {
  return std::string(io::testing::name_of(io::testing::kind_of(e))) + ": " + e.what();
}

inline vtr::lease bytes_of(std::string& text) {
  auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  return out;
}

} // namespace fixture
