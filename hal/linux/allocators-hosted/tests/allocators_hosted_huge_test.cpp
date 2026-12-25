// mmap_provider and hugetlb_provider as paging_providers (src/mmap_huge.cpp): the contract
// on this kernel, what they ask of it, and what they do when it has no huge pages. A
// reserved pool needs root to set up, so the cases that need one script it: the linker wraps
// mmap, munmap, madvise and open for this binary (CMakeLists.txt), and `kernel` below
// answers for a pool of a given size, or for /sys files of given contents. What a real pool
// does is not shown here.
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

using namespace vtr::alloc;

extern "C" {
void* __real_mmap(void*, std::size_t, int, int, int, off_t) noexcept;
int __real_munmap(void*, std::size_t) noexcept;
int __real_madvise(void*, std::size_t, int) noexcept;
int __real_open(const char*, int, ...);
}

namespace {

// The scripted part of the kernel. Reset at the start of each case that uses it.
struct scripted_kernel {
  bool has_pool = false;                    // MAP_HUGETLB is answered here
  bool on_boundary = false;                 // reserved mappings start at twice their page size
  std::map<std::size_t, std::size_t> free;  // page size -> bytes the pool has left
  std::uintptr_t run = 0;                   // the one reserved mapping, while mapped
  std::size_t run_bytes = 0, run_page = 0;  // its length and page size
  int misfits = 0;                          // maps or unmaps not in whole huge pages
  int unreserved = 0;                       // reserved mappings asked for without reserving
  bool refuse_advice = false;               // madvise fails with EINVAL
  int huge_advice = 0;                      // MADV_HUGEPAGE calls
  std::map<std::string, std::string> sysfs; // contents of /sys files; "" is a missing one
  int sys_reads = 0;                        // opens of the files in `sysfs`
} kernel;

std::size_t bytes_out(const scripted_kernel& k) { return k.run_bytes; }

bool aligned(const void* p, std::size_t a) { return reinterpret_cast<std::uintptr_t>(p) % a == 0; }

void* map_scripted(std::size_t length, int flags) {
  const std::size_t page = std::size_t{1} << ((flags >> MAP_HUGE_SHIFT) & MAP_HUGE_MASK);
  if (length % page != 0)
    ++kernel.misfits;
  if (flags & MAP_NORESERVE)
    ++kernel.unreserved;
  if (kernel.free[page] < length) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  // As the kernel does: aligned to the huge page. To more only by chance (`on_boundary`), so
  // an alignment above the page is the caller's to find (one page past a boundary of twice
  // its size).
  void* p = __real_mmap(nullptr, length + 3 * page, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED)
    return p;
  const auto base = reinterpret_cast<std::uintptr_t>(p);
  kernel.run = align_up(base, 2 * page) + (kernel.on_boundary ? 0 : page);
  if (kernel.run - 2 * page >= base)
    kernel.run -= 2 * page;
  __real_munmap(p, kernel.run - base);
  const std::uintptr_t end = kernel.run + length;
  __real_munmap(reinterpret_cast<void*>(end), base + length + 3 * page - end);
  kernel.run_bytes = length;
  kernel.run_page = page;
  kernel.free[page] -= length;
  return reinterpret_cast<void*>(kernel.run);
}

} // namespace

extern "C" {
void* __wrap_mmap(void* at, std::size_t length, int prot, int flags, int fd,
                  off_t offset) noexcept {
  if ((flags & MAP_HUGETLB) && kernel.has_pool)
    return map_scripted(length, flags);
  return __real_mmap(at, length, prot, flags, fd, offset);
}
int __wrap_munmap(void* at, std::size_t length) noexcept {
  const auto a = reinterpret_cast<std::uintptr_t>(at);
  if (kernel.run_bytes && a >= kernel.run && a < kernel.run + kernel.run_bytes + kernel.run_page) {
    if (length % kernel.run_page != 0 || a % kernel.run_page != 0) {
      ++kernel.misfits;
      errno = EINVAL;
      return -1;
    }
    if (a == kernel.run)
      kernel.run += length;
    kernel.run_bytes -= length;
    kernel.free[kernel.run_page] += length;
  }
  return __real_munmap(at, length);
}
int __wrap_madvise(void* at, std::size_t length, int advice) noexcept {
  if (advice == MADV_HUGEPAGE)
    ++kernel.huge_advice;
  if (kernel.refuse_advice) {
    errno = EINVAL;
    return -1;
  }
  return __real_madvise(at, length, advice);
}
int __wrap_open(const char* path, int flags, ...) {
  if (const auto found = kernel.sysfs.find(path); found != kernel.sysfs.end()) {
    ++kernel.sys_reads;
    if (found->second.empty()) {
      errno = ENOENT;
      return -1;
    }
    int ends[2];
    if (::pipe(ends) != 0)
      return -1;
    const ssize_t put = ::write(ends[1], found->second.data(), found->second.size());
    ::close(ends[1]);
    if (put < 0) {
      ::close(ends[0]);
      return -1;
    }
    return ends[0];
  }
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list rest;
    va_start(rest, flags);
    mode = va_arg(rest, mode_t);
    va_end(rest);
  }
  return __real_open(path, flags, mode);
}
}

namespace {

constexpr const char* thp_enabled = "/sys/kernel/mm/transparent_hugepage/enabled";
constexpr const char* thp_size = "/sys/kernel/mm/transparent_hugepage/hpage_pmd_size";

// The scripted kernel for one case: as built, everything is the real one's.
struct script {
  script() { kernel = {}; }
  ~script() { kernel = {}; }
  void pool(std::size_t page, std::size_t pages) {
    kernel.has_pool = true;
    kernel.free[page] = pages * page;
  }
  void transparent(const char* enabled) {
    kernel.sysfs[thp_enabled] = enabled;
    kernel.sysfs[thp_size] = "2097152\n";
  }
  void counts(std::size_t page_kib, const char* free, const char* reserved, const char* overcommit,
              const char* surplus) {
    const std::string dir =
        "/sys/kernel/mm/hugepages/hugepages-" + std::to_string(page_kib) + "kB/";
    kernel.sysfs[dir + "free_hugepages"] = free;
    kernel.sysfs[dir + "resv_hugepages"] = reserved;
    kernel.sysfs[dir + "nr_overcommit_hugepages"] = overcommit;
    kernel.sysfs[dir + "surplus_hugepages"] = surplus;
  }
};

template <class P>
const char* contract_failure(P& p) {
  if (const char* f = testing::provider_contract(p).failure)
    return f;
  return testing::paging_contract(p, huge_page_2m).failure;
}

// Whether /proc/self/smaps gives the mapping holding `p` the flag `flag` (VmFlags).
bool smaps_flag(const void* p, const char* flag) {
  std::ifstream smaps("/proc/self/smaps");
  const auto at = reinterpret_cast<std::uintptr_t>(p);
  bool here = false;
  for (std::string line; std::getline(smaps, line);) {
    unsigned long low = 0, high = 0;
    if (std::sscanf(line.c_str(), "%lx-%lx ", &low, &high) == 2)
      here = at >= low && at < high;
    else if (here && line.starts_with("VmFlags:"))
      return (line + " ").contains(std::string(" ") + flag + " ");
  }
  return false;
}

bool resident(const void* p) {
  unsigned char in_core = 0;
  return ::mincore(const_cast<void*>(p), 4096, &in_core) == 0 && (in_core & 1);
}

} // namespace

TEST_CASE("hosted huge: the mmap provider passes both provider contracts") {
  const script real;
  mmap_provider p;
  const char* failure = contract_failure(p);
  if (failure)
    vtr::testing::write(failure);
  CHECK(failure == nullptr);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("hosted huge: the hugetlb provider passes both contracts whatever the pool holds") {
  const script real;
  hugetlb_provider p;
  const char* failure = contract_failure(p);
  if (failure)
    vtr::testing::write(failure);
  CHECK(failure == nullptr);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("hosted huge: decommit gives the pages back to the kernel") {
  const script real;
  mmap_provider p;
  auto run = p.allocate(4 * 4096, 4096);
  REQUIRE(run.has_value());
  std::memset(run->data(), 0x77, run->size());
  CHECK(resident(run->data() + 4096));
  CHECK(p.decommit(run->subspan(4096, 2 * 4096)));
  CHECK(resident(run->data()));
  CHECK(!resident(run->data() + 4096));
  CHECK(!resident(run->data() + 2 * 4096));
  CHECK(resident(run->data() + 3 * 4096));
  CHECK_EQ(p.mapped_bytes(), 4u * 4096);
  kernel.refuse_advice = true;
  CHECK(!p.decommit(run->first(4096)));
  CHECK(run->front() == std::byte{0x77});
  kernel.refuse_advice = false;
  p.deallocate(*run, 4096);
}

TEST_CASE("hosted huge: decommit panics on a span that is not whole pages") {
  const script real;
  CHECK(vtr::testing::panics([] {
    mmap_provider p;
    auto run = p.allocate(2 * 4096, 4096);
    (void)p.decommit(run->subspan(64, 4096));
  }));
  CHECK(vtr::testing::panics([] {
    mmap_provider p;
    auto run = p.allocate(2 * 4096, 4096);
    (void)p.decommit(run->first(100));
  }));
}

TEST_CASE("hosted huge: transparent huge pages are asked for where the system has them") {
  for (const char* enabled : {"always [madvise] never\n", "[always] madvise never\n"}) {
    script s;
    s.transparent(enabled);
    mmap_provider p;
    CHECK(p.page_sizes() == page_size_set({4096, huge_page_2m}));
    auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
    REQUIRE(run.has_value());
    CHECK_EQ(kernel.huge_advice, 1);
    CHECK_EQ(run->page_bytes, huge_page_2m);
    p.deallocate(run->memory, 4096);
    // A request for the base page asks for nothing.
    auto small = p.allocate_huge(4096, 4096, 4096);
    REQUIRE(small.has_value());
    CHECK_EQ(small->page_bytes, 4096u);
    CHECK_EQ(kernel.huge_advice, 1);
    p.deallocate(small->memory, 4096);
  }
}

TEST_CASE("hosted huge: the kernel has the advice on the mapping of a huge request") {
  script s;
  s.transparent("always [madvise] never\n");
  // Asked of a mapping of the test's own first: qemu's user mode takes the advice, and answers
  // /proc/self/smaps with a file of its own that has no flag for it.
  void* const own = __real_mmap(nullptr, huge_page_2m, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  REQUIRE(own != MAP_FAILED);
  const bool hidden =
      __real_madvise(own, huge_page_2m, MADV_HUGEPAGE) == 0 && !smaps_flag(own, "hg");
  __real_munmap(own, huge_page_2m);
  if (hidden)
    SKIP("/proc/self/smaps does not show the advice that the kernel took");
  mmap_provider p;
  auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK(smaps_flag(run->memory.data(), "hg"));
  p.deallocate(run->memory, 4096);
}

TEST_CASE("hosted huge: with transparent huge pages off a huge request gets base pages") {
  for (const char* enabled : {"always madvise [never]\n", ""}) { // off, or not built in
    script s;
    s.transparent(enabled);
    mmap_provider p;
    CHECK(p.page_sizes() == page_size_set({4096}));
    auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
    REQUIRE(run.has_value());
    CHECK_EQ(run->page_bytes, 4096u);
    CHECK_EQ(kernel.huge_advice, 0);
    CHECK(aligned(run->memory.data(), huge_page_2m));
    p.deallocate(run->memory, 4096);
  }
  script s;
  s.transparent("[always] madvise never\n");
  kernel.refuse_advice = true;
  mmap_provider p;
  auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, 4096u);
  p.deallocate(run->memory, 4096);
}

TEST_CASE("hosted huge: a provider reads the system's setting once") {
  script s;
  s.transparent("[always] madvise never\n");
  mmap_provider p;
  auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  const int reads = kernel.sys_reads;
  CHECK(reads > 0);
  p.deallocate(run->memory, 4096);
  run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, huge_page_2m);
  CHECK(p.page_sizes().contains(huge_page_2m));
  CHECK_EQ(kernel.sys_reads, reads);
  p.deallocate(run->memory, 4096);
}

TEST_CASE("hosted huge: a reserved pool serves a huge request, and gets its pages back") {
  script s;
  s.pool(huge_page_2m, 4);
  hugetlb_provider p;
  auto run = p.allocate_huge(2 * huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, huge_page_2m);
  CHECK_EQ(run->memory.size(), 2 * huge_page_2m);
  CHECK_EQ(bytes_out(kernel), 2 * huge_page_2m);
  CHECK_EQ(p.mapped_bytes(), 2 * huge_page_2m);
  std::memset(run->memory.data(), 0x11, run->memory.size());
  p.deallocate(run->memory, 4096);
  CHECK_EQ(p.mapped_bytes(), 0u);
  CHECK_EQ(kernel.free[huge_page_2m], 4 * huge_page_2m);
  // Aligned past the page: over-mapped, and the extra pages go back at once.
  for (const bool extra_is_after : {false, true}) {
    kernel.on_boundary = extra_is_after;
    auto wide = p.allocate_huge(huge_page_2m, 2 * huge_page_2m, huge_page_2m);
    REQUIRE(wide.has_value());
    CHECK_EQ(wide->page_bytes, huge_page_2m);
    CHECK(aligned(wide->memory.data(), 2 * huge_page_2m));
    CHECK_EQ(kernel.free[huge_page_2m], 3 * huge_page_2m);
    p.deallocate(wide->memory, 2 * huge_page_2m);
    CHECK_EQ(kernel.free[huge_page_2m], 4 * huge_page_2m);
  }
  CHECK_EQ(kernel.misfits, 0);
  CHECK_EQ(kernel.unreserved, 0);
}

TEST_CASE("hosted huge: a short reserved pool falls back a page size at a time") {
  script s;
  s.transparent("always [madvise] never\n");
  s.pool(huge_page_1g, 1);
  hugetlb_provider p;
  auto gib = p.allocate_huge(huge_page_1g, 4096, huge_page_1g);
  REQUIRE(gib.has_value());
  CHECK_EQ(gib->page_bytes, huge_page_1g);
  p.deallocate(gib->memory, 4096);
  // No 1 GiB page: 512 reserved 2 MiB ones, still aligned to 1 GiB.
  s.pool(huge_page_1g, 0);
  s.pool(huge_page_2m, 1024);
  gib = p.allocate_huge(huge_page_1g, 4096, huge_page_1g);
  REQUIRE(gib.has_value());
  CHECK_EQ(gib->page_bytes, huge_page_2m);
  CHECK(aligned(gib->memory.data(), huge_page_1g));
  CHECK_EQ(kernel.huge_advice, 0);
  p.deallocate(gib->memory, 4096);
  // Neither: transparent huge pages.
  s.pool(huge_page_2m, 1);
  auto run = p.allocate_huge(2 * huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, huge_page_2m);
  CHECK_EQ(kernel.huge_advice, 1);
  CHECK_EQ(bytes_out(kernel), 0u);
  p.deallocate(run->memory, 4096);
  CHECK_EQ(p.mapped_bytes(), 0u);
}

TEST_CASE("hosted huge: the hugetlb provider offers each reserved size with a page to spare") {
  script s;
  s.transparent("always madvise [never]\n");
  s.counts(2048, "0\n", "0\n", "0\n", "0\n");
  s.counts(1048576, "", "", "", ""); // no such pool
  const hugetlb_provider p;
  CHECK(p.page_sizes() == page_size_set({4096}));
  s.counts(2048, "3\n", "3\n", "0\n", "0\n"); // every free page promised to a mapping
  CHECK(p.page_sizes() == page_size_set({4096}));
  s.counts(2048, "3\n", "2\n", "0\n", "0\n");
  CHECK(p.page_sizes() == page_size_set({4096, huge_page_2m}));
  s.counts(2048, "0\n", "0\n", "2\n", "2\n"); // grown as far as it may
  CHECK(p.page_sizes() == page_size_set({4096}));
  s.counts(2048, "0\n", "0\n", "12\n", "2\n"); // may grow
  CHECK(p.page_sizes() == page_size_set({4096, huge_page_2m}));
  s.counts(1048576, "1\n", "0\n", "0\n", "0\n");
  CHECK(p.page_sizes() == page_size_set({4096, huge_page_2m, huge_page_1g}));
}
