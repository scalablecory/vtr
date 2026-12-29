// HTTP/2 (RFC 9113) as a worker speaks it: each request is a stream, and the answers come in
// whatever order the server has them. http1.hpp says what a worker asks of such a class.
//
// The server never waits for this side's permission to send: the windows are as large as they can
// be, and what comes is judged at once and kept nowhere. The page's own header fields go into the
// compression table (RFC 7541), so from the second request on each is a byte or two, as those of a
// browser are. The authority and the path are spelled out each time, and so is what differs from
// one request of a scenario to the next (scenario.hpp), its token above all: ten thousand of them
// would only push each other out of the table. Of a body the server may let no more than a part go
// at first; then nothing else is asked for before the rest has gone.
//
// A connection holds for each request that it may have about 120 bytes, a place for the head of
// one answer (16 KiB, of which the system gives what is used), and the server's compression table,
// at most 4 KiB as far as the server fills it.
//
// The numbers of the streams end after 2^30 requests (RFC 9113 5.1.1). A connection that has had
// them answers what it has, and is over: the worker makes a new one.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/http/parser.hpp>
#include <vtr/http2/connection.hpp>

#include "answers.hpp"
#include "http1.hpp"
#include "target.hpp"

namespace load {

// One connection's HTTP/2, for `MostRequests` at most: see http2 below.
template <std::uint32_t MostRequests>
class basic_http2 {
public:
  static constexpr protocol speaks = protocol::http2;

  // What all connections of a thread share. `page` and `right` outlive it, and `kept`, to which
  // every answer's content is added when it is given.
  class common {
  public:
    common(const target& page, const right_answer& right, std::size_t at_once,
           std::string* kept = nullptr)
        : right_(&right), kept_(kept), at_once_(at_once),
          pseudo_{{{":method", "GET"},
                   {":scheme", page.secure ? "https" : "http"},
                   {":authority", page.authority},
                   {":path", page.path}}},
          decoded_(settings().max_header_list_size), decoded_fields_(most_fields) {
      for (const header& each : page.headers) {
        fields_.push_back({each.name, each.value});
        table_ += each.name.size() + each.value.size() + entry_overhead;
      }
      table_ = std::min<std::size_t>(table_, 4096); // what a server takes before it says more
    }
    common(const common&) = delete;
    common& operator=(const common&) = delete;

  private:
    friend class basic_http2;
    static constexpr std::size_t most_fields = 128;
    static constexpr std::size_t entry_overhead = 32; // RFC 7541 4.1

    [[nodiscard]] static const vtr::http2::config& settings() noexcept {
      static constexpr vtr::http2::config ours{.side = vtr::http2::role::client,
                                               .initial_window_size = vtr::http2::max_window,
                                               .max_header_list_size = answer_reader::head_room,
                                               .connection_window = vtr::http2::max_window};
      static_assert(ours.valid());
      return ours;
    }
    [[nodiscard]] vtr::http2::header_list asks() const noexcept {
      return {.pseudo = pseudo_, .prepared = differs_, .fields = fields_};
    }
    // Makes asks() this request's, whose body is in words_ then.
    void take(const call& one) {
      right_->of->write(one, words_);
      pseudo_[0].value = words_.method;
      pseudo_[3].value = words_.path;
      differs_.clear();
      fields_of(words_, value_, [this](std::string_view name, std::string_view value) {
        using encoder = vtr::http2::hpack::encoder;
        const std::size_t at = differs_.size();
        differs_.resize(at + encoder::max_field_size(name, value));
        differs_.resize(at + encoder().encode(differs_.data() + at, name, value,
                                              vtr::http2::hpack::indexing::without));
      });
    }
    // The most that a request can take in a write, with its frames.
    [[nodiscard]] std::size_t most_of_one(const vtr::http2::connection& on) const noexcept {
      return on.headers_bound(asks()) +
             (right_->of != nullptr ? scenario::most_text + 200 : 0); // and a length and a type
    }

    const right_answer* right_;
    std::string* kept_;
    std::size_t at_once_;
    std::array<vtr::http::field, 4> pseudo_;
    std::vector<vtr::http::field> fields_;
    // Of a scenario's request, while it is written: its words, and those fields that differ from
    // the other requests', as they go out.
    request_text words_;
    std::string value_;
    std::vector<std::byte> differs_;
    std::size_t table_ = 0; // bytes of a table that holds fields_
    vtr::http2::stats counts_;
    // The fields of the answer's head that has just come. They are done with before anybody else
    // reads one.
    std::vector<char> decoded_;
    std::vector<vtr::http::field> decoded_fields_;
  };
  // Of a request that is sent.
  struct mark {
    std::uint32_t stream = 0;
    bool begun = false;   // its answer's head has come
    bool refused = false; // the server has said that it will not do it, nor any later one
    answer_check check{};
  };

  // `of` outlives it.
  explicit basic_http2(common& of)
      : of_(&of), streams_(of.at_once_), resets_(of.at_once_ + vtr::http2::resets_owed_bound),
        table_(of.table_), table_slots_(of.table_ / common::entry_overhead),
        block_(std::make_unique_for_overwrite<std::byte[]>(answer_reader::head_room)) {}

  // A new connection.
  void begin() {
    connection_.emplace(common::settings(),
                        vtr::http2::storage_view{
                            .streams = streams_,
                            .encoder_table = table_,
                            .encoder_slots = table_slots_,
                            .block = std::span(block_.get(), answer_reader::head_room),
                            .decoded = of_->decoded_,
                            .fields = of_->decoded_fields_,
                            .resets = resets_,
                        },
                        of_->counts_);
    // Room for the first write: the preface, the settings and a request.
    out_.resize(std::max<std::size_t>(1024, of_->most_of_one(*connection_) + 256));
    held_ = false;
    rest_.clear();
    error_ = {};
    broke_ = {};
    begun_ = 0;
  }

  // As http1::fill. `mark_of(i)` is the mark of the i-th request that goes out now.
  template <class MarkOf, class CallOf = no_calls>
  outgoing fill(std::size_t unsent, MarkOf&& mark_of, CallOf&& call_of = {}) {
    const std::span<std::byte> room(out_);
    forget_rest();
    std::size_t used = connection_->write_control(room);
    held_ = false;
    used += send_rest(room.subspan(used));
    std::size_t count = 0;
    for (; count < unsent && begun_ != MostRequests && rest_.empty(); ++count, ++begun_) {
      const bool differ = of_->right_->of != nullptr;
      const call one = call_of(count);
      if (differ) {
        of_->take(one);
        if (room.size() - used < of_->most_of_one(*connection_))
          break;
      }
      const std::string_view body = differ ? std::string_view(of_->words_.body) : "";
      std::uint32_t stream = 0;
      const auto wrote =
          connection_->write_request(of_->asks(), body.empty(), room.subspan(used), stream);
      if (!wrote) // no room, or the server takes no more at once: the next write, or a later one
        break;
      used += *wrote;
      mark& its = mark_of(count) = {.stream = stream};
      its.check.expects(one);
      if (!body.empty()) {
        rest_ = body;
        rest_of_ = stream;
        used += send_rest(room.subspan(used));
      }
    }
    return {room.first(used), count};
  }

  // As http1::feed. `full` is whether `bytes` fill all the room there is to read into.
  template <class Asked>
  std::size_t feed(std::span<std::byte> bytes, bool full, Asked& asked) {
    std::size_t used = 0;
    while (!over()) { // what a server says after its end is not looked at
      const std::span<const std::byte> before = bytes.subspan(used);
      const auto got = connection_->receive(before, full && used == 0);
      used += got.consumed;
      held_ = got.control_due;
      if (got.ev.kind == vtr::http2::event_kind::none)
        break;
      if (got.ev.kind == vtr::http2::event_kind::connection_error) {
        broke_ = name_of(got.ev.code);
        const std::size_t place = place_of(last_stream(before, got.consumed), asked);
        if (place != asked.count())
          asked.malformed(place);
        break;
      }
      take(got.ev, asked);
    }
    return used;
  }
  // The connection is of no more use.
  [[nodiscard]] bool over() const noexcept {
    return connection_->failed() || ((connection_->peer_going_away() || begun_ == MostRequests) &&
                                     connection_->active_streams() == 0);
  }
  // As http1's. The streams that are open are answered though it takes no more (RFC 9113 6.8).
  [[nodiscard]] bool takes_more() const noexcept {
    return !connection_->peer_going_away() && begun_ != MostRequests;
  }
  [[nodiscard]] static bool gave_back(const mark& one) noexcept { return one.refused; }
  [[nodiscard]] std::string_view ended_with() const noexcept { return error_; }
  [[nodiscard]] std::string_view broke() const noexcept { return broke_; }
  // The server ended the connection: no answer ends so.
  template <class Asked>
  void closed(Asked&) noexcept {}

  // As http1's.
  [[nodiscard]] bool holds() const noexcept { return held_; }
  [[nodiscard]] bool owes() const noexcept {
    return connection_->wants_control() || !rest_.empty();
  }
  // The requests that wait do so for the rest of a body, which the server does not take yet.
  [[nodiscard]] bool waits_for_server() const noexcept { return !rest_.empty(); }
  [[nodiscard]] std::size_t most_at_once() const noexcept {
    return connection_->peer_max_concurrent_streams();
  }

  // As http1::fate_of.
  [[nodiscard]] fate fate_of(std::size_t, const mark& one, bool, bool any) const noexcept {
    const bool by_error = !error_.empty() || !broke_.empty();
    if (one.refused)
      return by_error ? fate::thrown_back : fate::announced;
    if (one.begun || !any)
      return fate::lost;
    return by_error ? fate::thrown_back : fate::dropped;
  }

private:
  // A body whose request has ended needs no rest.
  void forget_rest() {
    if (rest_.empty())
      return;
    const vtr::http2::stream_slot* const its = connection_->find(rest_of_);
    if (its != nullptr && its->state == vtr::http2::stream_state::open)
      return;
    if (its != nullptr) // answered without it
      connection_->reset(rest_of_, vtr::http2::error_code::cancel);
    rest_.clear();
  }
  // Writes as much of rest_ as the server takes now.
  std::size_t send_rest(std::span<std::byte> room) {
    if (rest_.empty())
      return 0;
    const auto sent =
        connection_->write_data(rest_of_, std::as_bytes(std::span(rest_)), true, room);
    rest_.erase(0, sent.taken);
    return sent.written;
  }

  // RFC 9113 7.
  static std::string_view name_of(vtr::http2::error_code code) noexcept {
    constexpr std::array<std::string_view, 14> names = {"",
                                                        "PROTOCOL_ERROR",
                                                        "INTERNAL_ERROR",
                                                        "FLOW_CONTROL_ERROR",
                                                        "SETTINGS_TIMEOUT",
                                                        "STREAM_CLOSED",
                                                        "FRAME_SIZE_ERROR",
                                                        "REFUSED_STREAM",
                                                        "CANCEL",
                                                        "COMPRESSION_ERROR",
                                                        "CONNECT_ERROR",
                                                        "ENHANCE_YOUR_CALM",
                                                        "INADEQUATE_SECURITY",
                                                        "HTTP_1_1_REQUIRED"};
    const auto number = static_cast<std::uint32_t>(code);
    return number < names.size() ? names[number] : "an error without a name";
  }

  // The stream of the frame at which receive() gave the connection up: the last of those that it
  // used up, or the next one, which is too long for it. 0 when these bytes begin within a frame.
  static std::uint32_t last_stream(std::span<const std::byte> bytes,
                                   std::size_t consumed) noexcept {
    std::uint32_t stream = 0;
    std::size_t at = 0;
    while (bytes.size() - at >= vtr::http2::frame_header_size) {
      const auto head = vtr::http2::read_frame_header(bytes.data() + at);
      if (head.length > common::settings().max_frame_size)
        return head.stream;
      if (at == consumed)
        break;
      stream = head.stream;
      at += vtr::http2::frame_header_size + head.length;
      if (at > consumed)
        return 0;
    }
    return stream;
  }
  // Of its request among those that are sent; their count when there is none.
  template <class Asked>
  static std::size_t place_of(std::uint32_t stream, Asked& asked) {
    std::size_t place = 0;
    while (place < asked.count() && asked.mark_of(place).stream != stream)
      ++place;
    return place;
  }

  template <class Asked>
  void take(const vtr::http2::event& what, Asked& asked) {
    using kind = vtr::http2::event_kind;
    if (what.kind == kind::data)
      connection_->consume(what.stream, what.data.size());
    if (what.kind == kind::goaway) {
      if (what.code != vtr::http2::error_code::no_error)
        error_ = name_of(what.code);
      for (std::size_t i = 0; i < asked.count(); ++i)
        if (mark& one = asked.mark_of(i); one.stream > what.last_stream)
          one.refused = true;
      return;
    }
    const std::size_t place = place_of(what.stream, asked);
    if (place == asked.count())
      return; // of a request that has ended, or of the connection
    mark& one = asked.mark_of(place);
    switch (what.kind) {
    case kind::headers:
      if (what.interim) // 100 Continue and its like: the answer is still to come
        return;
      if (what.too_large) {
        connection_->reset(what.stream, vtr::http2::error_code::cancel);
        asked.malformed(place);
        return;
      }
      if (!what.trailers)
        one.check.begin(what.status);
      one.begun = true;
      break;
    case kind::data:
      one.check.add(*of_->right_,
                    {reinterpret_cast<const char*>(what.data.data()), what.data.size()},
                    of_->kept_);
      break;
    case kind::reset:
      if (what.code == vtr::http2::error_code::refused_stream && !one.begun) // RFC 9113 8.7
        asked.refused(place);
      else
        asked.cut_off(place, name_of(what.code));
      return;
    case kind::stream_error: // what came was no answer
      asked.malformed(place);
      return;
    default:
      return;
    }
    if (what.end_stream)
      asked.ended(place, one.check.judge(*of_->right_), one.check.status());
  }

  common* of_;
  std::vector<vtr::http2::stream_slot> streams_;
  std::vector<vtr::http2::reset_record> resets_;
  std::vector<char> table_; // of what this side compresses with
  std::vector<vtr::http2::hpack::dynamic_table::slot> table_slots_;
  std::unique_ptr<std::byte[]> block_; // a head as it comes
  std::vector<std::byte> out_;
  std::optional<vtr::http2::connection> connection_; // from begin() on
  bool held_ = false;                                // owed answers have to be written first
  std::string_view error_;  // the name of the one with which the server ends the connection
  std::string_view broke_;  // and of the one with which this side does
  std::uint32_t begun_ = 0; // requests on this connection
  // What has not gone yet of the last request's body, and its stream.
  std::string rest_;
  std::uint32_t rest_of_ = 0;
};
using http2 = basic_http2<1U << 30>;

} // namespace load
