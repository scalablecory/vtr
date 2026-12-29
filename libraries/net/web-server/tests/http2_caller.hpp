// A client that speaks HTTP/2 over TLS to the house of lamp_house.hpp: many requests at once on
// one connection, and what came of each.
#pragma once

#include "secure_caller.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/testing/caller.hpp>

namespace lamp_house {

struct wanted {
  std::string path;
  std::string method = "GET";
  std::string host = "localhost";
  std::string password{}; // sent as the field of web::password, when there is one
  std::string body{};
};
struct answer {
  std::uint16_t status = 0;
  std::string text;
  http2::outcome came = http2::outcome::pending;
  std::uint32_t order = 0; // when it was whole, counted from 1
};

// One connection, for as long as it lives. Throws: as tls::connect.
class http2_caller {
  using stream_type = io::legacy_stream<tls::secure_stream<made_up_network::stream_type>>;
  using client_type = http2::client<stream_type, exec::executor, http2::connection_storage<100>>;

public:
  explicit http2_caller(made_up_network& net) noexcept : net_(&net) {}

  task<void> connect() {
    static constexpr std::string_view versions[] = {"h2"};
    const auto known = certificate_in(file_of(*net_));
    stream_.emplace(
        co_await tls::connect(*net_, "localhost", 8080,
                              {.exactly = std::span<const std::byte>(known), .alpn = versions}));
    client_.emplace(*stream_, net_->loop(), buffers_, config_, stats_);
  }
  // Asks for all of them at once, and waits for the last answer.
  task<std::vector<answer>> ask(std::vector<wanted> all) {
    std::vector<http2::client_request> requests(all.size());
    std::vector<http2::client_response> responses(all.size());
    std::vector<std::string> room(all.size(), std::string(4096, '\0')), secrets(all.size());
    std::vector<http::field> fields(all.size());
    std::deque<alloc::arena> arenas;
    for (std::size_t i = 0; i < all.size(); ++i) {
      requests[i] = {.method = all[i].method,
                     .scheme = "https",
                     .authority = all[i].host,
                     .path = all[i].path,
                     .body = std::as_bytes(std::span(all[i].body))};
      if (!all[i].password.empty()) {
        secrets[i] = web::testing::detail::basic_field(all[i].password);
        fields[i] = {"authorization", secrets[i]};
        requests[i].fields = std::span(&fields[i], 1);
      }
      responses[i].body_storage = std::as_writable_bytes(std::span(room[i]));
      responses[i].arena = &arenas.emplace_back(memory_);
    }
    (void)co_await client_->exchange(requests, responses);
    std::vector<answer> got(all.size());
    for (std::size_t i = 0; i < all.size(); ++i)
      got[i] = {responses[i].status, room[i].substr(0, responses[i].body_size), responses[i].result,
                responses[i].order};
    co_return got;
  }
  task<void> close() { co_await client_->close(); }

private:
  made_up_network* net_;
  alloc::arena_memory memory_;
  paged_buffer_pool<> buffers_{32768}; // more than a whole frame
  http2::client_config config_{.read_timeout = time::minutes(5)};
  http2::client_stats stats_;
  std::optional<stream_type> stream_;
  std::optional<client_type> client_;
};

inline std::vector<wanted> times(std::size_t count, const wanted& one) {
  return std::vector<wanted>(count, one);
}
// How many of them have this status.
inline std::size_t with_status(const std::vector<answer>& all, std::uint16_t status) {
  std::size_t count = 0;
  for (const answer& one : all)
    count += one.status == status ? 1 : 0;
  return count;
}

} // namespace lamp_house
