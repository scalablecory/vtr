// Compiled with -fsyntax-only by host_https_temporary_chain_<case>: web::tls_credentials keeps a
// view of the list of certificates, so a list that ends with the line is refused.
//   0  a list that stays, and a view of it: compiles;
//   1  the array that compiled_chain() returns;
//   2  a vector.
#include "../test_credentials.hpp"

#include "../credentials_check.hpp"

#include <span>
#include <vector>
#include <vtr/web_host/https.hpp>

using vtr::web::tls_credentials;

int main() {
  const auto key = web_app::compiled_key();
#if VTR_CASE == 0
  const auto chain = web_app::compiled_chain();
  const tls_credentials one(chain, key);
  const tls_credentials other(vtr::tls::certificate_chain(chain), key);
  return one.chain.size() == other.chain.size() ? 0 : 1;
#elif VTR_CASE == 1
  const tls_credentials one(web_app::compiled_chain(), key);
#else
  const tls_credentials one(std::vector<std::span<const std::byte>>(2), key);
#endif
}
