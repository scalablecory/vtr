// ECDH on P-384. See ecdh.hpp.
#include <vtr/crypto/detail/ecdh_impl.hpp>

namespace vtr::crypto {
template class ecdh<detail::p384_params>;
} // namespace vtr::crypto
