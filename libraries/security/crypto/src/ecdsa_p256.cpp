// ECDSA on P-256 with SHA-256. See ecdsa.hpp.
#include <vtr/crypto/detail/ecdsa_impl.hpp>

namespace vtr::crypto {
template struct ecdsa<detail::p256_params, sha256>; // with its member class signer
} // namespace vtr::crypto
