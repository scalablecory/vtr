// HTTP/1.1 as a worker speaks it: requests one after another on a connection, as many at once as
// the pipeline is long, and the answers in the same order.
//
// This class, http2 and http3 are a worker's ways to speak, its `Wire`. A wire is one
// connection's: begin() makes it ready for a new one. It writes requests and reads answers, and
// keeps nothing of when they were due. What it notes of a request on its way (`mark`) lies with
// the worker, which gives it `asked`:
//   asked.count()            requests that are sent and not ended
//   asked.mark_of(i)         the mark of one of them, the oldest first
//   asked.ended(i, verdict, status)  the answer to one is whole; those behind it move up
//   asked.cut_off(i, code)   one gets no whole answer, and its connection goes on; `code` is the
//                            name of the server's reason, empty when it gave none
//   asked.malformed(i)       what came to one breaks the rules; its connection may end by that
//   asked.refused(i)         the server has not begun with one, and will not: it goes out again
//   asked.call_of(i)         which request of a scenario it is; for HTTP/1.1 alone, since the
//   others
//                            note it in the mark
//
// A wire that has a clock of its own, as QUIC does, has two members more, which http3 describes:
// wakes_at(), when fill() is to be called though nothing came; and begin() takes the connection
// below. Its `room` is what one read may bring, where a read brings a datagram.
//
// The requests of a scenario (scenario.hpp) differ, so their bytes are made for each. One that
// acts, as an order does, has the connection for itself: nothing is sent before its answer has
// come, and it is not sent while another one waits for an answer (RFC 9112 9.3.2).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

#include "answers.hpp"
#include "target.hpp"

namespace load {

// What a wire has to write: control bytes of its own, and so many requests.
struct outgoing {
  std::span<std::byte> bytes; // not const for a lease's sake: nobody writes into them
  std::size_t requests = 0;
};

// What becomes of a request whose connection ended before its answer did.
enum class fate : std::uint8_t {
  lost,        // its answer had begun, or this server answers nothing
  announced,   // it goes out again: the server had said that the connection ends
  thrown_back, // it goes out again: the connection had ended with an error, whoever ended it
  dropped,     // it goes out again: the server had said nothing
};

// One connection's HTTP/1.1.
class http1 {
public:
  static constexpr protocol speaks = protocol::http1;
  // More at once than anybody asks for: a server says no limit.
  static constexpr std::size_t no_limit = std::numeric_limits<std::size_t>::max();

  // What all connections of a thread share. `page` and `right` outlive it, and `kept`, to which
  // every answer's content is added when it is given.
  class common {
  public:
    common(const target& page, const right_answer& right, std::size_t at_once,
           std::string* kept = nullptr)
        : right_(&right), kept_(kept), page_(&page) {
      const std::string one = page.request();
      size_ = one.size();
      if (right.of != nullptr)
        return;
      const std::size_t copies = std::clamp<std::size_t>(write_most / size_, 1, at_once);
      for (std::size_t i = 0; i < copies; ++i)
        batch_ += one;
    }

  private:
    friend class http1;
    static constexpr std::size_t write_most = 16 * 1024; // bytes of requests in one write
    const right_answer* right_;
    std::string* kept_;
    const target* page_;
    std::string batch_;  // the request, as often as goes into one write; nobody changes it
    std::size_t size_;   // of one
    request_text words_; // of a scenario's request, while it is written
    std::string value_;  // the same
  };
  // Nothing: the order says which answer is whose.
  struct mark {};

  // `of` outlives it.
  explicit http1(common& of) noexcept : of_(&of), reader_(*of.right_, of.kept_) {}

  // A new connection.
  void begin() noexcept {
    reader_ = answer_reader(*of_->right_, of_->kept_);
    odd_ = acting_ = held_back_ = false;
    on_way_ = 0;
  }

  // The next bytes to write, with at most `unsent` requests. They stay until the next call.
  // `call_of(i)` is the i-th request of those that wait, in a scenario.
  template <class MarkOf, class CallOf = no_calls>
  outgoing fill(std::size_t unsent, MarkOf&&, CallOf&& call_of = {}) {
    if (reader_.broken()) // it is about to end
      return {};
    if (of_->right_->of != nullptr)
      return write_calls(unsent, call_of);
    const std::size_t count = std::min(unsent, of_->batch_.size() / of_->size_);
    return {std::as_writable_bytes(std::span(of_->batch_)).first(count * of_->size_), count};
  }

  // Takes bytes that have come, those first that an earlier call left. Returns how many it used
  // up. It changes them.
  template <class Asked>
  std::size_t feed(std::span<std::byte> bytes, bool /*full*/, Asked& asked) {
    expect_next(asked);
    const std::size_t used =
        reader_.feed({reinterpret_cast<char*>(bytes.data()), bytes.size()}, [&](verdict what) {
          if (asked.count() == 0) // an answer that nobody asked for
            odd_ = true;
          else
            end_first(asked, what);
          expect_next(asked);
        });
    if (reader_.broken() && asked.count() != 0)
      asked.malformed(0);
    return used;
  }
  // The connection is of no more use.
  [[nodiscard]] bool over() const noexcept {
    return reader_.broken() || odd_ || (reader_.said_close() && !reader_.in_content());
  }
  // Whether it takes a new request. Here it does until it is over: the answer that says that the
  // connection ends is its last one.
  [[nodiscard]] static constexpr bool takes_more() noexcept { return true; }
  // Whether the server has said that it will not do a request that is sent.
  [[nodiscard]] static constexpr bool gave_back(const mark&) noexcept { return false; }
  // The name of the error with which the server ends the connection; empty: it has said none.
  [[nodiscard]] static constexpr std::string_view ended_with() noexcept { return {}; }
  // The rule that the server broke, for which this side ends the connection; empty: none.
  [[nodiscard]] std::string_view broke() const noexcept {
    if (reader_.broken())
      return "an answer that is no HTTP/1.1, or a head over 16 KB";
    return odd_ ? "an answer to no request" : "";
  }
  // The server ended the connection.
  template <class Asked>
  void closed(Asked& asked) {
    verdict last{};
    if (!reader_.ended_by_close(last))
      return;
    if (asked.count() == 0)
      odd_ = true;
    else
      end_first(asked, last);
  }

  // Something has to be written before it reads on; something is to be written, if no request is.
  [[nodiscard]] static constexpr bool holds() noexcept { return false; }
  [[nodiscard]] static constexpr bool owes() noexcept { return false; }
  // The last fill() left requests that wait for something the server has to do first: here, for an
  // answer before one that acts, or behind it.
  [[nodiscard]] bool waits_for_server() const noexcept { return held_back_; }
  // Requests that the server takes at once on a connection, as far as it has said.
  [[nodiscard]] static constexpr std::size_t most_at_once() noexcept { return no_limit; }

  // After the end, for the request that was number `place` of those on their way: `left` is
  // whether bytes came that feed() did not use up, `any` whether an answer came at all.
  [[nodiscard]] fate fate_of(std::size_t place, const mark&, bool left, bool any) const noexcept {
    if (reader_.broken()) // by one before it, which has ended with that
      return any ? fate::thrown_back : fate::lost;
    if (place == 0 && (left || !any || odd_ || reader_.in_content()))
      return fate::lost;
    return reader_.said_close() ? fate::announced : fate::dropped;
  }

private:
  template <class CallOf>
  outgoing write_calls(std::size_t unsent, CallOf&& call_of) {
    const scenario& all = *of_->right_->of;
    text_.clear();
    held_back_ = false;
    std::size_t count = 0;
    for (; count < unsent && text_.size() < common::write_most; ++count) {
      const call one = call_of(count);
      const bool acts = all.acts(one);
      if (acting_ || (acts && on_way_ != 0)) {
        held_back_ = true;
        break;
      }
      write(one);
      ++on_way_;
      acting_ = acts;
    }
    return {std::as_writable_bytes(std::span(text_)), count};
  }
  void write(const call& one) {
    request_text& words = of_->words_;
    of_->right_->of->write(one, words);
    const auto field = [this](std::string_view name, std::string_view value) {
      text_ += name;
      text_ += ": ";
      text_ += value;
      text_ += "\r\n";
    };
    text_ += words.method;
    text_ += ' ';
    text_ += words.path;
    text_ += " HTTP/1.1\r\n";
    field("Host", of_->page_->authority);
    for (const header& each : of_->page_->headers)
      field(each.name, each.value);
    fields_of(words, of_->value_, field);
    text_ += "\r\n";
    text_ += words.body;
  }
  // The answer that comes next is to the oldest request.
  template <class Asked>
  void expect_next(Asked& asked) noexcept {
    if (of_->right_->of != nullptr && asked.count() != 0)
      reader_.expects(asked.call_of(0));
  }
  template <class Asked>
  void end_first(Asked& asked, verdict what) {
    if (on_way_ != 0)
      --on_way_;
    acting_ = false; // what acts was the only one
    asked.ended(0, what, reader_.status());
  }

  common* of_;
  answer_reader reader_;
  bool odd_ = false; // an answer came that nobody asked for
  // Of a scenario alone:
  std::string text_;       // what is written now
  std::size_t on_way_ = 0; // requests without an answer
  bool acting_ = false;    // the one on its way acts
  bool held_back_ = false; // as waits_for_server() says
};

} // namespace load
