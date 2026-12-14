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
// unsupported for Invalid Command Opcode, or read_only for Namespace Is Write Protected
// (both counted in stats().unsupported). Identify data
// is parsed by parse_identify_controller and parse_identify_namespace (fuzzed): a format
// with metadata, a block size outside 512 B to 64 KiB, an LBA format index past the
// table or a zero size is refused at init.
//
// Cancellation is not forwarded (no Abort): a canceled operation completes when the
// controller answers. A controller that stops answering is recovered with shutdown(); one
// that reports a fatal status (CSTS.CFS) or disappears (CSTS all ones) is found by
// check_device(). Both shut the controller down (CC.SHN, bounded), disable it (bounded),
// and then always turn off its DMA (registers::stop_dma: PCI bus mastering), before any
// buffer in flight is given back; init turns it on (start_dma).
//
// Errors (decision 0096; concepts.hpp's block_device): read_blocks, write_blocks and flush
// throw from their awaiter's await_resume, never from the completion path (poll(),
// check_device() and shutdown() stay noexcept): io_failure (io_failure) for a failure
// status or a fatal or vanished controller, invalid_argument (unsupported) for Invalid
// Command Opcode, state_conflict (read_only) for Namespace Is Write Protected and for a
// write to a namespace that was read-only at init, invalid_argument (invalid_argument) for
// a request the checks refuse, state_conflict (closed) once the controller was stopped.
// Values: the bytes moved, canceled, and no_buffer_space for a full queue or a lease the
// DMA domain could not map. The lease is back in its pool when the failure is thrown.
// init() keeps its std::expected<void, init_error> until 13j's E9. vtr/nvme/legacy.hpp
// has the old form.
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): a command and the zeroed queues are
// stored before their doorbell or CC.EN after a dma_wmb; a phase tag is read before the
// rest of its entry after a dma_rmb; and what the CPU read is read before the slot or
// buffer goes back (the completion-queue head doorbell, a read submitted into a buffer
// read before), after another dma_rmb.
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
constexpr capabilities parse_cap(std::uint64_t cap) noexcept {
  capabilities c;
  c.max_entries = static_cast<std::uint32_t>(cap & 0xffff) + 1;
  c.contiguous_required = (cap >> 16) & 1;
  c.timeout_500ms = static_cast<std::uint8_t>(cap >> 24);
  c.doorbell_stride = static_cast<std::uint8_t>((cap >> 32) & 0xf);
  c.nvm_command_set = (cap >> 37) & 1;
  c.page_min = static_cast<std::uint8_t>((cap >> 48) & 0xf);
  c.page_max = static_cast<std::uint8_t>((cap >> 52) & 0xf);
  return c;
}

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
parse_identify_controller(std::span<const std::byte, page_size> d) noexcept {
  controller_identity c;
  c.mdts = std::to_integer<std::uint8_t>(d[77]);
  const auto sqes = std::to_integer<std::uint8_t>(d[512]);
  const auto cqes = std::to_integer<std::uint8_t>(d[513]);
  c.sq_entry_min = sqes & 0xf;
  c.sq_entry_max = sqes >> 4;
  c.cq_entry_min = cqes & 0xf;
  c.cq_entry_max = cqes >> 4;
  c.namespaces = detail::le32(d.data() + 516);
  c.volatile_cache = (std::to_integer<std::uint8_t>(d[525]) & 1) != 0;
  return c;
}

enum class namespace_error : std::uint8_t {
  inactive,   // NSZE 0: not an active namespace
  bad_format, // the LBA format index is past the table, or its LBADS is not 9..16
  metadata,   // the format carries metadata (not supported)
};
struct namespace_identity {     // Identify Namespace (NVM Command Set 4.1.5.1)
  std::uint64_t blocks = 0;     // NSZE
  std::uint32_t block_size = 0; // 2^LBADS of the format in use
  bool write_protected = false; // NSATTR bit 0
};
inline std::expected<namespace_identity, namespace_error>
parse_identify_namespace(std::span<const std::byte, page_size> d) noexcept {
  namespace_identity n;
  n.blocks = detail::le64(d.data());
  if (n.blocks == 0)
    return std::unexpected(namespace_error::inactive);
  const unsigned nlbaf = std::to_integer<unsigned>(d[25]); // 0-based count
  const unsigned flbas = std::to_integer<unsigned>(d[26]);
  // The index: bits 3:0, with bits 6:5 above them when there are more than 16 formats.
  const unsigned index = (flbas & 0xf) | (nlbaf >= 16 ? ((flbas >> 5) & 3) << 4 : 0);
  if (index > nlbaf || index >= 64)
    return std::unexpected(namespace_error::bad_format);
  const std::uint32_t lbaf = detail::le32(d.data() + 128 + 4 * index);
  const unsigned ms = lbaf & 0xffff, lbads = (lbaf >> 16) & 0xff;
  if (lbads < 9 || lbads > 16)
    return std::unexpected(namespace_error::bad_format);
  if (ms != 0)
    return std::unexpected(namespace_error::metadata);
  n.block_size = 1u << lbads;
  n.write_protected = (std::to_integer<unsigned>(d[99]) & 1) != 0;
  return n;
}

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
                                             std::uint32_t dw3) noexcept {
  completion_entry e;
  e.result = dw0;
  e.sq_head = static_cast<std::uint16_t>(dw2);
  e.sq_id = static_cast<std::uint16_t>(dw2 >> 16);
  e.cid = static_cast<std::uint16_t>(dw3);
  e.phase = (dw3 >> 16) & 1;
  e.status = static_cast<std::uint16_t>(dw3 >> 17);
  return e;
}

// --- The driver ------------------------------------------------------------------------------

struct config {
  std::uint32_t nsid = 0; // the namespace to drive; 0: the first active one
  // The largest transfer offered to callers (geometry().max_transfer_blocks), further
  // bounded by the controller's MDTS; at most 256 KiB (one PRP list of 64 entries).
  std::uint32_t max_transfer_bytes = 128u << 10;
  // Bounds on register polls: for CSTS.RDY after enabling or disabling, CSTS.SHST after a
  // shutdown notification, and an admin command's completion during init. Each read is an
  // MMIO exit under a hypervisor (microseconds), so the defaults are seconds.
  std::uint32_t ready_polls = 4'000'000;
  std::uint32_t admin_polls = 4'000'000;
  std::uint32_t shutdown_polls = 1'000'000;
};

enum class init_error : std::uint8_t {
  absent, // CAP reads all ones: no controller there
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

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth = 32>
class device {
  static_assert(Dma::coherent, "nvme::device needs a cache-coherent DMA domain");
  static_assert(QueueDepth >= 1 && QueueDepth <= 1023);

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
  // Converted (decision 0096): failures throw through io::raise_block_failure.
  struct ops_common : io::block_failures {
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
                                       const config& cfg = {}) noexcept {
    if (r_ != nullptr)
      shutdown();
    cfg_ = cfg;
    const std::uint64_t cap = read64(r, reg::cap);
    if (cap == ~std::uint64_t{0})
      return std::unexpected(init_error::absent);
    caps_ = parse_cap(cap);
    if (!caps_.nvm_command_set)
      return std::unexpected(init_error::no_nvm_command_set);
    if (caps_.page_min != 0)
      return std::unexpected(init_error::no_4k_pages);
    if (caps_.max_entries < 2)
      return std::unexpected(init_error::bad_capabilities);
    // The last doorbell the driver writes (the I/O completion queue's) must be mapped: a
    // write past the window is dropped, and every command would wait for ever.
    if (std::uint64_t{cq_doorbell(io_queue_id)} + 4 > static_cast<std::uint64_t>(r.mapped()))
      return std::unexpected(init_error::doorbells_unmapped);
    if (mem.size() < memory_needed || reinterpret_cast<std::uintptr_t>(mem.data()) % page_size != 0)
      return std::unexpected(init_error::no_memory);
    r_ = &r;
    dma_ = &dma;
    r.start_dma();
    if (!disable())
      return fail(init_error::disable_timeout);
    std::memset(mem.data(), 0, memory_needed);
    if (const auto a = dma.map_static(mem.first(memory_needed))) {
      mem_ = mem.first(memory_needed);
      mem_dma_ = *a;
    } else {
      return fail(init_error::no_memory);
    }
    asq_tail_ = acq_head_ = 0;
    acq_phase_ = true;
    admin_cid_ = 0;
    r.write32(reg::aqa, ((admin_entries - 1) << 16) | (admin_entries - 1));
    write64(reg::asq, dma_of(asq_at));
    write64(reg::acq, dma_of(acq_at));
    barrier::dma_wmb(); // the zeroed queues before the controller may use them
    r.write32(reg::cc, cc_bits::enable | cc_bits::iosqes_64 | cc_bits::iocqes_16);
    if (auto e = wait_ready(true); e)
      return fail(*e);

    // Identify Controller.
    if (auto c = admin(sqe(admin_op::identify, 0, dma_of(identify_at), 0, cns::controller)); !c)
      return fail(c.error());
    ctrl_ = parse_identify_controller(identify_page());
    // The entry sizes this driver uses (6: 64 bytes, 4: 16 bytes) within what it supports.
    if (ctrl_.sq_entry_min > 6 || (ctrl_.sq_entry_max != 0 && ctrl_.sq_entry_max < 6) ||
        ctrl_.cq_entry_min > 4 || (ctrl_.cq_entry_max != 0 && ctrl_.cq_entry_max < 4))
      return fail(init_error::entry_size);

    // The namespace: the one named, or the first in the active list.
    nsid_ = cfg.nsid;
    if (nsid_ == 0) {
      if (auto c =
              admin(sqe(admin_op::identify, 0, dma_of(identify_at), 0, cns::active_namespaces));
          !c)
        return fail(c.error());
      nsid_ = detail::le32(identify_page().data()); // ascending; 0 ends the list
      if (nsid_ == 0 || nsid_ >= 0xfffffffeu)
        return fail(init_error::no_namespace);
    }
    if (auto c = admin(sqe(admin_op::identify, nsid_, dma_of(identify_at), 0, cns::namespace_)); !c)
      return fail(c.error() == init_error::admin_failed ? init_error::no_namespace : c.error());
    const auto ns = parse_identify_namespace(identify_page());
    if (!ns)
      return fail(ns.error() == namespace_error::inactive   ? init_error::no_namespace
                  : ns.error() == namespace_error::metadata ? init_error::unsupported_format
                                                            : init_error::bad_format);

    // One I/O queue pair.
    entries_ = io_entries < caps_.max_entries ? io_entries : caps_.max_entries;
    depth_ = static_cast<std::uint16_t>(entries_ - 1 < QueueDepth ? entries_ - 1 : QueueDepth);
    if (auto c = admin(sqe(admin_op::set_features, 0, 0, 0, feature_number_of_queues, 0)); !c)
      return fail(c.error());
    if (auto c = admin(sqe(admin_op::create_cq, 0, dma_of(iocq_at), 0,
                           ((entries_ - 1) << 16) | io_queue_id, 1 /* PC, no interrupts */));
        !c)
      return fail(c.error());
    if (auto c = admin(sqe(admin_op::create_sq, 0, dma_of(iosq_at), 0,
                           ((entries_ - 1) << 16) | io_queue_id,
                           (std::uint32_t{io_queue_id} << 16) | 1 /* PC */));
        !c)
      return fail(c.error());
    sq_tail_ = sq_head_ = cq_head_ = 0;
    cq_phase_ = true;
    free_count_ = 0;
    for (std::uint16_t t = depth_; t > 0; --t)
      free_[free_count_++] = static_cast<std::uint16_t>(t - 1);
    tag_bits_ = static_cast<std::uint8_t>(std::bit_width(std::uint32_t{depth_ - 1u}));

    // The geometry.
    g_.block_size = ns->block_size;
    g_.block_count = ns->blocks;
    std::uint64_t max_bytes =
        cfg.max_transfer_bytes < max_transfer_limit ? cfg.max_transfer_bytes : max_transfer_limit;
    if (ctrl_.mdts != 0 && ctrl_.mdts < 32) {
      const std::uint64_t mdts_bytes = std::uint64_t{page_size} << ctrl_.mdts;
      // Every request moves at least one block: one over MDTS would be refused.
      if (mdts_bytes < g_.block_size)
        return fail(init_error::transfer_too_small);
      if (mdts_bytes < max_bytes)
        max_bytes = mdts_bytes;
    }
    std::uint64_t blocks = max_bytes / g_.block_size;
    if (blocks > 65536) // NLB is 16 bits, 0-based
      blocks = 65536;
    g_.max_transfer_blocks = blocks ? static_cast<std::uint32_t>(blocks) : 1;
    // A block larger than the transfer limit still needs one block per request; its pages
    // must fit the PRP list.
    if (std::uint64_t{g_.max_transfer_blocks} * g_.block_size > max_transfer_limit)
      return fail(init_error::bad_format);
    g_.buffer_alignment = 4;
    g_.queue_depth = depth_;
    g_.read_only = ns->write_protected;
    g_.volatile_cache = ctrl_.volatile_cache;
    g_.native_fua = true;
    running_ = true;
    return {};
  }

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
  bool poll() noexcept {
    if (!running_)
      return false;
    bool any = false;
    for (std::uint32_t n = 0; n < entries_ && running_; ++n) {
      const std::byte* e = at(iocq_at) + std::size_t{cq_head_} * 16;
      const std::uint32_t dw3 = vread32(e + 12);
      if (((dw3 >> 16) & 1) != (cq_phase_ ? 1u : 0u))
        break;
      barrier::dma_rmb(); // the phase tag before the rest of the entry
      const completion_entry c = decode_completion(vread32(e), vread32(e + 8), dw3);
      if (++cq_head_ == entries_) {
        cq_head_ = 0;
        cq_phase_ = !cq_phase_;
      }
      any = true;
      // The head goes back before the command's waiter runs, which may submit or stop;
      // the entry is read before its slot is returned.
      barrier::dma_rmb();
      r_->write32(cq_doorbell(io_queue_id), cq_head_);
      complete(c);
    }
    return any;
  }

  // A controller that reports a fatal status, or reads as absent, is stopped; every
  // request in flight fails with io_failure (resumed from here). True if that happened.
  bool check_device() noexcept {
    if (!running_)
      return false;
    const std::uint32_t csts = r_->read32(reg::csts);
    if (csts != ~0u && !(csts & csts_bits::fatal))
      return false;
    ++stats_.fatal;
    stop(io::error::io_failure);
    return true;
  }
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
                     std::uint32_t cdw12 = 0) noexcept {
    command c;
    c.b[0] = static_cast<std::byte>(opcode);
    detail::put32(c.b + 4, nsid);
    detail::put64(c.b + 24, prp1);
    detail::put64(c.b + 32, prp2);
    detail::put32(c.b + 40, cdw10);
    detail::put32(c.b + 44, cdw11);
    detail::put32(c.b + 48, cdw12);
    return c;
  }
  static void set_cid(command& c, std::uint16_t cid) noexcept {
    c.b[2] = static_cast<std::byte>(cid);
    c.b[3] = static_cast<std::byte>(cid >> 8);
  }

  // Waits for CSTS.RDY to read `ready`, bounded; nothing on success.
  std::optional<init_error> wait_ready(bool ready) noexcept {
    for (std::uint32_t i = 0; i < cfg_.ready_polls; ++i) {
      const std::uint32_t csts = r_->read32(reg::csts);
      if (csts == ~0u)
        return init_error::absent;
      if (ready && (csts & csts_bits::fatal))
        return init_error::controller_fatal;
      if (((csts & csts_bits::ready) != 0) == ready)
        return std::nullopt;
    }
    return ready ? init_error::ready_timeout : init_error::disable_timeout;
  }
  // Clears CC.EN and waits for CSTS.RDY 0. False if it stays 1.
  bool disable() noexcept {
    const std::uint32_t cc = r_->read32(reg::cc);
    r_->write32(reg::cc, cc == ~0u ? 0 : cc & ~(cc_bits::enable | cc_bits::shn_mask));
    return !wait_ready(false).has_value();
  }

  // One admin command, its completion awaited (init only). The result dword on success.
  std::expected<std::uint32_t, init_error> admin(command c) noexcept {
    const std::uint16_t cid = ++admin_cid_;
    set_cid(c, cid);
    std::memcpy(at(asq_at) + std::size_t{asq_tail_} * 64, c.b, 64);
    asq_tail_ = static_cast<std::uint16_t>((asq_tail_ + 1) % admin_entries);
    barrier::dma_wmb(); // the command before the doorbell
    r_->write32(sq_doorbell(0), asq_tail_);
    for (std::uint32_t i = 0; i < cfg_.admin_polls; ++i) {
      const std::byte* e = at(acq_at) + std::size_t{acq_head_} * 16;
      const std::uint32_t dw3 = vread32(e + 12);
      if (((dw3 >> 16) & 1) != (acq_phase_ ? 1u : 0u)) {
        if ((i & 0xff) == 0xff) {
          const std::uint32_t csts = r_->read32(reg::csts);
          if (csts == ~0u || (csts & csts_bits::fatal))
            return std::unexpected(init_error::controller_fatal);
        }
        continue;
      }
      barrier::dma_rmb(); // the phase tag before the rest of the entry and the data
      const completion_entry ce = decode_completion(vread32(e), vread32(e + 8), dw3);
      if (++acq_head_ == admin_entries) {
        acq_head_ = 0;
        acq_phase_ = !acq_phase_;
      }
      barrier::dma_rmb(); // the entry read before its slot is returned
      r_->write32(cq_doorbell(0), acq_head_);
      if (ce.cid != cid || ce.sq_id != 0) {
        ++stats_.stray_admin;
        continue;
      }
      if (!ce.success())
        return std::unexpected(init_error::admin_failed);
      return ce.result;
    }
    return std::unexpected(init_error::admin_timeout);
  }

  io::result<bool> submit(slot& s, const params& p) noexcept {
    s.payload.k = p.k;
    if (!running_)
      return std::unexpected(io::error::closed);
    std::uint32_t count = 0;
    if (p.k == kind::flush) {
      ++stats_.flushes;
      if (!ctrl_.volatile_cache) {
        s.result = 0; // no volatile cache: nothing to write back
        return true;
      }
    } else if (p.k == kind::read) {
      auto bytes = io::check_block_read(g_, p.lba, p.count, s.buffer);
      if (!bytes)
        return std::unexpected(bytes.error());
      s.payload.bytes = *bytes;
      count = p.count;
    } else {
      auto c = io::check_block_write(g_, p.lba, s.buffer);
      if (!c)
        return std::unexpected(c.error());
      s.payload.bytes = s.buffer.size();
      count = *c;
    }
    if (free_count_ == 0 || (sq_tail_ + 1) % entries_ == sq_head_)
      return std::unexpected(io::error::no_buffer_space);
    const std::uint16_t tag = free_[free_count_ - 1];
    command c;
    if (p.k == kind::flush) {
      c = sqe(io_op::flush, nsid_, 0, 0, 0);
    } else {
      const auto dir = p.k == kind::read ? machine::dma_direction::from_device
                                         : machine::dma_direction::to_device;
      const auto a = dma_->map(s.buffer, dir);
      if (!a) {
        ++stats_.dma_map_failures;
        return std::unexpected(io::error::no_buffer_space);
      }
      s.payload.mapped = true;
      const std::byte* start =
          p.k == kind::read ? s.buffer.spare().data() : s.buffer.bytes().data();
      const std::uint64_t data =
          a->value + static_cast<std::uint64_t>(start - machine::dma_range(s.buffer).data());
      const bool fua = p.k == kind::write && p.option == io::block_write::fua;
      c = sqe(p.k == kind::read ? io_op::read : io_op::write, nsid_, data,
              prp2(tag, data, s.payload.bytes), static_cast<std::uint32_t>(p.lba),
              static_cast<std::uint32_t>(p.lba >> 32), (count - 1) | (fua ? write_fua : 0));
      if (p.k == kind::read)
        ++stats_.reads;
      else
        ++stats_.writes;
      if (fua)
        ++stats_.fua_writes;
    }
    --free_count_;
    s.payload.tag = tag;
    gen_[tag] = static_cast<std::uint16_t>(gen_[tag] + 1);
    std::uint16_t cid = cid_of(tag);
    if (cid == 0xffff) { // reserved
      gen_[tag] = static_cast<std::uint16_t>(gen_[tag] + 1);
      cid = cid_of(tag);
    }
    cid_[tag] = cid;
    owner_[tag] = table_.id_of(s);
    in_use_[tag] = true;
    set_cid(c, cid);
    std::memcpy(at(iosq_at) + std::size_t{sq_tail_} * 64, c.b, 64);
    sq_tail_ = static_cast<std::uint16_t>((sq_tail_ + 1) % entries_);
    barrier::dma_rmb(); // what was read of a read's buffer before, before it goes back
    barrier::dma_wmb(); // the command (and a write's data) before the doorbell
    ++stats_.doorbells;
    r_->write32(sq_doorbell(io_queue_id), sq_tail_);
    return false;
  }

  std::uint16_t cid_of(std::uint16_t tag) const noexcept {
    return static_cast<std::uint16_t>((gen_[tag] << tag_bits_) | tag);
  }

  // PRP2 for `bytes` at `data` (Base 4.1.1): none within the first page, the next page, or
  // tag's PRP list of the pages after the first.
  std::uint64_t prp2(std::uint16_t tag, std::uint64_t data, std::uint32_t bytes) noexcept {
    const std::uint32_t first = page_size - static_cast<std::uint32_t>(data % page_size);
    if (bytes <= first)
      return 0;
    const std::uint64_t next = data + first;
    const std::uint32_t rest = bytes - first;
    if (rest <= page_size)
      return next;
    const std::uint32_t pages = (rest + page_size - 1) / page_size; // <= prp_list_entries
    const std::size_t list = prp_at + std::size_t{tag} * prp_list_entries * 8;
    for (std::uint32_t i = 0; i < pages; ++i)
      detail::put64(at(list) + std::size_t{i} * 8, next + std::uint64_t{i} * page_size);
    return dma_of(list);
  }

  void complete(const completion_entry& c) noexcept {
    if (c.sq_id != io_queue_id) {
      ++stats_.bad_sq_id;
      return;
    }
    // The head may only move forward over commands submitted: from sq_head_ to sq_tail_.
    const std::uint32_t submitted = (sq_tail_ + entries_ - sq_head_) % entries_;
    const std::uint32_t moved = (c.sq_head + entries_ - sq_head_) % entries_;
    if (c.sq_head >= entries_ || moved > submitted)
      ++stats_.bad_sq_head;
    else
      sq_head_ = c.sq_head;
    const std::uint16_t tag = c.cid & static_cast<std::uint16_t>((1u << tag_bits_) - 1);
    if (tag >= depth_ || !in_use_[tag] || cid_[tag] != c.cid) {
      ++stats_.bad_cid;
      return;
    }
    slot* s = table_.lookup(owner_[tag]);
    if (s == nullptr) { // cannot happen while in_use_ (the slot is freed only through here)
      ++stats_.bad_cid;
      return;
    }
    payload& p = s->payload;
    std::int64_t result = p.k == kind::flush ? 0 : std::int64_t{p.bytes};
    if (!c.success()) {
      if (c.sct() == 0 && (c.sc() == sc_invalid_opcode || c.sc() == sc_write_protected)) {
        ++stats_.unsupported;
        result = err(c.sc() == sc_write_protected ? io::error::read_only : io::error::unsupported);
      } else {
        ++stats_.io_errors;
        result = err(io::error::io_failure);
      }
    }
    if (p.mapped) {
      dma_->unmap(s->buffer, p.k == kind::read ? machine::dma_direction::from_device
                                               : machine::dma_direction::to_device);
      p.mapped = false;
    }
    in_use_[tag] = false;
    free_[free_count_++] = tag;
    if (auto h = table_.complete(owner_[tag], result))
      h.resume();
  }

  // Shuts down and disables the controller, stops its DMA, then fails every request in
  // flight with `e`.
  void stop(io::error e) noexcept {
    running_ = false;
    const std::uint32_t csts = r_->read32(reg::csts);
    if (csts != ~0u && (csts & csts_bits::ready) && !mem_.empty()) {
      // A normal shutdown: the controller writes back its cache (Base 3.6.1), bounded.
      const std::uint32_t cc = r_->read32(reg::cc);
      r_->write32(reg::cc, (cc & ~cc_bits::shn_mask) | cc_bits::shn_normal);
      for (std::uint32_t i = 0; i < cfg_.shutdown_polls; ++i) {
        const std::uint32_t s = r_->read32(reg::csts);
        if (s == ~0u || (s & csts_bits::shst_mask) == csts_bits::shst_complete)
          break;
      }
    }
    (void)disable();
    // Whether or not it disabled, the controller touches no memory from here on.
    r_->stop_dma();
    for (std::uint16_t t = 0; t < depth_; ++t) {
      if (!in_use_[t])
        continue;
      in_use_[t] = false;
      slot* s = table_.lookup(owner_[t]);
      if (s == nullptr)
        continue;
      if (s->payload.mapped) {
        dma_->unmap(s->buffer, s->payload.k == kind::read ? machine::dma_direction::from_device
                                                          : machine::dma_direction::to_device);
        s->payload.mapped = false;
      }
      if (auto h = table_.complete(owner_[t], err(e)))
        h.resume();
    }
    free_count_ = 0;
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    r_ = nullptr;
  }
  std::unexpected<init_error> fail(init_error e) noexcept {
    (void)disable();
    r_->stop_dma();
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
    r_ = nullptr;
    return std::unexpected(e);
  }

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
  // waits for start_dma.
  template <class Map>
    requires machine::mmio_mapper<std::remove_cvref_t<Map>>
  bool probe(pci::device<C>& dev, const pci::host_bridge& bridge, Map&& map) noexcept {
    if (!is_nvme(dev))
      return false;
    const pci::bar b = dev.read_bar(0);
    if (!b.present() || !b.memory || b.size < min_bar)
      return false;
    const std::uint64_t len = b.size < max_mapped ? b.size : max_mapped;
    const auto phys = bridge.to_phys(b.base, len);
    if (!phys)
      return false;
    auto* p = static_cast<volatile std::uint8_t*>(map(*phys, len));
    if (p == nullptr)
      return false;
    dev.set_command(static_cast<std::uint16_t>(pci::cmd::memory | pci::cmd::intx_disable),
                    pci::cmd::bus_master);
    dev_.emplace(dev);
    base_ = p;
    len_ = len;
    return true;
  }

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
    if (dev_)
      dev_->set_command(pci::cmd::bus_master);
  }
  void stop_dma() noexcept {
    if (dev_)
      dev_->set_command(0, pci::cmd::bus_master);
  }
  [[nodiscard]] std::uint64_t mapped() const noexcept { return len_; }

private:
  std::optional<pci::device<C>> dev_;
  volatile std::uint8_t* base_ = nullptr;
  std::uint64_t len_ = 0;
};

} // namespace vtr::nvme
