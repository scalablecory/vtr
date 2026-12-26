// NVMe driver (NVM Express Base 2.0, NVM Command Set 1.0): the no-OS implementation of
// io::block_device (decision 0051) for one namespace of a controller, over one I/O queue
// pair, polled. Generic over the register access (`nvme::registers`: BAR0 through
// pci_registers, or a simulated controller) and a DMA domain.
//
// Initialization (Base 3.5.1): the controller is disabled (CC.EN 0, CSTS.RDY awaited 0),
// the admin queues (8 entries) set, it is enabled with 64-byte submission and 16-byte
// completion entries and 4 KiB pages (CSTS.RDY awaited 1, CSTS.CFS a failure); Identify
// Controller, the active namespace list (unless config::nsid names one), Identify
// Namespace, Set Features Number of Queues (one pair), Create I/O Completion Queue and
// Create I/O Submission Queue (physically contiguous, no interrupts). Every wait is
// bounded by a poll count (config), so a controller that never becomes ready, never
// answers an admin command or never disables is reported, not waited on.
//
// I/O: Read, Write (FUA bit 30 for block_write::fua: NVMe has native FUA) and Flush, each
// with its data described by PRPs: PRP1 at the data (dword aligned: buffer_alignment 4),
// PRP2 the next page or a per-command PRP list in the driver's DMA memory. Requests in
// flight: min(QueueDepth, queue entries - 1). Each is an io::op_table slot keyed by a
// command tag; the command identifier is the tag and a per-tag generation, so a completion
// naming a tag not in flight, or a stale or repeated one, is counted and ignored. A
// completion for another submission queue is ignored; a submission-queue head pointer
// that is not between the old head and the tail is not taken (counted). Completions are
// taken from the completion queue by phase tag, at most one queue's worth per poll().
// Without a volatile write cache (Identify Controller VWC) flush() completes at once.
//
// The controller's answers are checked: a status other than success is io_failure,
// unsupported (Invalid Command Opcode) or read_only (Write Protected). Identify data
// is parsed by parse_identify_controller and parse_identify_namespace (fuzzed): a format
// with metadata, a block size outside 512 B to 64 KiB, an LBA format index past the
// table or a zero size is refused at init.
//
// Errors (decision 0096; the README's Errors has each case): read_blocks, write_blocks
// and flush throw from their awaiter's await_resume, the lease back in its pool first,
// never from poll(), check_device() or shutdown() (noexcept): io_failure for a failure
// status or a fatal or vanished controller; invalid_argument with code unsupported
// (Invalid Command Opcode) or invalid_argument (a request the checks refuse);
// state_conflict with code read_only (a write-protected namespace) or closed (the
// controller was stopped). Values: the bytes moved, canceled, and no_buffer_space (a full
// queue, or a lease the DMA domain cannot map). init() returns its init_error.
//
// Cancellation is not forwarded (no Abort): a canceled operation completes when the
// controller answers. A controller that stops answering is recovered with shutdown(); one
// that reports a fatal status (CSTS.CFS) or disappears (CSTS all ones) is found by
// check_device(). Both shut the controller down (CC.SHN, bounded), disable it (bounded),
// and then always turn off its DMA (registers::stop_dma: PCI bus mastering), before any
// buffer in flight is given back; the start turns it on (start_dma).
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): a command and the zeroed queues are
// stored before their doorbell or CC.EN after a dma_wmb; a phase tag is read before the
// rest of its entry after a dma_rmb; and what the CPU read is read before the slot or
// buffer goes back (the completion-queue head doorbell, a read submitted into a buffer
// read before), after another dma_rmb.
//
// The bodies of the parsers, of device's operations and of pci_registers::probe are in
// detail/nvme_impl.hpp.
#pragma once

#include <bit>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>

namespace vtr::nvme {

// Controller registers (Base 3.1.4) and the doorbells after them.
namespace reg {
inline constexpr std::uint32_t cap = 0x00, vs = 0x08, intms = 0x0c, intmc = 0x10, cc = 0x14,
                               csts = 0x1c, aqa = 0x24, asq = 0x28, acq = 0x30, doorbells = 0x1000;
}
namespace cc_bits {
inline constexpr std::uint32_t enable = 1u << 0;
inline constexpr std::uint32_t shn_normal = 1u << 14; // CC.SHN = 01b
inline constexpr std::uint32_t shn_mask = 3u << 14;
inline constexpr std::uint32_t iosqes_64 = 6u << 16, iocqes_16 = 4u << 20;
} // namespace cc_bits
namespace csts_bits {
inline constexpr std::uint32_t ready = 1u << 0, fatal = 1u << 1;
inline constexpr std::uint32_t shst_mask = 3u << 2, shst_complete = 2u << 2;
} // namespace csts_bits
namespace admin_op {
inline constexpr std::uint8_t delete_sq = 0x00, create_sq = 0x01, delete_cq = 0x04,
                              create_cq = 0x05, identify = 0x06, set_features = 0x09;
}
namespace io_op {
inline constexpr std::uint8_t flush = 0x00, write = 0x01, read = 0x02;
}
namespace cns {
inline constexpr std::uint8_t namespace_ = 0x00, controller = 0x01, active_namespaces = 0x02;
}
inline constexpr std::uint8_t feature_number_of_queues = 0x07;
inline constexpr std::uint32_t write_fua = 1u << 30; // CDW12 of Read and Write
// Generic command status values (SCT 0) the driver tells apart.
inline constexpr std::uint8_t sc_invalid_opcode = 0x01, sc_write_protected = 0x20;
inline constexpr std::uint32_t page_size = 4096;
// PCI class of an NVMe controller: mass storage, NVM, NVM Express.
inline constexpr std::uint8_t pci_class = 0x01, pci_subclass = 0x08, pci_prog_if = 0x02;

// Register access to one controller. read32 of a register outside what is mapped returns
// all ones (as a missing device does); write32 there is dropped. 64-bit registers are
// accessed as two 32-bit halves, low first (Base 3.1.4). mapped() is how many bytes of
// registers are mapped: init refuses a doorbell stride that puts a doorbell it uses past
// them. start_dma lets the controller master the bus; stop_dma stops it from reading or
// writing memory at all.
template <class R>
concept registers = requires(R& r, std::uint32_t off, std::uint32_t v) {
  { r.read32(off) } -> std::same_as<std::uint32_t>;
  r.write32(off, v);
  { r.mapped() } -> std::convertible_to<std::uint64_t>;
  r.start_dma();
  r.stop_dma();
};

// --- What the controller reports ------------------------------------------------------------

struct capabilities {            // CAP (Base 3.1.4.1)
  std::uint32_t max_entries = 0; // MQES + 1
  bool contiguous_required = false;
  std::uint8_t timeout_500ms = 0;          // TO
  std::uint8_t doorbell_stride = 0;        // DSTRD: doorbells are 4 << DSTRD bytes apart
  bool nvm_command_set = false;            // CSS bit 0
  std::uint8_t page_min = 0, page_max = 0; // MPSMIN, MPSMAX: 4 KiB << n
};
constexpr capabilities parse_cap(std::uint64_t cap) noexcept;

namespace detail {
inline std::uint16_t le16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(p[0]) |
                                    (std::to_integer<unsigned>(p[1]) << 8));
}
inline std::uint32_t le32(const std::byte* p) noexcept {
  return le16(p) | (std::uint32_t{le16(p + 2)} << 16);
}
inline std::uint64_t le64(const std::byte* p) noexcept {
  return le32(p) | (std::uint64_t{le32(p + 4)} << 32);
}
inline void put32(std::byte* p, std::uint32_t v) noexcept {
  for (int i = 0; i < 4; ++i)
    p[i] = static_cast<std::byte>(v >> (8 * i));
}
inline void put64(std::byte* p, std::uint64_t v) noexcept {
  put32(p, static_cast<std::uint32_t>(v));
  put32(p + 4, static_cast<std::uint32_t>(v >> 32));
}
} // namespace detail

struct controller_identity { // Identify Controller (Base 5.17.2.1)
  std::uint8_t mdts = 0;     // max transfer: 2^mdts minimum pages; 0 = no limit
  std::uint8_t sq_entry_min = 0, sq_entry_max = 0; // SQES: log2 bytes
  std::uint8_t cq_entry_min = 0, cq_entry_max = 0; // CQES
  std::uint32_t namespaces = 0;                    // NN
  bool volatile_cache = false;                     // VWC bit 0
};
inline controller_identity
parse_identify_controller(std::span<const std::byte, page_size> d) noexcept;

enum class namespace_error : std::uint8_t {
  inactive,   // NSZE 0: not an active namespace
  bad_format, // the LBA format index is past the table, or its LBADS is not 9..16
  metadata,   // the format carries metadata (not supported)
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(namespace_error why) noexcept {
  switch (why) {
  case namespace_error::inactive:
    return "there is no storage under this number";
  case namespace_error::bad_format:
    return "the drive says a block size that makes no sense";
  case namespace_error::metadata:
    return "the drive is formatted with extra bytes beside each block";
  }
  return "unknown error";
}
struct namespace_identity {     // Identify Namespace (NVM Command Set 4.1.5.1)
  std::uint64_t blocks = 0;     // NSZE
  std::uint32_t block_size = 0; // 2^LBADS of the format in use
  bool write_protected = false; // NSATTR bit 0
};
inline std::expected<namespace_identity, namespace_error>
parse_identify_namespace(std::span<const std::byte, page_size> d) noexcept;

struct completion_entry {   // Base 4.2.1
  std::uint32_t result = 0; // DW0
  std::uint16_t sq_head = 0, sq_id = 0, cid = 0;
  bool phase = false;
  std::uint16_t status = 0; // the status field: SC bits 7:0, SCT 10:8, CRD, M, DNR
  [[nodiscard]] constexpr std::uint8_t sc() const noexcept {
    return static_cast<std::uint8_t>(status & 0xff);
  }
  [[nodiscard]] constexpr std::uint8_t sct() const noexcept {
    return static_cast<std::uint8_t>((status >> 8) & 7);
  }
  [[nodiscard]] constexpr bool success() const noexcept { return (status & 0x7ff) == 0; }
};
// From the four dwords as the controller wrote them.
constexpr completion_entry decode_completion(std::uint32_t dw0, std::uint32_t dw2,
                                             std::uint32_t dw3) noexcept;

// --- The driver ------------------------------------------------------------------------------

struct config {
  std::uint32_t nsid = 0; // the namespace to drive; 0: the first active one
  // The largest transfer offered to callers (geometry().max_transfer_blocks), further
  // bounded by the controller's MDTS; at most 256 KiB (one PRP list of 64 entries).
  std::uint32_t max_transfer_bytes = 128u << 10;
  // Bounds on register polls: for CSTS.RDY after enabling or disabling, CSTS.SHST after a
  // shutdown notification, and an admin command's completion during init. Each poll is one
  // register read. An estimate, not measured: at a microsecond for a read over PCIe the
  // defaults are about 4, 4 and 1 seconds. The controller's own limit (CAP.TO, in
  // caps().timeout_500ms) is not used, and may be longer.
  std::uint32_t ready_polls = 4'000'000;
  std::uint32_t admin_polls = 4'000'000;
  std::uint32_t shutdown_polls = 1'000'000;

  // Whether a drive could start with these: each wait looks at least once, and a transfer
  // holds a block of the smallest size there is. (`init` answers a larger block than a
  // transfer with transfer_too_small, since only the drive says its block size.)
  [[nodiscard]] constexpr bool valid() const noexcept {
    return max_transfer_bytes >= 512 && ready_polls != 0 && admin_polls != 0 && shutdown_polls != 0;
  }
};

enum class init_error : std::uint8_t {
  absent, // the registers read all ones: no controller there, or it went away
  no_nvm_command_set,
  no_4k_pages,        // the controller cannot use 4 KiB pages
  entry_size,         // it cannot take 64-byte submission or 16-byte completion entries
  disable_timeout,    // CSTS.RDY stayed 1 after CC.EN was cleared
  ready_timeout,      // CSTS.RDY never became 1
  controller_fatal,   // CSTS.CFS
  admin_timeout,      // an admin command was not answered
  admin_failed,       // an admin command failed
  no_namespace,       // no active namespace (or config::nsid is not one)
  unsupported_format, // the namespace's format has metadata
  bad_format,         // its block size or format index is invalid
  no_memory,          // the DMA memory is too small, misaligned or cannot be mapped
  bad_capabilities,   // CAP.MQES 0 (a queue of one entry)
  doorbells_unmapped, // CAP.DSTRD puts the I/O queue's doorbells past the mapped registers
  transfer_too_small, // MDTS is smaller than one block of the namespace
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::absent:
    return "no drive answers at its registers";
  case init_error::no_nvm_command_set:
    return "the drive does not store blocks: is it one of another kind?";
  case init_error::no_4k_pages:
    return "the drive cannot work with memory in pages of 4096 bytes";
  case init_error::entry_size:
    return "the drive takes commands of another size than the usual one";
  case init_error::disable_timeout:
    return "the drive does not stop, so that it can be started anew";
  case init_error::ready_timeout:
    return "the drive does not get ready in time: does it need longer after a power cut?";
  case init_error::controller_fatal:
    return "the drive reports a failure of its own";
  case init_error::admin_timeout:
    return "the drive got ready, and then did not answer a command in time";
  case init_error::admin_failed:
    return "the drive refused a command that it needs to start";
  case init_error::no_namespace:
    return "there is no storage on the drive, or not under this number";
  case init_error::unsupported_format:
    return "the drive's blocks carry extra bytes, which this driver cannot use: format it without";
  case init_error::bad_format:
    return "the drive says a block size that makes no sense";
  case init_error::no_memory:
    return "the memory is too small, not on a multiple of 4096, or out of the drive's reach";
  case init_error::bad_capabilities:
    return "the drive takes only one command at a time, which its standard does not allow";
  case init_error::doorbells_unmapped:
    return "too few of the drive's registers are mapped";
  case init_error::transfer_too_small:
    return "one transfer would be smaller than one block of the drive";
  }
  return "unknown error";
}

struct stats {
  std::uint64_t reads = 0, writes = 0, fua_writes = 0, flushes = 0, doorbells = 0,
                io_errors = 0, // a failure status from the controller
      unsupported = 0,         // Invalid Command Opcode or Namespace Is Write Protected
      bad_cid = 0,             // completions naming no command in flight
      bad_sq_id = 0,           // completions for another submission queue
      bad_sq_head = 0,         // a head pointer outside the commands submitted
      stray_admin = 0,         // admin completions for no admin command
      dma_map_failures = 0,    // requests refused: the lease could not be mapped
      fatal = 0;               // check_device found CSTS.CFS or a missing controller
};

// A device that nobody watches: it has no code or state for what nvme::drive (drive.hpp) adds,
// which is a time for each request, and which writes no flush has confirmed.
struct unwatched {
  static constexpr bool watches = false;
  using owner = unwatched;             // who may call the private functions
  using failures = io::block_failures; // how a request throws
};

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth = 32,
          class Watch = unwatched>
class device {
  static_assert(Dma::coherent, "nvme::device needs a cache-coherent DMA domain");
  static_assert(QueueDepth >= 1 && QueueDepth <= 1023);
  friend typename Watch::owner;

  enum class kind : std::uint8_t { read, write, flush };
  struct payload {
    std::uint16_t tag = 0;
    kind k = kind::read;
    bool mapped = false;
    std::uint32_t bytes = 0;
  };
  using table_type = io::op_table<payload, QueueDepth>;
  using slot = typename table_type::slot;
  struct params {
    std::uint64_t lba;
    std::uint32_t count;
    kind k;
    io::block_write option;
  };
  struct ops_common : Watch::failures { // throws: decision 0096, README's Errors
    using backend_type = device;
    using table_type = device::table_type;
    using params_type = params;
    static table_type& table(device& d) noexcept { return d.table_; }
    static io::result<bool> submit(device& d, slot& s, const params& p) noexcept {
      return d.submit(s, p);
    }
    static void cancel(device&, slot&) noexcept {} // no Abort: completes when answered
  };

public:
  static constexpr std::uint32_t admin_entries = 8;
  // I/O queue entries: room for every tag and the one entry a full queue keeps empty.
  static constexpr std::uint32_t io_entries = std::bit_ceil(std::uint32_t{QueueDepth} + 1);
  static constexpr std::uint32_t prp_list_entries = 64; // per command: 512 bytes
  static constexpr std::uint32_t max_transfer_limit = prp_list_entries * page_size;
  static constexpr std::uint16_t io_queue_id = 1;

  struct transfer_ops : ops_common {
    using result_type = io::completion<std::size_t>;
    static result_type finish(device&, slot& s) noexcept {
      if (s.result < 0)
        return {std::unexpected(static_cast<io::error>(-s.result)), std::move(s.buffer)};
      if (s.payload.k == kind::read)
        s.buffer.commit(static_cast<std::uint32_t>(s.result));
      return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e), std::move(l)};
    }
  };
  struct flush_ops : ops_common {
    using result_type = io::result<void>;
    static result_type finish(device&, slot& s) noexcept {
      if (s.result < 0)
        return std::unexpected(static_cast<io::error>(-s.result));
      return {};
    }
    static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
  };

private:
  static constexpr std::size_t round_page(std::size_t n) noexcept {
    return (n + page_size - 1) / page_size * page_size;
  }
  static constexpr std::size_t asq_at = 0, acq_at = page_size, iosq_at = 2 * page_size;
  static constexpr std::size_t iocq_at = iosq_at + round_page(std::size_t{io_entries} * 64);
  static constexpr std::size_t identify_at = iocq_at + round_page(std::size_t{io_entries} * 16);
  static constexpr std::size_t prp_at = identify_at + page_size;

public:
  // Nobody can put another medium in (vtr/drive/drive.hpp).
  static constexpr bool medium_stays = true;

  // DMA memory init needs: the queues, an identify page and the PRP lists, 4 KiB aligned.
  static constexpr std::size_t memory_needed =
      prp_at + round_page(std::size_t{QueueDepth} * prp_list_entries * 8);

  device() noexcept = default;
  device(const device&) = delete;
  device& operator=(const device&) = delete;
  ~device() { shutdown(); }

  // Initializes the controller and binds the namespace. `mem`: memory_needed bytes of DMA
  // memory, 4 KiB aligned; the driver keeps it until shutdown.
  std::expected<void, init_error> init(R& r, Dma& dma, std::span<std::byte> mem,
                                       const config& cfg = {}) noexcept;

  // --- io::block_device ------------------------------------------------------------------
  [[nodiscard]] io::block_geometry geometry() const noexcept { return g_; }
  io::slot_awaiter<transfer_ops> read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                                             io::cancel_token t = {}) noexcept {
    return {*this, std::move(l), params{lba, count, kind::read, io::block_write::none}, t};
  }
  io::slot_awaiter<transfer_ops> write_blocks(std::uint64_t lba, vtr::lease l,
                                              io::cancel_token t = {},
                                              io::block_write o = io::block_write::none) noexcept {
    return {*this, std::move(l), params{lba, 0, kind::write, o}, t};
  }
  io::slot_awaiter<flush_ops> flush(io::cancel_token t = {}) noexcept {
    return {*this, vtr::lease{}, params{0, 0, kind::flush, io::block_write::none}, t};
  }

  // --- io::event_source: takes the controller's completions -------------------------------
  bool poll() noexcept;

  // A controller that reports a fatal status, or reads as absent, is stopped; every
  // request in flight fails with io_failure (resumed from here). True if that happened.
  bool check_device() noexcept;
  // Shuts the controller down (its cache written back), disables it and stops its DMA,
  // then fails every request in flight with error::closed (resumed from here) and releases
  // the DMA memory. Later requests fail with closed.
  void shutdown() noexcept {
    if (r_ == nullptr)
      return;
    stop(io::error::closed);
  }

  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] std::uint32_t nsid() const noexcept { return nsid_; }
  [[nodiscard]] const capabilities& caps() const noexcept { return caps_; }
  [[nodiscard]] const controller_identity& controller() const noexcept { return ctrl_; }
  [[nodiscard]] std::uint32_t queue_entries() const noexcept { return entries_; }
  [[nodiscard]] const nvme::stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }
  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }

private:
  static std::uint64_t read64(R& r, std::uint32_t off) noexcept {
    const std::uint64_t lo = r.read32(off);
    return lo | (std::uint64_t{r.read32(off + 4)} << 32);
  }
  void write64(std::uint32_t off, std::uint64_t v) noexcept {
    r_->write32(off, static_cast<std::uint32_t>(v));
    r_->write32(off + 4, static_cast<std::uint32_t>(v >> 32));
  }
  std::uint32_t sq_doorbell(std::uint16_t q) const noexcept {
    return reg::doorbells + (2u * q) * (4u << caps_.doorbell_stride);
  }
  std::uint32_t cq_doorbell(std::uint16_t q) const noexcept {
    return reg::doorbells + (2u * q + 1) * (4u << caps_.doorbell_stride);
  }
  std::byte* at(std::size_t off) const noexcept { return mem_.data() + off; }
  std::uint64_t dma_of(std::size_t off) const noexcept { return mem_dma_.value + off; }
  std::span<const std::byte, page_size> identify_page() const noexcept {
    return std::span<const std::byte, page_size>(at(identify_at), page_size);
  }
  static std::uint32_t vread32(const std::byte* p) noexcept {
    return *reinterpret_cast<const volatile std::uint32_t*>(p);
  }
  static constexpr std::int64_t err(io::error e) noexcept { return -static_cast<std::int64_t>(e); }

  struct command {
    std::byte b[64]{};
  };
  static command sqe(std::uint8_t opcode, std::uint32_t nsid, std::uint64_t prp1,
                     std::uint64_t prp2, std::uint32_t cdw10, std::uint32_t cdw11 = 0,
                     std::uint32_t cdw12 = 0) noexcept;
  static void set_cid(command& c, std::uint16_t cid) noexcept {
    c.b[2] = static_cast<std::byte>(cid);
    c.b[3] = static_cast<std::byte>(cid >> 8);
  }

  // --- the start: init, and nvme::drive's, go through these stages, and differ in how they wait
  enum class stage : std::uint8_t { // what the controller has been told, and is waited for
    disabling,
    enabling,
    controller, // Identify Controller
    namespaces, // the active namespace list
    namespace_, // Identify Namespace
    queues,     // Set Features Number of Queues
    completions,
    submissions,
  };
  static constexpr init_error timeout_of(stage at) noexcept {
    return at == stage::disabling  ? init_error::disable_timeout
           : at == stage::enabling ? init_error::ready_timeout
                                   : init_error::admin_timeout;
  }
  // Checks the controller and `mem`, and tells the controller to disable: the first stage. After
  // an error the device is as if nobody had called it.
  std::expected<void, init_error> begin(R& r, Dma& dma, std::span<const std::byte> mem,
                                        const config& cfg) noexcept;
  // One look at what stage `at` waits for. If it is there, the next command is sent, and `at` is
  // the next stage; after the last, true: the device runs. After an error comes fail().
  std::expected<bool, init_error> go_on(stage& at, std::span<std::byte> mem) noexcept;
  // The steps of go_on(). enable: false if the DMA domain does not map `mem`.
  bool enable(std::span<std::byte> mem) noexcept;
  std::expected<void, init_error> set_geometry(const namespace_identity& ns) noexcept;
  void send_admin(command c) noexcept;
  // Whether CSTS.RDY is `ready`; whether the admin command sent last was answered.
  std::expected<bool, init_error> look_ready(bool ready) noexcept;
  std::expected<bool, init_error> look_admin() noexcept;

  void clear_enable() noexcept {
    const std::uint32_t cc = r_->read32(reg::cc);
    r_->write32(reg::cc, cc == ~0u ? 0 : cc & ~(cc_bits::enable | cc_bits::shn_mask));
  }
  // Clears CC.EN and waits for CSTS.RDY 0, bounded.
  void disable() noexcept;
  // Tells a running controller to shut down, and waits, bounded. True if it did, so that its
  // cache is on the medium.
  bool write_back() noexcept;

  io::result<bool> submit(slot& s, const params& p) noexcept;

  std::uint16_t cid_of(std::uint16_t tag) const noexcept {
    return static_cast<std::uint16_t>((gen_[tag] << tag_bits_) | tag);
  }

  // PRP2 for `bytes` at `data` (Base 4.1.1): none within the first page, the next page, or
  // tag's PRP list of the pages after the first.
  std::uint64_t prp2(std::uint16_t tag, std::uint64_t data, std::uint32_t bytes) noexcept;

  void complete(const completion_entry& c) noexcept;

  // Shuts down and disables the controller, stops its DMA, then fails every request in
  // flight with `e`. A watched device waits for the controller only when `e` is closed.
  void stop(io::error e) noexcept;
  // Ends a start that failed.
  std::unexpected<init_error> fail(init_error e) noexcept;

  R* r_ = nullptr;
  Dma* dma_ = nullptr;
  config cfg_{};
  std::span<std::byte> mem_{};
  dma_addr mem_dma_{};
  capabilities caps_{};
  controller_identity ctrl_{};
  io::block_geometry g_{};
  std::uint32_t nsid_ = 0;
  std::uint32_t entries_ = 0;
  std::uint16_t depth_ = 0;
  std::uint16_t asq_tail_ = 0, acq_head_ = 0, admin_cid_ = 0;
  std::uint16_t sq_tail_ = 0, sq_head_ = 0, cq_head_ = 0;
  bool acq_phase_ = true, cq_phase_ = true;
  bool running_ = false;
  std::uint8_t tag_bits_ = 0;
  std::uint16_t free_count_ = 0;
  std::uint16_t free_[QueueDepth]{};
  std::uint16_t gen_[QueueDepth]{};
  std::uint16_t cid_[QueueDepth]{};
  io::op_id owner_[QueueDepth]{};
  bool in_use_[QueueDepth]{};
  table_type table_;
  nvme::stats stats_{};
  [[no_unique_address]] Watch watch_;
};

// --- PCI --------------------------------------------------------------------------------------

// BAR0 of an NVMe function (class 01h, subclass 08h, interface 02h), mapped as MMIO: the
// registers and as many doorbells as fit in what is mapped (at most 64 KiB).
template <pci::config_access C>
class pci_registers {
public:
  static constexpr std::uint64_t max_mapped = 64u << 10;
  static constexpr std::uint64_t min_bar = 0x2000; // registers and the first doorbells

  static bool is_nvme(const pci::device<C>& d) noexcept {
    return d.class_code() == pci_class && d.subclass() == pci_subclass &&
           d.read8(pci::reg::revision + 1) == pci_prog_if;
  }

  // False for a function that is not NVMe, a BAR0 that is absent, I/O space or too small,
  // or one the bridge or mapper cannot reach. Memory decoding is turned on; bus mastering
  // waits for start_dma. One object may probe function after function: each probe forgets
  // what the last one found, and after a refused one there is no controller (reads give all
  // ones). A probe between start_dma and stop_dma panics: a driver runs on the registers, and
  // its shutdown would stop the new controller and leave the old one writing.
  template <class Map>
    requires machine::mmio_mapper<std::remove_cvref_t<Map>>
  [[nodiscard]] bool probe(pci::device<C>& dev, const pci::host_bridge& bridge, Map&& map) noexcept;

  std::uint32_t read32(std::uint32_t off) noexcept {
    return base_ && off % 4 == 0 && off + 4u <= len_
               ? *reinterpret_cast<volatile std::uint32_t*>(base_ + off)
               : ~0u;
  }
  void write32(std::uint32_t off, std::uint32_t v) noexcept {
    if (base_ && off % 4 == 0 && off + 4u <= len_)
      *reinterpret_cast<volatile std::uint32_t*>(base_ + off) = v;
  }
  void start_dma() noexcept {
    if (!dev_)
      return;
    dev_->set_command(pci::cmd::bus_master);
    dma_on_ = true;
  }
  void stop_dma() noexcept {
    if (dev_)
      dev_->set_command(0, pci::cmd::bus_master);
    dma_on_ = false;
  }
  [[nodiscard]] std::uint64_t mapped() const noexcept { return len_; }

private:
  std::optional<pci::device<C>> dev_;
  volatile std::uint8_t* base_ = nullptr;
  std::uint64_t len_ = 0;
  bool dma_on_ = false; // from start_dma to stop_dma: a driver runs
};

} // namespace vtr::nvme

#include <vtr/nvme/detail/nvme_impl.hpp> // IWYU pragma: export
