// ECDH on P-256. See ecdh.hpp.
#include <vtr/crypto/detail/ecdh_impl.hpp>

namespace vtr::crypto {
template class ecdh<detail::p256_params>;
} // namespace vtr::crypto
