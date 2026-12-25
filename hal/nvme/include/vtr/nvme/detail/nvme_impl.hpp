// The bodies of nvme.hpp's parsers (parse_cap, parse_identify_controller,
// parse_identify_namespace, decode_completion), of device's initialization, submission,
// completion and stop, and of pci_registers::probe. Their declarations and contracts are
// in `../nvme.hpp`, which includes this file at its end; included first, it includes
// nvme.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/nvme/nvme.hpp> // IWYU pragma: keep

namespace vtr::nvme {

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

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<void, init_error>
device<R, Dma, QueueDepth, Watch>::init(R& r, Dma& dma, std::span<std::byte> mem,
                                        const config& cfg) noexcept {
  if (const auto begun = begin(r, dma, mem, cfg); !begun)
    return begun;
  stage at = stage::disabling;
  for (std::uint32_t looks = 0;;) {
    const stage before = at;
    const auto runs = go_on(at, mem);
    if (!runs)
      return fail(runs.error());
    if (*runs)
      return {};
    if (at != before)
      looks = 0;
    else if (++looks >= (at <= stage::enabling ? cfg_.ready_polls : cfg_.admin_polls))
      return fail(timeout_of(at));
  }
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<void, init_error>
device<R, Dma, QueueDepth, Watch>::begin(R& r, Dma& dma, std::span<const std::byte> mem,
                                         const config& cfg) noexcept {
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
  clear_enable();
  return {};
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<bool, init_error>
device<R, Dma, QueueDepth, Watch>::go_on(stage& at, std::span<std::byte> mem) noexcept {
  const auto here = at <= stage::enabling ? look_ready(at == stage::enabling) : look_admin();
  if (!here)
    return std::unexpected(at == stage::namespace_ && here.error() == init_error::admin_failed
                               ? init_error::no_namespace
                               : here.error());
  if (!*here)
    return false;

  // The next command, sent once at the end: most often an Identify, of `cdw10`.
  std::uint8_t opcode = admin_op::identify;
  std::uint32_t nsid = 0, cdw10 = cns::controller, cdw11 = 0;
  std::size_t memory_at = identify_at;
  stage next = stage::controller;
  switch (at) {
  case stage::disabling:
    r_->start_dma(); // not before: until it was disabled it may use the memory that it had
    if (!enable(mem))
      return std::unexpected(init_error::no_memory);
    at = stage::enabling;
    return false;
  case stage::enabling:
    break;
  case stage::controller:
    ctrl_ = parse_identify_controller(identify_page());
    // The entry sizes this driver uses (6: 64 bytes, 4: 16 bytes) within what it supports.
    if (ctrl_.sq_entry_min > 6 || (ctrl_.sq_entry_max != 0 && ctrl_.sq_entry_max < 6) ||
        ctrl_.cq_entry_min > 4 || (ctrl_.cq_entry_max != 0 && ctrl_.cq_entry_max < 4))
      return std::unexpected(init_error::entry_size);
    // The namespace: the one named, or the first in the active list.
    nsid = nsid_ = cfg_.nsid;
    cdw10 = nsid != 0 ? cns::namespace_ : cns::active_namespaces;
    next = nsid != 0 ? stage::namespace_ : stage::namespaces;
    break;
  case stage::namespaces:
    nsid = nsid_ = detail::le32(identify_page().data()); // ascending; 0 ends the list
    if (nsid == 0 || nsid >= 0xfffffffeu)
      return std::unexpected(init_error::no_namespace);
    cdw10 = cns::namespace_;
    next = stage::namespace_;
    break;
  case stage::namespace_: {
    const auto ns = parse_identify_namespace(identify_page());
    if (!ns)
      return std::unexpected(ns.error() == namespace_error::inactive ? init_error::no_namespace
                             : ns.error() == namespace_error::metadata
                                 ? init_error::unsupported_format
                                 : init_error::bad_format);
    // One I/O queue pair.
    entries_ = io_entries < caps_.max_entries ? io_entries : caps_.max_entries;
    depth_ = static_cast<std::uint16_t>(entries_ - 1 < QueueDepth ? entries_ - 1 : QueueDepth);
    if (const auto fits = set_geometry(*ns); !fits)
      return std::unexpected(fits.error());
    opcode = admin_op::set_features; // no memory, and no queues but the first pair
    cdw10 = feature_number_of_queues;
    next = stage::queues;
    break;
  }
  case stage::queues:
  case stage::completions: {
    const bool completions = at == stage::queues;
    opcode = completions ? admin_op::create_cq : admin_op::create_sq;
    memory_at = completions ? iocq_at : iosq_at;
    cdw10 = ((entries_ - 1) << 16) | io_queue_id;
    // Physically contiguous. The answers' queue sends no interrupts unless somebody waits for
    // them, and then those of vector 0; the other queue names the answers' queue.
    cdw11 = completions ? 1 : (std::uint32_t{io_queue_id} << 16) | 1;
    if constexpr (Watch::watches)
      cdw11 |= completions && watch_.interrupts() ? 2u : 0u;
    next = completions ? stage::completions : stage::submissions;
    break;
  }
  case stage::submissions:
    sq_tail_ = sq_head_ = cq_head_ = 0;
    cq_phase_ = true;
    free_count_ = 0;
    for (std::uint16_t t = depth_; t > 0; --t)
      free_[free_count_++] = static_cast<std::uint16_t>(t - 1);
    tag_bits_ = static_cast<std::uint8_t>(std::bit_width(std::uint32_t{depth_ - 1u}));
    running_ = true;
    return true;
  }
  send_admin(sqe(opcode, nsid, dma_of(memory_at), 0, cdw10, cdw11));
  at = next;
  return false;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool device<R, Dma, QueueDepth, Watch>::enable(std::span<std::byte> mem) noexcept {
  std::memset(mem.data(), 0, memory_needed);
  const auto a = dma_->map_static(mem.first(memory_needed));
  if (!a)
    return false;
  mem_ = mem.first(memory_needed);
  mem_dma_ = *a;
  asq_tail_ = acq_head_ = 0;
  acq_phase_ = true;
  admin_cid_ = 0;
  r_->write32(reg::aqa, ((admin_entries - 1) << 16) | (admin_entries - 1));
  write64(reg::asq, dma_of(asq_at));
  write64(reg::acq, dma_of(acq_at));
  barrier::dma_wmb(); // the zeroed queues before the controller may use them
  r_->write32(reg::cc, cc_bits::enable | cc_bits::iosqes_64 | cc_bits::iocqes_16);
  return true;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<void, init_error>
device<R, Dma, QueueDepth, Watch>::set_geometry(const namespace_identity& ns) noexcept {
  g_.block_size = ns.block_size;
  g_.block_count = ns.blocks;
  std::uint64_t max_bytes =
      cfg_.max_transfer_bytes < max_transfer_limit ? cfg_.max_transfer_bytes : max_transfer_limit;
  if (ctrl_.mdts != 0 && ctrl_.mdts < 32) {
    const std::uint64_t mdts_bytes = std::uint64_t{page_size} << ctrl_.mdts;
    // Every request moves at least one block: one over MDTS would be refused.
    if (mdts_bytes < g_.block_size)
      return std::unexpected(init_error::transfer_too_small);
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
    return std::unexpected(init_error::bad_format);
  g_.buffer_alignment = 4;
  g_.queue_depth = depth_;
  g_.read_only = ns.write_protected;
  g_.volatile_cache = ctrl_.volatile_cache;
  g_.native_fua = true;
  return {};
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool device<R, Dma, QueueDepth, Watch>::poll() noexcept {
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

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool device<R, Dma, QueueDepth, Watch>::check_device() noexcept {
  if (!running_)
    return false;
  const std::uint32_t csts = r_->read32(reg::csts);
  if (csts != ~0u && !(csts & csts_bits::fatal))
    return false;
  ++stats_.fatal;
  stop(io::error::io_failure);
  return true;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
auto device<R, Dma, QueueDepth, Watch>::sqe(std::uint8_t opcode, std::uint32_t nsid,
                                            std::uint64_t prp1, std::uint64_t prp2,
                                            std::uint32_t cdw10, std::uint32_t cdw11,
                                            std::uint32_t cdw12) noexcept -> command {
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

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<bool, init_error> device<R, Dma, QueueDepth, Watch>::look_ready(bool ready) noexcept {
  const std::uint32_t csts = r_->read32(reg::csts);
  if (csts == ~0u)
    return std::unexpected(init_error::absent);
  if (ready && (csts & csts_bits::fatal))
    return std::unexpected(init_error::controller_fatal);
  return ((csts & csts_bits::ready) != 0) == ready;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void device<R, Dma, QueueDepth, Watch>::disable() noexcept {
  clear_enable();
  for (std::uint32_t i = 0; i < cfg_.ready_polls; ++i)
    if (const auto off = look_ready(false); !off || *off)
      return;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void device<R, Dma, QueueDepth, Watch>::send_admin(command c) noexcept {
  set_cid(c, ++admin_cid_);
  std::memcpy(at(asq_at) + std::size_t{asq_tail_} * 64, c.b, 64);
  asq_tail_ = static_cast<std::uint16_t>((asq_tail_ + 1) % admin_entries);
  barrier::dma_wmb(); // the command before the doorbell
  r_->write32(sq_doorbell(0), asq_tail_);
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::expected<bool, init_error> device<R, Dma, QueueDepth, Watch>::look_admin() noexcept {
  const std::byte* e = at(acq_at) + std::size_t{acq_head_} * 16;
  const std::uint32_t dw3 = vread32(e + 12);
  if (((dw3 >> 16) & 1) != (acq_phase_ ? 1u : 0u)) {
    // Each look reads a register, which is what makes admin_polls a time.
    const std::uint32_t csts = r_->read32(reg::csts);
    if (csts == ~0u)
      return std::unexpected(init_error::absent);
    if (csts & csts_bits::fatal)
      return std::unexpected(init_error::controller_fatal);
    return false;
  }
  barrier::dma_rmb(); // the phase tag before the rest of the entry and the data
  const completion_entry ce = decode_completion(vread32(e), vread32(e + 8), dw3);
  if (++acq_head_ == admin_entries) {
    acq_head_ = 0;
    acq_phase_ = !acq_phase_;
  }
  barrier::dma_rmb(); // the entry read before its slot is returned
  r_->write32(cq_doorbell(0), acq_head_);
  if (ce.cid != admin_cid_ || ce.sq_id != 0) {
    ++stats_.stray_admin;
    return false;
  }
  if (!ce.success())
    return std::unexpected(init_error::admin_failed);
  return true;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
io::result<bool> device<R, Dma, QueueDepth, Watch>::submit(slot& s, const params& p) noexcept {
  s.payload.k = p.k;
  if (!running_)
    return std::unexpected(io::error::closed);
  std::uint32_t count = 0;
  if (p.k == kind::flush) {
    if constexpr (Watch::watches)
      if (watch_.tell_loss())
        return std::unexpected(io::error::io_failure);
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
    const auto dir = p.k == kind::read ? machine::dma_read_direction(s.buffer)
                                       : machine::dma_direction::to_device;
    const auto a = dma_->map(s.buffer, dir);
    if (!a) {
      ++stats_.dma_map_failures;
      return std::unexpected(io::error::no_buffer_space);
    }
    s.payload.mapped = true;
    const std::byte* start = p.k == kind::read ? s.buffer.spare().data() : s.buffer.bytes().data();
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
  if constexpr (Watch::watches)
    watch_.submitted(tag, p.k == kind::flush,
                     p.k == kind::write && p.option != io::block_write::fua && g_.volatile_cache);
  return false;
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::uint64_t device<R, Dma, QueueDepth, Watch>::prp2(std::uint16_t tag, std::uint64_t data,
                                                      std::uint32_t bytes) noexcept {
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

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void device<R, Dma, QueueDepth, Watch>::complete(const completion_entry& c) noexcept {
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
    dma_->unmap(s->buffer, p.k == kind::read ? machine::dma_read_direction(s->buffer)
                                             : machine::dma_direction::to_device);
    p.mapped = false;
  }
  in_use_[tag] = false;
  free_[free_count_++] = tag;
  if constexpr (Watch::watches)
    watch_.answered(tag, result >= 0);
  if (auto h = table_.complete(owner_[tag], result))
    h.resume();
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
void device<R, Dma, QueueDepth, Watch>::stop(io::error e) noexcept {
  running_ = false;
  if constexpr (Watch::watches) {
    // A drive that is lost is not waited for: its DMA ends at the PCI function, below.
    const bool asked = e == io::error::closed;
    watch_.stopped(asked && write_back());
    if (asked)
      disable();
    else
      clear_enable();
  } else {
    (void)write_back();
    disable();
  }
  // Whether or not it disabled, the controller touches no memory from here on.
  r_->stop_dma();
  // First everything is given up, then who waits is told: a program that is resumed may call
  // init, and its new requests take the tags again.
  io::op_id stopped[QueueDepth]{};
  std::size_t count = 0;
  for (std::uint16_t t = 0; t < depth_; ++t) {
    if (!in_use_[t])
      continue;
    in_use_[t] = false;
    slot* s = table_.lookup(owner_[t]);
    if (s == nullptr)
      continue;
    if (s->payload.mapped) {
      dma_->unmap(s->buffer, s->payload.k == kind::read ? machine::dma_read_direction(s->buffer)
                                                        : machine::dma_direction::to_device);
      s->payload.mapped = false;
    }
    stopped[count++] = owner_[t];
  }
  free_count_ = 0;
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
  r_ = nullptr;
  if constexpr (Watch::watches)
    watch_.release_memory();
  for (std::size_t i = 0; i < count; ++i)
    if (auto h = table_.complete(stopped[i], err(e)))
      h.resume();
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
std::unexpected<init_error> device<R, Dma, QueueDepth, Watch>::fail(init_error e) noexcept {
  if constexpr (Watch::watches)
    clear_enable(); // what the next start waits for
  else
    disable();
  r_->stop_dma();
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
  r_ = nullptr;
  return std::unexpected(e);
}

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth, class Watch>
bool device<R, Dma, QueueDepth, Watch>::write_back() noexcept {
  const std::uint32_t csts = r_->read32(reg::csts);
  if (csts == ~0u || !(csts & csts_bits::ready) || mem_.empty())
    return false;
  // A normal shutdown: the controller writes back its cache (Base 3.6.1), bounded.
  const std::uint32_t cc = r_->read32(reg::cc);
  r_->write32(reg::cc, (cc & ~cc_bits::shn_mask) | cc_bits::shn_normal);
  for (std::uint32_t i = 0; i < cfg_.shutdown_polls; ++i) {
    const std::uint32_t s = r_->read32(reg::csts);
    if (s == ~0u)
      return false;
    if ((s & csts_bits::shst_mask) == csts_bits::shst_complete)
      return true;
  }
  return false;
}

template <pci::config_access C>
template <class Map>
  requires machine::mmio_mapper<std::remove_cvref_t<Map>>
bool pci_registers<C>::probe(pci::device<C>& dev, const pci::host_bridge& bridge,
                             Map&& map) noexcept {
  VTR_ASSERT(!dma_on_);
  dev_.reset();
  base_ = nullptr;
  len_ = 0;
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

} // namespace vtr::nvme
