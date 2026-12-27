// What must not compile, one VTR_CASE each (CMakeLists.txt has the words that the compiler has to
// say): a drive on a device that does not say how it finds the medium that a person put in, and
// changed() on one that cannot tell of it. The cases 0 and 3 are the same programs with a device
// that can, and compile.
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>

namespace unusable {

// A block device that a program wrote itself, with memory_device's operations and nothing more.
class own_device {
public:
  [[nodiscard]] auto geometry() const noexcept { return memory_->geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease into,
                   vtr::io::cancel_token stop = {}) {
    return memory_->read_blocks(lba, count, std::move(into), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease from, vtr::io::cancel_token stop = {},
                    vtr::io::block_write how = vtr::io::block_write::none) {
    return memory_->write_blocks(lba, std::move(from), stop, how);
  }
  auto flush(vtr::io::cancel_token stop = {}) { return memory_->flush(stop); }

private:
  vtr::block::memory_device<>* memory_ = nullptr;
};
static_assert(vtr::io::block_device<own_device>);

class finds : public own_device {
public:
  vtr::task<vtr::io::result<void>> find_medium(vtr::io::cancel_token) {
    co_return vtr::io::result<void>{};
  }
};
class tells : public finds {
public:
  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept { return 1; }
  [[nodiscard]] vtr::exec::executor& timers() const noexcept { return *timers_; }

private:
  vtr::exec::executor* timers_ = nullptr;
};

#if VTR_CASE == 1
using device = own_device;
#elif VTR_CASE == 3
using device = tells;
#else
using device = finds;
#endif

vtr::task<void> program(device& card) {
  vtr::fat::drive on(card);
#if VTR_CASE >= 2
  (void)co_await on.changed({});
#endif
  co_await on.append("/log.txt", "line\n");
}

} // namespace unusable
