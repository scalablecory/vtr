// What the desk's processor has for cryptography: net-linux's answer. A file of its own, so that a
// program without TLS links nothing of net-linux.
#include <vtr/desk/board.hpp>
#include <vtr/net/system_network.hpp>

namespace vtr::desk {

crypto::cpu_features board_card::crypto_features() noexcept {
  return net::system_network::crypto_features();
}

} // namespace vtr::desk
