// One question to the firmware that a running program asks again and again, such as the
// temperature, without holding the core while it is answered. For whoever has the mailbox and its
// interrupt, as raspberry-pi's computer does:
//
//   bcm2835::question<memory> heat(bcm2835::tag::temperature, 0, 2, 0xc0000000);
//   heat.ask(now);
//   heat.send(mailbox, now);                      // now, and in each round until it is sent
//   while (const auto message = mailbox.take())   // after the mailbox's interrupt
//     if (*message == heat.message())
//       heat.look(now);
//   heat.expire(now);                             // no answer within mailbox_wait
//   if (!heat.asked())
//     use(heat.answer());                         // the answer's words, or why there are none
//
// Its buffer never carries another question. So a firmware that was silent leaves nothing behind
// that has to be cleared up: the same request is sent again with the next ask(), and whichever
// copy is answered, late or not, the answer is one to this question. No restart and no other
// state is needed.
//
// While a copy may still be with the VideoCore the request is not written again, because its answer
// could land in the middle of the new one. After an answer to a request that was sent more than
// once, the next one therefore waits until mailbox_wait has passed since then: it comes up to a
// second later, once after each silence. That is a time and no count, since the message of a copy
// can be lost: a firmware that holds an older copy for longer than that after it answered another
// finds it written over, or half written, and may answer with an error. An answer is whatever the
// firmware put in the place of the request's code, an error too: such a buffer is never sent again
// as it is.
//
// The firmware answers in order. An answer that somebody else's blocking call dropped
// (mailbox::take) is in the buffer when that call returns: look() finds it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/mailbox.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

// The question (above). `Memory` is firmware's: it cleans and invalidates, and says where a
// pointer is. The VideoCore writes into the object, which so lives as long as the program.
template <class Memory>
class question {
public:
  static constexpr std::size_t most_words = 2;
  using words = std::array<std::uint32_t, most_words>;

  // Tag `id` with `value` as its one request word, and an answer of `answer_words`, at most
  // most_words. `bus_offset` as firmware's.
  question(std::uint32_t id, std::uint32_t value, std::size_t answer_words,
           std::uint64_t bus_offset) noexcept
      : bus_offset_(bus_offset), id_(id), value_(value), count_(answer_words) {
    VTR_ASSERT(answer_words <= most_words);
  }
  question(const question&) = delete;
  question& operator=(const question&) = delete;

  // Begins to ask. While it is asked already, whoever asks gets the same answer.
  void ask(time::instant now) noexcept {
    if (asked_)
      return;
    (void)look(now); // the message of an answer to the last one may be lost
    asked_ = true;
    sent_ = false;
    begins_ = !request_ && again_ && now < quiet_ ? quiet_ : now;
  }
  [[nodiscard]] bool asked() const noexcept { return asked_; }

  // Sends it, unless it is sent or has to wait. False while it is still to be sent.
  bool send(auto& mailbox, time::instant now) noexcept {
    if (!asked_ || sent_)
      return true;
    if (now < begins_)
      return false;
    if (!request_)
      write();
    if (!mailbox.post(message()))
      return false;
    again_ = again_ || posted_;
    sent_ = posted_ = true;
    return true;
  }

  // The message that the firmware sends back with the answer.
  [[nodiscard]] std::uint32_t message() const noexcept {
    return static_cast<std::uint32_t>(Memory::phys_of(buffer_.data()).value + bus_offset_) |
           property_channel;
  }

  // Reads the buffer, after message() came back or another call dropped messages. True when that
  // ends the question. An answer that comes when nobody asks any more is read too: then the buffer
  // is this object's again.
  bool look(time::instant now) noexcept {
    if (!posted_ || unanswered())
      return false;
    const auto found = property_buffer::find_in(buffer_, id_, count_);
    request_ = posted_ = false;
    quiet_ = now + mailbox_wait;
    if (!asked_)
      return false;
    asked_ = false;
    if (!found) {
      answer_ = std::unexpected(firmware_error::of(found.error()));
    } else {
      words copy{};
      for (std::size_t i = 0; i < count_; ++i)
        copy[i] = (*found)[i];
      answer_ = copy;
    }
    return true;
  }

  // Ends the question when it was not answered in time. True when that ends it. An answer whose
  // message was lost is found here.
  bool expire(time::instant now) noexcept {
    if (!asked_ || now < end())
      return false;
    if (look(now))
      return true;
    asked_ = false;
    answer_ =
        std::unexpected(firmware_error::of(sent_ ? mailbox_error::no_answer : mailbox_error::busy));
    return true;
  }
  // While it is asked: when expire() ends it, and when send() has something to do.
  [[nodiscard]] time::instant end() const noexcept { return begins_ + mailbox_wait; }
  [[nodiscard]] time::instant begins() const noexcept { return begins_; }
  [[nodiscard]] bool sent() const noexcept { return sent_; }

  // The firmware may still write into the buffer, at any time and long after expire() too: the
  // object has to stay. False from mailbox_wait after an answer on, although an older copy that is
  // held for longer would not be seen (above).
  [[nodiscard]] bool out(time::instant now) noexcept {
    return unanswered() || (again_ && !posted_ && now < quiet_);
  }

  // How the last one ended.
  [[nodiscard]] const std::expected<words, firmware_error>& answer() const noexcept {
    return answer_;
  }

private:
  // Reads the buffer. Any code but the request's own is an answer.
  bool unanswered() noexcept {
    if (!posted_)
      return false;
    Memory::invalidate(std::as_writable_bytes(std::span(buffer_)));
    return buffer_[1] == property_buffer::request;
  }
  void write() noexcept {
    property_buffer request(buffer_);
    (void)request.add(id_, std::span<const std::uint32_t>(&value_, 1), count_); // it fits
    Memory::clean(std::as_writable_bytes(std::span(buffer_)));
    request_ = true;
    again_ = false;
  }

  alignas(machine::dma_line_bytes) std::array<std::uint32_t, 16> buffer_{};
  std::uint64_t bus_offset_;
  std::uint32_t id_, value_;
  std::size_t count_;
  time::instant begins_{}, quiet_{};
  std::expected<words, firmware_error> answer_ =
      std::unexpected(firmware_error::of(mailbox_error::no_answer));
  bool asked_ = false;
  bool sent_ = false;    // since ask()
  bool request_ = false; // the buffer holds a request that was not answered
  bool posted_ = false;  // the request in the buffer was sent at least once
  bool again_ = false;   // and more than once: another copy may still be answered
};

} // namespace vtr::bcm2835
