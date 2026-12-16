// Built with a VTR_ALLOC_CPU_CHUNK_BYTES the platform runtime was not (review CA-3): this
// image must not link. Its default pool refers to
// vtr_alloc_config_cpus16_chunk65536_pages2097152, and
// the runtime defines only the configuration it was compiled with
// (alloc_config_mismatch_link expects the link error naming the symbol).
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  void* p = vtr::alloc::default_pool::allocate(100);
  vtr::alloc::default_pool::deallocate(p, 100);
  return p ? 0 : 1;
}
