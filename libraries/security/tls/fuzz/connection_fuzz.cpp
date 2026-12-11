// Fuzzes the client and server state machines with what a peer sends: the input's first
// byte picks the fuzzed side and the setting (connection_fuzz.hpp: a HelloRetryRequest,
// resumption), the rest is the peer's records. Records are sealed with a null AEAD, so a
// mutation reaches every message parser and check behind the record layer. The endpoint
// must neither crash, spin nor read out of bounds. Seeds: whole recorded conversations
// (tests/fuzz_seed_test.cpp makes and checks them).
#include "connection_fuzz.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > (1 << 16))
    return 0;
  (void)vtr::tls::fuzzing::one_input(data, size);
  return 0;
}
