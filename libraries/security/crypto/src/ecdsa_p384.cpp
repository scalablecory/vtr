// ECDSA on P-384 with SHA-384. See ecdsa.hpp.
#include <vtr/crypto/detail/ecdsa_impl.hpp>

namespace vtr::crypto {
template struct ecdsa<detail::p384_params, sha384>; // with its member class signer
} // namespace vtr::crypto
