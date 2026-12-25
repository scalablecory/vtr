// A simulated NVMe controller, for the driver's tests and a program's own. Not for images. It has
// the registers (nvme::registers), the admin commands the driver issues, and Read, Write and Flush
// on one namespace held in memory. Addresses the driver gives are host pointers (host_dma).
// Commands run when their doorbell is written; their completions are posted then, or held and
// released later (in order or reversed), or never (a stuck controller). Hostile behaviour on
// request: forged completion entries (any identifier, queue, head pointer, status, phase),
// completions posted with the stale phase, any status, a controller that never becomes ready, never
// disables, never answers an admin command, or reports a fatal status; and identify data of any
// shape. Rules the driver breaks are collected in `violations`; with VTR_BARRIER_TRACE (the tests),
// so is a submission doorbell with no dma_wmb since the previous one (decision 0095).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/nvme/nvme.hpp>

namespace vtr::nvme::testing {

using machine::testing::host_dma;

// The drive that is simulated, and the faults it has.
struct sim_options {
  std::uint32_t block_size = 512;
  std::uint64_t blocks = 2048;
  std::uint16_t mqes = 63; // 0-based: 64 entries
  std::uint8_t mdts = 5;   // 128 KiB
  std::uint8_t dstrd = 0;
  std::uint64_t window = 0x10000; // bytes of registers mapped (mapped())
  bool vwc = true;
  bool write_protected = false;
  bool nvm = true;
  std::uint8_t mps_min = 0;
  std::uint8_t sqes = 0x66, cqes = 0x44;
  std::uint32_t nsid = 1;            // the namespace's identifier
  bool no_active_namespaces = false; // the active list is empty
  std::uint16_t metadata = 0;        // the LBA format's MS
  int flbas_index = -1;              // FLBAS as reported (-1: 0)
  std::uint8_t nlbaf = 0;            // 0-based
  std::uint8_t timeout_500ms = 2;    // CAP.TO
  // Faults.
  bool absent = false;          // every register reads all ones
  bool slow_ready = false;      // CSTS.RDY becomes 1 with become_ready(), and not at once
  int answers = -1;             // commands that it answers before it goes mute (-1: all)
  bool never_ready = false;     // CSTS.RDY never becomes 1
  bool never_disable = false;   // CSTS.RDY never returns to 0
  bool fatal_on_enable = false; // CSTS.CFS with RDY
  bool ignore_admin = false;    // admin commands are fetched and never answered
  bool fatal_in_admin = false;  // the first admin command raises CSTS.CFS, unanswered
  bool gone_in_admin = false;   // the first admin command finds the controller gone: absent
  int admin_fail_opcode = -1;   // this admin opcode fails (Invalid Field)
  bool stray_admin = false;     // each admin answer is preceded by one for no command
  // Identify pages as given (4096 bytes each), instead of those built from the fields.
  const std::byte* controller_page = nullptr;
  const std::byte* namespace_page = nullptr;
};

// The simulated drive (above): the driver reads and writes its registers.
class sim_controller {
public:
  using options = sim_options;

  // A command on an I/O queue, as the drive read it.
  struct record {
    std::uint8_t opcode;
    std::uint32_t nsid;
    std::uint64_t slba;
    std::uint32_t blocks;
    bool fua;
    std::uint64_t prp1, prp2;
  };

  explicit sim_controller(options chosen = {})
      : o_(chosen), media_(chosen.blocks * chosen.block_size) {}

  // --- registers -------------------------------------------------------------------------------
  std::uint32_t read32(std::uint32_t off);
  void write32(std::uint32_t off, std::uint32_t value);
  void start_dma() { dma_on = true; }
  void stop_dma() { dma_on = false; }
  [[nodiscard]] std::uint64_t mapped() const { return o_.window; }

  // --- control ---------------------------------------------------------------------------------
  bool hold = false;        // completions wait for release()
  bool reverse = false;     // release() posts them newest first
  bool stall = false;       // I/O commands are fetched and never answered
  bool stale_phase = false; // completions are written with the phase of the previous lap
  int force_status = -1;    // every I/O completion carries this status field (-1: real)

  // The drive's facts and faults, which may change while it runs.
  [[nodiscard]] options& chosen() { return o_; }
  // Posts what is held (newest first if `reverse`), or the first answer of it.
  void release();
  void release_one();
  // With slow_ready: whether it was enabled and is not ready, and the end of that.
  [[nodiscard]] bool getting_ready() const { return getting_ready_; }
  void become_ready();
  // A reset from outside, or the loss of its power: it is disabled and has forgotten its queues.
  // What it stores stays.
  void reset();
  // Whether an answer that was posted waits for the driver to take it (the head's doorbell).
  [[nodiscard]] bool answer_waits() const { return cq_[1].exists && cq_[1].tail != cq_[1].head; }
  // Whether the I/O completion queue was created with interrupts, by vector 0.
  [[nodiscard]] bool interrupts_wanted() const { return interrupts_wanted_; }
  // Writes a completion entry of the controller's choosing to the I/O completion queue.
  void inject(std::uint16_t cid, std::uint16_t sqid, std::uint16_t sqhd, std::uint16_t status,
              bool right_phase = true);
  // Raises CSTS.CFS.
  void set_fatal() { fatal_ = true; }
  // Steps the I/O completion queue's tail back one entry: the next post rewrites the last.
  void rewind_completion_tail();

  // --- observation -----------------------------------------------------------------------------
  std::vector<std::byte>& media() { return media_; }
  std::vector<record> io_log;
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_;
#endif
  std::uint64_t flushes = 0, posted_after_stop = 0, reads = 0;
  unsigned admin_commands = 0;
  bool shutdown_notified = false;
  bool dma_on = false;
  std::uint32_t features_number_of_queues = ~0u;
  [[nodiscard]] bool enabled() const { return ready_; }
  [[nodiscard]] bool io_queues_created() const { return cq_[1].exists && sq_[1].exists; }
  [[nodiscard]] std::size_t held() const { return pending_.size(); }
  [[nodiscard]] std::uint16_t sq_head(std::uint16_t number) const { return sq_[number].head; }

private:
  struct queue {
    bool exists = false;
    std::uint64_t base = 0;
    std::uint32_t entries = 0;
    std::uint16_t head = 0, tail = 0;
    bool phase = true; // for a completion queue: the phase the next entry carries
  };
  struct answer {
    std::uint16_t cid, sqid, sqhd, status;
    std::uint32_t dw0;
  };

  void set_cc(std::uint32_t v);

  static std::uint32_t r32(std::uint64_t a);
  static std::uint64_t r64(std::uint64_t a) { return r32(a) | (std::uint64_t{r32(a + 4)} << 32); }

  void doorbell(std::uint32_t off, std::uint32_t v);
  // Whether it answers the command that it took now: `answers` counts down.
  bool still_answers();

  // Writes `a` to completion queue q.
  void post(std::uint16_t q, const answer& a, bool right_phase = true);

  std::span<const std::byte> controller_page();
  std::span<const std::byte> namespace_page(std::uint32_t nsid);

  void admin(const std::byte* cmd);

  // Moves `bytes` between the media at `at` and the PRP-described memory.
  bool transfer(std::uint64_t prp1, std::uint64_t prp2, std::size_t at, std::size_t bytes,
                bool to_host);

  void io(const std::byte* cmd);

  options o_;
  std::vector<std::byte> media_;
  std::byte page_[page_size]{};
  std::uint32_t cc_ = 0, aqa_ = 0;
  std::uint64_t asq_ = 0, acq_ = 0;
  bool ready_ = false, fatal_ = false, shutdown_done_ = false;
  bool getting_ready_ = false, interrupts_wanted_ = false;
  queue sq_[2]{}, cq_[2]{};
  std::vector<answer> pending_;
};
static_assert(registers<sim_controller>);

} // namespace vtr::nvme::testing

#include <vtr/nvme/testing/detail/sim_controller_impl.hpp> // IWYU pragma: export
