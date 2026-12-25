// The bodies of sim_controller.hpp's functions. Their declarations and contracts are in
// `../sim_controller.hpp`, which includes this file at its end; included first, it includes
// sim_controller.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/nvme/testing/sim_controller.hpp> // IWYU pragma: keep

namespace vtr::nvme::testing {

inline std::expected<dma_addr, machine::dma_error> host_dma::map(const lease& buffer,
                                                                 direction dir) noexcept {
  if (capacity >= 0 && live >= capacity) {
    ++refused;
    return std::unexpected(machine::dma_error::exhausted);
  }
  const auto r = machine::dma_range(buffer);
  if (!held.emplace(r.data(), dir).second)
    ++mismatched;
  ++live;
  if (bounce) {
    auto& copy = copies[r.data()];
    copy.assign(r.begin(), r.end());
    if (dir == direction::from_device)
      std::ranges::fill(copy, std::byte{0xd3});
    return dma_addr{reinterpret_cast<std::uintptr_t>(copy.data())};
  }
  return dma_addr{reinterpret_cast<std::uintptr_t>(r.data())};
}

inline void host_dma::unmap(const lease& buffer, direction dir) noexcept {
  const auto it = held.find(machine::dma_range(buffer).data());
  if (it == held.end() || it->second != dir)
    ++mismatched;
  if (it != held.end())
    held.erase(it);
  if (const auto c = copies.find(machine::dma_range(buffer).data()); c != copies.end()) {
    if (dir != direction::to_device)
      std::ranges::copy(c->second, machine::dma_range(buffer).data());
    copies.erase(c);
  }
  --live;
}

inline std::expected<dma_addr, machine::dma_error>
host_dma::map_static(std::span<const std::byte> memory) noexcept {
  ++live_static;
  return dma_addr{reinterpret_cast<std::uintptr_t>(memory.data())};
}

inline std::uint32_t sim_controller::read32(std::uint32_t off) {
  ++reads;
  if (o_.absent)
    return ~0u;
  switch (off) {
  case reg::cap:
    return std::uint32_t{o_.mqes} | (1u << 16) | (2u << 24);
  case reg::cap + 4:
    return o_.dstrd | (o_.nvm ? 1u << 5 : 0) | (std::uint32_t{o_.mps_min} << 16);
  case reg::vs:
    return 0x00020000;
  case reg::cc:
    return cc_;
  case reg::csts:
    return (ready_ ? csts_bits::ready : 0) | (fatal_ ? csts_bits::fatal : 0) |
           (shutdown_done_ ? csts_bits::shst_complete : 0);
  case reg::aqa:
    return aqa_;
  default:
    return 0;
  }
}

inline void sim_controller::write32(std::uint32_t off, std::uint32_t value) {
  if (o_.absent)
    return;
  if (std::uint64_t{off} + 4 > o_.window) { // pci_registers drops it
    violations.push_back("register write past the mapped window");
    return;
  }
  if (off >= reg::doorbells) {
    doorbell(off, value);
    return;
  }
  // The admin queue registers are set only while the controller is disabled (Base 3.5.1).
  if (off >= reg::aqa && off < reg::acq + 8 && (cc_ & cc_bits::enable))
    violations.push_back("admin queue registers written while enabled");
  switch (off) {
  case reg::cc:
    set_cc(value);
    break;
  case reg::aqa:
    aqa_ = value;
    break;
  case reg::asq:
    asq_ = (asq_ & ~0xffffffffull) | value;
    break;
  case reg::asq + 4:
    asq_ = (asq_ & 0xffffffffull) | (std::uint64_t{value} << 32);
    break;
  case reg::acq:
    acq_ = (acq_ & ~0xffffffffull) | value;
    break;
  case reg::acq + 4:
    acq_ = (acq_ & 0xffffffffull) | (std::uint64_t{value} << 32);
    break;
  default:
    break;
  }
}

inline void sim_controller::release() {
  if (reverse)
    std::reverse(pending_.begin(), pending_.end());
  auto p = std::move(pending_);
  pending_.clear();
  for (const auto& c : p)
    post(1, c);
}

inline void sim_controller::inject(std::uint16_t cid, std::uint16_t sqid, std::uint16_t sqhd,
                                   std::uint16_t status, bool right_phase) {
  post(1, {cid, sqid, sqhd, status, 0}, right_phase);
}

inline void sim_controller::rewind_completion_tail() {
  queue& c = cq_[1];
  if (c.tail == 0) {
    c.tail = static_cast<std::uint16_t>(c.entries - 1);
    c.phase = !c.phase;
  } else {
    --c.tail;
  }
}

inline void sim_controller::set_cc(std::uint32_t v) {
  const bool was = cc_ & cc_bits::enable;
  cc_ = v;
  if ((v & cc_bits::shn_mask) != 0 && ready_) {
    shutdown_notified = true;
    shutdown_done_ = true;
  }
  if (!was && (v & cc_bits::enable)) {
    if (o_.never_ready)
      return;
    if (asq_ % page_size || acq_ % page_size)
      violations.push_back("admin queues not page aligned");
    sq_[0] = {true, asq_, (aqa_ & 0xfff) + 1, 0, 0, true};
    cq_[0] = {true, acq_, ((aqa_ >> 16) & 0xfff) + 1, 0, 0, true};
    ready_ = true;
    fatal_ = o_.fatal_on_enable;
    shutdown_done_ = false;
  } else if (was && !(v & cc_bits::enable)) {
    if (o_.never_disable)
      return;
    ready_ = false;
    shutdown_done_ = false;
    for (auto& q : sq_)
      q = {};
    for (auto& q : cq_)
      q = {};
    pending_.clear();
  }
}

inline std::uint32_t sim_controller::r32(std::uint64_t a) {
  std::uint32_t v;
  std::memcpy(&v, reinterpret_cast<const void*>(a), 4);
  return v;
}

inline void sim_controller::doorbell(std::uint32_t off, std::uint32_t v) {
  const std::uint32_t stride = 4u << o_.dstrd;
  const std::uint32_t i = (off - reg::doorbells) / stride;
  const std::uint16_t q = static_cast<std::uint16_t>(i / 2);
  if ((off - reg::doorbells) % stride || q > 1) {
    violations.push_back("doorbell outside the queues");
    return;
  }
  if (!ready_)
    return;
  if (i % 2 == 0) {
    queue& s = sq_[q];
    if (!s.exists || v >= s.entries) {
      violations.push_back("submission doorbell past the queue");
      return;
    }
#if defined(VTR_BARRIER_TRACE)
    if (!ordering_.ordered()) // decision 0095
      violations.push_back("submission doorbell with no dma_wmb since the last one");
#endif
    s.tail = static_cast<std::uint16_t>(v);
    if (!dma_on)
      return;
    while (s.head != s.tail) {
      std::byte cmd[64];
      std::memcpy(cmd, reinterpret_cast<const void*>(s.base + std::uint64_t{s.head} * 64), 64);
      s.head = static_cast<std::uint16_t>((s.head + 1) % s.entries);
      if (q == 0)
        admin(cmd);
      else
        io(cmd);
    }
  } else {
    queue& c = cq_[q];
    if (!c.exists || v >= c.entries) {
      violations.push_back("completion doorbell past the queue");
      return;
    }
    c.head = static_cast<std::uint16_t>(v);
  }
}

inline void sim_controller::post(std::uint16_t q, const answer& a, bool right_phase) {
  if (!dma_on) {
    ++posted_after_stop;
    return;
  }
  queue& c = cq_[q];
  if (!c.exists)
    return;
  if ((c.tail + 1) % c.entries == c.head) {
    violations.push_back("completion queue full (the driver did not advance its head)");
    return;
  }
  const bool phase = right_phase && !stale_phase ? c.phase : !c.phase;
  std::uint32_t dw[4] = {a.dw0, 0, std::uint32_t{a.sqhd} | (std::uint32_t{a.sqid} << 16),
                         std::uint32_t{a.cid} | (phase ? 1u << 16 : 0) |
                             (std::uint32_t{a.status} << 17)};
  std::memcpy(reinterpret_cast<void*>(c.base + std::uint64_t{c.tail} * 16), dw, 16);
  if (++c.tail == c.entries) {
    c.tail = 0;
    c.phase = !c.phase;
  }
}

inline std::span<const std::byte> sim_controller::controller_page() {
  if (o_.controller_page)
    return {o_.controller_page, page_size};
  std::memset(page_, 0, sizeof page_);
  page_[77] = static_cast<std::byte>(o_.mdts);
  page_[512] = static_cast<std::byte>(o_.sqes);
  page_[513] = static_cast<std::byte>(o_.cqes);
  detail::put32(page_ + 516, std::max<std::uint32_t>(o_.nsid, 1));
  page_[525] = static_cast<std::byte>(o_.vwc ? 1 : 0);
  return {page_, page_size};
}

inline std::span<const std::byte> sim_controller::namespace_page(std::uint32_t nsid) {
  if (o_.namespace_page)
    return {o_.namespace_page, page_size};
  std::memset(page_, 0, sizeof page_);
  if (nsid != o_.nsid || o_.no_active_namespaces)
    return {page_, page_size}; // inactive: zeros
  detail::put64(page_, o_.blocks);
  detail::put64(page_ + 8, o_.blocks);
  page_[25] = static_cast<std::byte>(o_.nlbaf);
  page_[26] = static_cast<std::byte>(o_.flbas_index < 0 ? 0 : o_.flbas_index);
  page_[99] = static_cast<std::byte>(o_.write_protected ? 1 : 0);
  const std::uint32_t lbads = static_cast<std::uint32_t>(std::countr_zero(o_.block_size));
  // The format in every entry of the table's 64, so an index past NLBAF still finds a
  // valid-looking one: only the NLBAF check refuses it.
  for (int i = 0; i < 64; ++i)
    detail::put32(page_ + 128 + 4 * i, o_.metadata | (lbads << 16));
  return {page_, page_size};
}

inline void sim_controller::admin(const std::byte* cmd) {
  ++admin_commands;
  const auto op = std::to_integer<std::uint8_t>(cmd[0]);
  const std::uint16_t cid = detail::le16(cmd + 2);
  const std::uint32_t nsid = detail::le32(cmd + 4);
  const std::uint64_t prp1 = detail::le64(cmd + 24);
  const std::uint32_t cdw10 = detail::le32(cmd + 40), cdw11 = detail::le32(cmd + 44);
  fatal_ = fatal_ || o_.fatal_in_admin;
  o_.absent = o_.gone_in_admin;
  if (o_.ignore_admin || o_.fatal_in_admin || o_.gone_in_admin)
    return;
  if (o_.stray_admin)
    post(0, {static_cast<std::uint16_t>(cid + 100), 0, sq_[0].head, 0, 0});
  answer a{cid, 0, sq_[0].head, 0, 0};
  if (o_.admin_fail_opcode == op) {
    a.status = 0x02; // Invalid Field in Command
    post(0, a);
    return;
  }
  switch (op) {
  case admin_op::identify: {
    if (prp1 % 4)
      violations.push_back("identify buffer not dword aligned");
    const auto c = cdw10 & 0xff;
    std::span<const std::byte> src;
    if (c == cns::controller) {
      src = controller_page();
    } else if (c == cns::namespace_) {
      src = namespace_page(nsid);
    } else if (c == cns::active_namespaces) {
      std::memset(page_, 0, sizeof page_);
      if (!o_.no_active_namespaces && o_.nsid > nsid)
        detail::put32(page_, o_.nsid);
      src = {page_, page_size};
    } else {
      a.status = 0x02;
      break;
    }
    std::memcpy(reinterpret_cast<void*>(prp1), src.data(), page_size);
    break;
  }
  case admin_op::set_features:
    if ((cdw10 & 0xff) == feature_number_of_queues) {
      features_number_of_queues = cdw11;
      a.dw0 = 0;
    }
    break;
  case admin_op::create_cq: {
    const std::uint16_t qid = static_cast<std::uint16_t>(cdw10);
    const std::uint32_t size = (cdw10 >> 16) + 1;
    if (qid != 1 || size > std::uint32_t{o_.mqes} + 1u || !(cdw11 & 1) || prp1 % page_size) {
      violations.push_back("bad Create I/O Completion Queue");
      a.status = 0x02;
      break;
    }
    if (((cc_ >> 20) & 0xf) != 4)
      violations.push_back("CC.IOCQES is not 4");
    cq_[1] = {true, prp1, size, 0, 0, true};
    break;
  }
  case admin_op::create_sq: {
    const std::uint16_t qid = static_cast<std::uint16_t>(cdw10);
    const std::uint32_t size = (cdw10 >> 16) + 1;
    if (qid != 1 || size > std::uint32_t{o_.mqes} + 1u || !(cdw11 & 1) || prp1 % page_size ||
        (cdw11 >> 16) != 1 || !cq_[1].exists) {
      violations.push_back("bad Create I/O Submission Queue");
      a.status = 0x02;
      break;
    }
    if (((cc_ >> 16) & 0xf) != 6)
      violations.push_back("CC.IOSQES is not 6");
    sq_[1] = {true, prp1, size, 0, 0, true};
    break;
  }
  default:
    a.status = 0x01; // Invalid Command Opcode
    break;
  }
  a.sqhd = sq_[0].head;
  post(0, a);
}

inline bool sim_controller::transfer(std::uint64_t prp1, std::uint64_t prp2, std::size_t at,
                                     std::size_t bytes, bool to_host) {
  if (prp1 % 4) {
    violations.push_back("PRP1 not dword aligned");
    return false;
  }
  std::size_t done = 0;
  auto move = [&](std::uint64_t addr, std::size_t n) {
    void* host = reinterpret_cast<void*>(addr);
    if (to_host)
      std::memcpy(host, media_.data() + at + done, n);
    else
      std::memcpy(media_.data() + at + done, host, n);
    done += n;
  };
  const std::size_t first = std::min<std::size_t>(bytes, page_size - prp1 % page_size);
  move(prp1, first);
  if (done == bytes)
    return true;
  const std::size_t rest = bytes - done;
  if (rest <= page_size) {
    if (prp2 % page_size) {
      violations.push_back("PRP2 not page aligned");
      return false;
    }
    move(prp2, rest);
    return true;
  }
  if (prp2 % 8) {
    violations.push_back("PRP list not qword aligned");
    return false;
  }
  const std::size_t pages = (rest + page_size - 1) / page_size;
  if (prp2 % page_size + pages * 8 > page_size) {
    violations.push_back("PRP list crosses a page");
    return false;
  }
  for (std::size_t i = 0; i < pages; ++i) {
    const std::uint64_t e = r64(prp2 + i * 8);
    if (e % page_size) {
      violations.push_back("PRP list entry not page aligned");
      return false;
    }
    move(e, std::min<std::size_t>(page_size, bytes - done));
  }
  return true;
}

inline void sim_controller::io(const std::byte* cmd) {
  const auto op = std::to_integer<std::uint8_t>(cmd[0]);
  const std::uint16_t cid = detail::le16(cmd + 2);
  const std::uint32_t nsid = detail::le32(cmd + 4);
  const std::uint64_t prp1 = detail::le64(cmd + 24), prp2 = detail::le64(cmd + 32);
  const std::uint64_t slba = detail::le64(cmd + 40);
  const std::uint32_t cdw12 = detail::le32(cmd + 48);
  const std::uint32_t nlb = (cdw12 & 0xffff) + 1;
  const bool fua = (cdw12 & write_fua) != 0;
  io_log.push_back({op, nsid, slba, op == io_op::flush ? 0 : nlb, fua, prp1, prp2});
  answer a{cid, 1, sq_[1].head, 0, 0};
  if (nsid != o_.nsid) {
    violations.push_back("I/O to another namespace");
    a.status = 0x0b; // Invalid Namespace or Format
  } else if (op == io_op::flush) {
    ++flushes;
  } else if (op == io_op::read || op == io_op::write) {
    const std::size_t bytes = std::size_t{nlb} * o_.block_size;
    if (slba >= o_.blocks || nlb > o_.blocks - slba) {
      violations.push_back("I/O past the namespace");
      a.status = 0x80;                                                        // LBA Out of Range
    } else if (o_.mdts != 0 && bytes > (std::size_t{page_size} << o_.mdts)) { // 0: no limit
      violations.push_back("I/O over MDTS");
      a.status = 0x02;
    } else if (op == io_op::write && o_.write_protected) {
      a.status = sc_write_protected;
    } else if (!stall && force_status < 0 &&
               !transfer(prp1, prp2, slba * o_.block_size, bytes, op == io_op::read)) {
      a.status = 0x13; // Invalid PRP Offset
    }
  } else {
    a.status = sc_invalid_opcode;
  }
  if (force_status >= 0)
    a.status = static_cast<std::uint16_t>(force_status);
  if (stall)
    return;
  if (hold)
    pending_.push_back(a);
  else
    post(1, a);
}

} // namespace vtr::nvme::testing
