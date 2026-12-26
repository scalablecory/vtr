// The UEFI host's console queue (platforms/web-host/common/include/vtr/web_host/
// console_queue.hpp) and its size in the event-log option (event_log_option.hpp): the
// option's console_records records from the page heap, given back with the queue; none for
// 0; valid() refuses 0 and a count whose bytes a size_t cannot hold, and takes 1 and the
// largest.
#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/console_queue.hpp>
#include <vtr/web_host/event_log_option.hpp>

using namespace vtr;

TEST_CASE("console queue: the option's records, each one written, as many as it asks") {
  const web_host::console_queue queue(web::event_log{}.console_records);
  CHECK_EQ(queue.slots().size(), 64u);
  const web_host::console_queue larger(300);
  REQUIRE(larger.slots().size() == 300u);
  for (log::record& slot : larger.slots())
    slot.drops = 9; // ASan: each slot is in the queue's pages
  CHECK_EQ(larger.slots()[299].drops, 9u);
}

TEST_CASE("console queue: a queue of none has no slots") {
  const web_host::console_queue queue(0);
  CHECK(queue.slots().empty());
}

TEST_CASE("console queue: an option's count is the queue's; one not valid gives none") {
  web::event_log option{};
  option.console_records = 5;
  const web_host::console_queue five(option);
  CHECK_EQ(five.slots().size(), 5u);
  option.console_records = 0;
  const web_host::console_queue none(option);
  CHECK(none.slots().empty());
  option.console_records = 1;
  const web_host::console_queue one(option);
  CHECK_EQ(one.slots().size(), 1u);
}

#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0 && !VTR_ALLOC_PAGES_FROM_NEW
TEST_CASE("console queue: its records are the page heap's while it lives, and go back") {
  void* warm = alloc::pages::allocate(alloc::page_bytes); // the system heap has a chunk
  REQUIRE(warm);
  const alloc::page_gauge before = alloc::system_pages_gauge();
  alloc::page_gauge during{};
  {
    const web_host::console_queue queue(64);
    during = alloc::system_pages_gauge();
  }
  const alloc::page_gauge after = alloc::system_pages_gauge();
  const web_host::console_queue none(0);
  const alloc::page_gauge with_none = alloc::system_pages_gauge();
  alloc::pages::deallocate(warm, alloc::page_bytes);
  CHECK(during.held * alloc::page_bytes >=
        before.held * alloc::page_bytes + 64 * sizeof(log::record));
  CHECK_EQ(after.held, before.held);
  CHECK_EQ(with_none.held, before.held);
}
#endif

TEST_CASE("console queue: the option is valid from 1 record to the most a size_t holds") {
  web::event_log_levels option{};
  CHECK(option.valid()); // the default, 64
  option.console_records = 0;
  CHECK(!option.valid());
  option.console_records = 1;
  CHECK(option.valid());
  option.console_records = UINT32_MAX;
  // On 64 bits every count fits; on 32 the largest is max_console_records.
  CHECK_EQ(option.valid(), std::uint64_t{UINT32_MAX} <= option.max_console_records);
  if constexpr (web::event_log_levels::max_console_records < UINT32_MAX) {
    option.console_records = static_cast<std::uint32_t>(option.max_console_records);
    CHECK(option.valid());
    option.console_records = static_cast<std::uint32_t>(option.max_console_records + 1);
    CHECK(!option.valid());
  }
  // with() keeps the count.
  option.console_records = 7;
  CHECK_EQ(option.with(log::cat::ntp, log::level::debug).console_records, 7u);
}
