// How the simulated stick carries out SCSI commands. Part of vtr/usb/testing/sim_storage.hpp,
// which includes it at its end; included first, it includes sim_storage.hpp, which then
// finishes this file's definitions.
#pragma once

#include <vtr/usb/testing/sim_storage.hpp> // IWYU pragma: keep

namespace vtr::usb::testing {

inline void storage_model::execute() {
  using scsi::sense_key;
  const std::uint8_t code = op();
  if (not_supported.contains(code))
    return fail({sense_key::illegal_request, 0x20, 0});
  if (code == scsi::op::inquiry)
    return answer(inquiry_answer.empty() ? inquiry_data() : inquiry_answer);
  if (code == scsi::op::request_sense) {
    answer(sense_data());
    sense_ = {};
    return;
  }
  if (!attentions.empty()) {
    const auto s = attentions.front();
    attentions.pop_front();
    return fail(s);
  }
  if (!medium)
    return fail({sense_key::not_ready, scsi::code_no_medium, 0});
  if (code == scsi::op::test_unit_ready) {
    if (becoming_ready == 0)
      return;
    --becoming_ready;
    return fail({sense_key::not_ready, scsi::code_not_ready, 1});
  }
  if (code == scsi::op::read_capacity_10)
    return answer(capacity_answer.empty() ? capacity_data(false) : capacity_answer);
  if (code == scsi::op::service_action_in_16)
    return answer(capacity_16_answer.empty() ? capacity_data(true) : capacity_16_answer);
  if (code == scsi::op::mode_sense_6)
    return answer({std::byte{3}, std::byte{0}, write_protected ? std::byte{0x80} : std::byte{0},
                   std::byte{0}});
  if (!failures.empty()) {
    const auto s = failures.front();
    failures.pop_front();
    return fail(s);
  }
  if (code == scsi::op::synchronize_cache_10) {
    for (auto& [lba, data] : cache)
      disk[lba] = data;
    cache.clear();
    ++synced;
    return;
  }
  execute_transfer(code);
}

inline void storage_model::execute_transfer(std::uint8_t code) {
  using scsi::sense_key;
  const bool wide = code == scsi::op::read_16 || code == scsi::op::write_16;
  const bool write = code == scsi::op::write_10 || code == scsi::op::write_16;
  if (!wide && !write && code != scsi::op::read_10)
    return fail({sense_key::illegal_request, 0x20, 0});
  lba_ = wide ? field(2, 8) : field(2, 4);
  const std::uint64_t count = wide ? field(10, 4) : field(7, 2);
  if (lba_ >= o_.blocks || count > o_.blocks - lba_)
    return fail({sense_key::illegal_request, 0x21, 0});
  if (count * o_.block_size != asked_ || to_host_ == write) { // cases 2, 3, 7, 8, 10, 13
    break_after_status_ = true;
    status_ = 2;
    return;
  }
  if (write && write_protected)
    return fail({sense_key::data_protect, 0x27, 0});
  const bool half = short_data != 0 || silent_short != 0;
  const std::uint32_t moves = half ? asked_ / 2 : asked_;
  if (write) {
    expected_ = moves;
    phase_ = phase::data_out;
  } else {
    bytes data;
    for (std::uint64_t i = 0; i < count; ++i) {
      const auto cached = cache.find(lba_ + i);
      const auto stored = disk.find(lba_ + i);
      if (cached != cache.end())
        data.insert(data.end(), cached->second.begin(), cached->second.end());
      else if (stored != disk.end())
        data.insert(data.end(), stored->second.begin(), stored->second.end());
      else
        data.resize(data.size() + o_.block_size);
    }
    data.resize(moves);
    answer(std::move(data));
  }
  residue_ = short_data != 0 ? asked_ - moves : padded != 0 ? asked_ / 2 : 0;
  padded -= padded != 0;
  short_data -= short_data != 0;
  silent_short -= silent_short != 0;
}

} // namespace vtr::usb::testing
