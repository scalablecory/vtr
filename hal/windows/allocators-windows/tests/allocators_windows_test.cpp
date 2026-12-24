#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/allocators_windows/virtual_provider.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

TEST_CASE("allocators-windows: the virtual provider passes the provider contract") {
  vtr::alloc::virtual_provider p;
  auto r = vtr::alloc::testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("allocators-windows: an alignment above the 64 KiB granularity") {
  vtr::alloc::virtual_provider p;
  auto r = p.allocate(10000, std::size_t{1} << 21);
  REQUIRE(r.has_value());
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(r->data()) % (std::size_t{1} << 21), 0u);
  CHECK_EQ(p.mapped_bytes(), 12288u);
  p.deallocate(*r, std::size_t{1} << 21);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("allocators-windows: a region past the commit limit is refused when asked for") {
  vtr::alloc::virtual_provider p;
  auto r = p.allocate(std::size_t{1} << 45, 4096);
  REQUIRE(!r.has_value());
  CHECK(r.error() == vtr::alloc::alloc_error::out_of_memory);
  r = p.allocate(~std::size_t{0}, 4096);
  REQUIRE(!r.has_value());
  CHECK(r.error() == vtr::alloc::alloc_error::out_of_memory);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("allocators-windows: an allocation given back in pieces releases with its last piece") {
  vtr::alloc::virtual_provider p;
  constexpr std::size_t piece = 64 << 10;
  auto r = p.allocate(3 * piece, piece);
  REQUIRE(r.has_value());
  const auto state = [&](std::size_t at) {
    MEMORY_BASIC_INFORMATION info{};
    return ::VirtualQuery(r->data() + at, &info, sizeof info) ? info.State : 0;
  };
  p.deallocate(r->subspan(0, piece), piece); // the front first: later pieces keep it reserved
  CHECK_EQ(state(0), static_cast<DWORD>(MEM_RESERVE));
  CHECK_EQ(state(piece), static_cast<DWORD>(MEM_COMMIT));
  p.deallocate(r->subspan(2 * piece), piece);
  CHECK_EQ(state(2 * piece), static_cast<DWORD>(MEM_RESERVE));
  CHECK_EQ(p.mapped_bytes(), piece);
  p.deallocate(r->subspan(piece, piece), piece);
  CHECK_EQ(state(0), static_cast<DWORD>(MEM_FREE));
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("allocators-windows: a second free, or one off a page, panics") {
  CHECK(vtr::testing::panics([] {
    vtr::alloc::virtual_provider p;
    auto r = p.allocate(1 << 20, 4096);
    p.deallocate(*r, 4096);
    p.deallocate(*r, 4096);
  }));
  CHECK(vtr::testing::panics([] {
    vtr::alloc::virtual_provider p;
    auto r = p.allocate(1 << 20, 4096);
    p.deallocate(r->subspan(100, 4096), 4096); // inside the region: only its start is wrong
  }));
}
