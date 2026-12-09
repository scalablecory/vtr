#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/testing/testing.hpp>

TEST_CASE("allocators-hosted: mmap provider passes the provider contract") {
  vtr::alloc::mmap_provider p;
  auto r = vtr::alloc::testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("allocators-hosted: large alignment") {
  vtr::alloc::mmap_provider p;
  auto r = p.allocate(10000, std::size_t{1} << 21);
  REQUIRE(r.has_value());
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(r->data()) % (std::size_t{1} << 21), 0u);
  p.deallocate(*r, std::size_t{1} << 21);
}
