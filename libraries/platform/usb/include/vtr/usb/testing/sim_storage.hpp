// A simulated USB stick for the class-driver and controller tests (hosted: it allocates), written
// from the Bulk-Only Transport 1.0 and the SCSI commands' standards: one interface (class 08h,
// subclass 06h, protocol 50h), bulk IN endpoint 1 and bulk OUT endpoint 2, and a disk with a write
// cache behind them.
//
// It is strict where a real device is: a command block that is not valid (6.2), or a packet its
// phase does not expect, halts both endpoints until the class's reset, and CLEAR_FEATURE alone
// does not end that (6.6.1). After a status it cannot mean (the `status_fault`s) and after a
// phase error it is in that state too, so a host that skips the reset recovery is seen.
//
// Switches cover a data stage that stalls, a status that is wrong, short, late or stalled,
// failed commands with their sense, unit attentions, a medium that is absent, not ready,
// protected or changed, commands the device does not have, and a device that stops answering.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::usb::testing {

// The stick's shape.
struct storage_options {
  usb::speed speed = usb::speed::high;
  std::uint16_t bulk_packet = 512; // 8 to 64 at full speed, 1024 at super speed
  std::uint32_t block_size = 512;
  std::uint64_t blocks = 4096;
  std::uint8_t units = 1;
  std::uint8_t device_type = 0; // of INQUIRY
  bool removable = true;        // the same: it says that its medium can be taken out
};

// What is wrong with a command's status.
enum class status_fault : std::uint8_t {
  none,
  signature,    // not 'USBS'
  stale_tag,    // the tag of the command before
  truncated,    // 12 bytes
  too_long,     // 14 bytes
  phase_error,  // status 2
  reserved,     // status 3
  residue,      // more than was asked for
  stall_once,   // the endpoint halts first; the status follows
  stall_always, // and again after each clear
  empty_first,  // a packet without data before it
  never,        // NAK
};

// The stick as the bus sees it. The disk's blocks are zero until written; `disk` holds those
// that are, `cache` those written and not yet synchronized.
class storage_model : public standard_function {
public:
  explicit storage_model(storage_options shape = {}) : o_(shape) {
    speed = o_.speed;
    const bool super = speed == usb::speed::super;
    max_packet0 = super ? 512 : 64;
    put(device_descriptor, {18, descriptor::device, 0x00, super ? 0x03u : 0x02u, 0, 0, 0,
                            super ? 9u : 64u, 0xf4, 0x46, 0x01, 0x00, 0, 0, 0, 0, 0, 1});
    bytes c;
    put(c, {9, descriptor::configuration, 0, 0, 1, 1, 0, 0x80, 50});
    put(c, {9, descriptor::interface, 0, 0, 2, msc::class_storage, msc::subclass_scsi,
            msc::protocol_bulk, 0});
    for (const unsigned ep : {0x81u, 0x02u}) {
      put(c, {7, descriptor::endpoint, ep, 2});
      put16(c, o_.bulk_packet);
      put(c, {0});
      if (super)
        put(c, {6, 0x30, 0, 0, 0, 0}); // the endpoint companion
    }
    c[2] = static_cast<std::byte>(c.size());
    configurations = {c};
  }

  storage_options o_;
  std::map<std::uint64_t, bytes> disk, cache;

  // The medium.
  bool medium = true, write_protected = false;
  unsigned becoming_ready = 0;           // TEST UNIT READYs that fail with 2/04/01 first
  std::deque<scsi::sense> attentions;    // reported one a command, before it is carried out
  std::deque<scsi::sense> failures;      // each fails the next READ, WRITE or SYNCHRONIZE
  std::set<std::uint8_t> not_supported;  // operation codes answered with 5/20
  std::vector<std::byte> inquiry_answer; // in place of the model's own, when not empty
  std::vector<std::byte> capacity_answer, capacity_16_answer;

  // The transport.
  bool descriptor_sense = false; // sense data in descriptor format
  bool stall_failures = true;    // a failed command halts its data endpoint, else ends it short
  bool refuse_max_unit = false;  // GET MAX LUN stalls
  bool refuse_reset = false;     // the class's reset stalls
  bool dead = false;             // NAK on both endpoints: it stopped answering
  unsigned short_data = 0;       // the next N data stages move half, with the residue saying so
  unsigned silent_short = 0;     // the same, the residue 0
  unsigned padded = 0;           // the next N move all, the residue saying only half counts
  std::deque<status_fault> status_faults; // of the next commands' statuses
  bool ended_by_stall = false;            // after `short_data` the endpoint halts, though it passed

  // What the host did.
  std::vector<std::uint8_t> commands; // operation codes
  // The recovery steps: request_reset, and the endpoint addresses whose halt was cleared.
  std::vector<std::uint8_t> recovery;
  unsigned invalid = 0;     // command blocks and packets out of turn
  std::uint64_t synced = 0; // SYNCHRONIZE CACHEs carried out

  // The power fails and comes back: writes not synchronized are lost.
  void lose_unflushed() { cache.clear(); }
  bytes& block(std::uint64_t lba) {
    auto [it, fresh] = disk.try_emplace(lba);
    if (fresh)
      it->second.assign(o_.block_size, std::byte{0});
    return it->second;
  }

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override {
    data.clear();
    if (configuration != 1 || ep != 1 || halted_in_)
      return reply::stall;
    if (dead)
      return reply::nak;
    if (phase_ == phase::data_in)
      return send_data(max, data);
    if (phase_ == phase::status)
      return send_status(data);
    return phase_ == phase::command ? reply::nak : wedge();
  }

  reply out(std::uint8_t ep, std::span<const std::byte> packet) override {
    if (configuration != 1 || ep != 2 || halted_out_)
      return reply::stall;
    if (dead)
      return reply::nak;
    if (phase_ == phase::command)
      return take_command(packet);
    if (phase_ != phase::data_out)
      return wedge();
    received_.insert(received_.end(), packet.begin(), packet.end());
    if (received_.size() >= expected_)
      finish_write();
    return reply::ack;
  }

  void bus_reset() override {
    standard_function::bus_reset();
    restart();
    halted_in_ = halted_out_ = false;
  }

protected:
  void on_configured() override {
    restart();
    halted_in_ = halted_out_ = false;
  }
  void on_clear_halt(std::uint8_t ep) override {
    recovery.push_back(ep);
    if (wedged_)
      return;
    (ep == 0x81 ? halted_in_ : halted_out_) = false;
  }
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes& in) override {
    if (s.index != 0 || s.value != 0)
      return reply::stall;
    if (s.request_type == (request_type::class_ | request_type::to_interface) &&
        s.request == msc::request_reset && s.length == 0 && !refuse_reset) {
      recovery.push_back(msc::request_reset);
      restart();
      return reply::ack;
    }
    if (s.in() && s.request == msc::request_max_unit && s.length == 1 && !refuse_max_unit) {
      in.push_back(static_cast<std::byte>(o_.units - 1));
      return reply::ack;
    }
    return reply::stall;
  }

private:
  enum class phase : std::uint8_t { command, data_in, data_out, status };

  void restart() {
    phase_ = phase::command;
    wedged_ = false;
    received_.clear();
    answer_.clear();
    wrapper_.clear();
    status_left_.clear();
  }
  // Only the class's reset ends this (6.6.1).
  void break_down() { wedged_ = halted_in_ = halted_out_ = true; }
  reply wedge() {
    ++invalid;
    break_down();
    return reply::stall;
  }

  // A packet of a command block; packets of 8 or 16 bytes carry it in several.
  reply take_command(std::span<const std::byte> part) {
    wrapper_.insert(wrapper_.end(), part.begin(), part.end());
    if (wrapper_.size() < msc::command_bytes && part.size() == o_.bulk_packet)
      return reply::ack;
    const bytes packet = std::exchange(wrapper_, {});
    if (packet.size() != msc::command_bytes || load_le32(packet.data()) != msc::command_signature ||
        packet[13] != std::byte{0})
      return wedge();
    const auto length = std::to_integer<std::uint8_t>(packet[14]);
    if (length != 6 && length != 10 && length != 16)
      return wedge();
    previous_tag_ = tag_;
    tag_ = load_le32(packet.data() + 4);
    asked_ = load_le32(packet.data() + 8);
    to_host_ = (packet[12] & std::byte{0x80}) != std::byte{0};
    std::memcpy(block_, packet.data() + 15, sizeof block_);
    commands.push_back(op());
    residue_ = 0;
    status_ = 0;
    received_.clear();
    answer_.clear();
    sent_ = 0;
    phase_ = phase::status;
    execute();
    return reply::ack;
  }

  std::uint8_t op() const { return std::to_integer<std::uint8_t>(block_[0]); }
  std::uint64_t field(std::size_t at, std::size_t n) const {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < n; ++i)
      v = (v << 8) | std::to_integer<std::uint8_t>(block_[at + i]);
    return v;
  }
  static void put_be(bytes& b, std::uint64_t v, std::size_t n) {
    for (std::size_t i = n; i-- > 0;)
      b.push_back(static_cast<std::byte>(v >> (8 * i)));
  }

  void fail(scsi::sense s) {
    sense_ = s;
    status_ = 1;
    residue_ = asked_;
    if (asked_ == 0)
      return;
    if (stall_failures)
      (to_host_ ? halted_in_ : halted_out_) = true;
    else if (to_host_)
      phase_ = phase::data_in; // an empty packet
    else {
      phase_ = phase::data_out; // taken, and dropped
      expected_ = asked_;
    }
  }
  void answer(bytes data) {
    answer_ = std::move(data);
    if (answer_.size() > asked_)
      answer_.resize(asked_);
    residue_ = asked_ - static_cast<std::uint32_t>(answer_.size());
    if (asked_ != 0)
      phase_ = phase::data_in;
  }

  // The command taken: its data stage and status, or its failure.
  void execute();
  // The READ or WRITE it is.
  void execute_transfer(std::uint8_t code);

  void finish_write() {
    phase_ = phase::status;
    if (status_ != 0)
      return;
    for (std::size_t at = 0; at + o_.block_size <= received_.size(); at += o_.block_size)
      cache[lba_ + at / o_.block_size].assign(received_.begin() + static_cast<std::ptrdiff_t>(at),
                                              received_.begin() +
                                                  static_cast<std::ptrdiff_t>(at + o_.block_size));
    if (expected_ < asked_)
      halted_out_ = true; // it takes no more
  }

  reply send_data(std::size_t max, bytes& data) {
    const std::size_t n = std::min({max, std::size_t{o_.bulk_packet}, answer_.size() - sent_});
    data.assign(answer_.begin() + static_cast<std::ptrdiff_t>(sent_),
                answer_.begin() + static_cast<std::ptrdiff_t>(sent_ + n));
    sent_ += n;
    if (sent_ < answer_.size())
      return reply::ack;
    if (sent_ == asked_ || n < o_.bulk_packet) { // all of it, or ended by a short packet
      phase_ = phase::status;
    } else if (ended_by_stall) { // less, in whole packets: ended by a STALL, or an empty packet
      phase_ = phase::status;
      halted_in_ = true;
    }
    return reply::ack;
  }

  // The next packet of the status; the command is over with its last.
  reply send_status(bytes& data) {
    if (status_left_.empty())
      if (const reply r = make_status(status_left_); r != reply::ack || status_left_.empty())
        return r;
    const std::size_t n = std::min(status_left_.size(), std::size_t{o_.bulk_packet});
    data.assign(status_left_.begin(), status_left_.begin() + static_cast<std::ptrdiff_t>(n));
    status_left_.erase(status_left_.begin(), status_left_.begin() + static_cast<std::ptrdiff_t>(n));
    if (!status_left_.empty())
      return reply::ack;
    phase_ = phase::command;
    if (break_after_status_)
      break_down();
    break_after_status_ = false;
    return reply::ack;
  }

  reply make_status(bytes& data) {
    const status_fault f = status_faults.empty() ? status_fault::none : status_faults.front();
    if (f == status_fault::never)
      return reply::nak;
    if (f == status_fault::stall_once || f == status_fault::stall_always) {
      if (f == status_fault::stall_once)
        status_faults.pop_front();
      halted_in_ = true;
      return reply::stall;
    }
    if (!status_faults.empty())
      status_faults.pop_front();
    if (f == status_fault::empty_first)
      return reply::ack;
    data.resize(msc::status_bytes);
    store_le32(data.data(), f == status_fault::signature ? 0x53425354 : msc::status_signature);
    store_le32(data.data() + 4, f == status_fault::stale_tag ? previous_tag_ : tag_);
    store_le32(data.data() + 8, f == status_fault::residue ? asked_ + 1 : residue_);
    const std::uint8_t status = f == status_fault::phase_error ? std::uint8_t{2}
                                : f == status_fault::reserved  ? std::uint8_t{3}
                                                               : status_;
    data[12] = std::byte{status};
    if (f == status_fault::truncated)
      data.resize(msc::status_bytes - 1);
    if (f == status_fault::too_long)
      data.push_back(std::byte{0});
    break_after_status_ |= f != status_fault::none;
    return reply::ack;
  }

  bytes inquiry_data() const {
    bytes b;
    put(b, {o_.device_type, static_cast<std::uint8_t>(o_.removable ? 0x80 : 0), 5, 2, 31, 0, 0, 0});
    for (const char c : std::string_view("VTR     simulated stick 1.0 "))
      b.push_back(static_cast<std::byte>(c));
    return b;
  }
  bytes sense_data() const {
    const unsigned key = static_cast<unsigned>(sense_.key);
    bytes b;
    if (descriptor_sense)
      put(b, {0x72u + sense_.deferred, key, sense_.code, sense_.qualifier, 0, 0, 0, 0});
    else
      put(b, {0x70u + sense_.deferred, 0, key, 0, 0, 0, 0, 10, 0, 0, 0, 0, sense_.code,
              sense_.qualifier, 0, 0, 0, 0});
    return b;
  }
  bytes capacity_data(bool wide) const {
    bytes b;
    const std::uint64_t last = o_.blocks - 1;
    put_be(b, wide ? last : std::min<std::uint64_t>(last, 0xffff'ffff), wide ? 8 : 4);
    put_be(b, o_.block_size, 4);
    if (wide)
      b.resize(scsi::capacity_16_bytes);
    return b;
  }

  phase phase_ = phase::command;
  bool halted_in_ = false, halted_out_ = false;
  bool wedged_ = false;             // CLEAR_FEATURE does not end the halts
  bool break_after_status_ = false; // the command's phase error is still to be reported
  std::uint32_t tag_ = 0, previous_tag_ = 0;
  std::uint32_t asked_ = 0, expected_ = 0, residue_ = 0; // of the command's data stage
  bool to_host_ = false;
  std::uint8_t status_ = 0;
  std::byte block_[16]{};
  std::uint64_t lba_ = 0;
  bytes answer_, received_;
  bytes wrapper_, status_left_; // what came of a command block, and is still to go of a status
  std::size_t sent_ = 0;
  scsi::sense sense_{};
};

} // namespace vtr::usb::testing

#include <vtr/usb/testing/detail/sim_storage_impl.hpp> // IWYU pragma: export
