// A client over TLS for the house of lamp_house.hpp, whose server keeps its key in a file of
// the made-up network: it knows the certificate from there.
#pragma once

#include "lamp_house.hpp"
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/https.hpp>

namespace lamp_house {

inline constexpr std::string_view key_file = "house.key";
inline const web::https kept{.credentials = web::kept_in(key_file)};

inline std::vector<std::byte>& file_of(made_up_network& net) {
  return net.files()[std::string(key_file)].bytes;
}
// The parts of the file, by its description in vtr/web/kept_identity.hpp.
inline std::vector<std::byte> key_in(const std::vector<std::byte>& file) {
  return {file.begin() + 20, file.begin() + 52};
}
inline std::vector<std::byte> certificate_in(const std::vector<std::byte>& file) {
  return {file.begin() + 84, file.end() - 32};
}

// A connection that stays open, as a browser's does. Throws: as tls::connect.
class secure_caller {
public:
  using stream_type = tls::secure_stream<made_up_network::stream_type>;
  explicit secure_caller(made_up_network& net) noexcept : net_(&net) {}
  // `versions`: of HTTP, as TLS names them ("h2").
  task<void> connect(std::span<const std::string_view> versions = {}) {
    const auto known = certificate_in(file_of(*net_));
    stream_.emplace(
        co_await tls::connect(*net_, "localhost", 8080,
                              {.exactly = std::span<const std::byte>(known), .alpn = versions}));
  }
  task<void> say(std::string text) {
    auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    (void)co_await io::write_all(*stream_, std::move(out), {}, io::flush);
  }
  // What comes until the server says goodbye (then `goodbye`) or is silent for `patience`.
  task<std::string> hear(time::duration patience = 1_s) {
    std::string all;
    while (true) {
      std::string part(500, '\0');
      const auto got = co_await io::within(net_->loop(), patience, [&](io::cancel_token stop) {
        return stream_->read(lease::borrow(std::as_writable_bytes(std::span(part))), stop);
      });
      goodbye = got.status && *got.status == 0;
      if (!got.status || *got.status == 0)
        co_return all;
      all.append(part, 0, *got.status);
    }
  }
  bool goodbye = false;

private:
  made_up_network* net_;
  std::optional<stream_type> stream_;
};

} // namespace lamp_house
