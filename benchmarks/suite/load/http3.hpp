// HTTP/3 (RFC 9114) as a worker speaks it: each request is a stream of a QUIC connection
// (quic_way.hpp), and the answers come in whatever order the server has them, no one waiting for
// a lost datagram of another. http1.hpp says what a worker asks of such a class; here the bytes
// that go out and come in are datagrams.
//
// This class is QUIC's clock too: wakes_at() says when fill() is to be called though nothing has
// come, for what was lost, for a confirmation that is due, and to keep an idle connection open. A
// server ends one on which nothing moves, most often after 30 seconds, and a thread that holds
// thousands of them at a low rate has them idle for longer than that.
//
// A head takes no table of its own (QPACK, RFC 9204): the bytes of a request are the same each
// time, made once, but for a scenario's (scenario.hpp), which are made for each. HTTP/2 here has
// such a table, so its later requests are shorter.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/http3/frame.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/qpack/encoder.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "http1.hpp"
#include "http3_reader.hpp"
#include "quic_way.hpp"
#include "target.hpp"

namespace load {

// One connection's HTTP/3.
class http3 {
  using instant = vtr::time::instant;
  using duration = vtr::time::duration;

public:
  static constexpr protocol speaks = protocol::http3;
  // To read into: a whole datagram.
  static constexpr std::size_t room = datagram_room;

  // What all connections of a thread share. `right` outlives it, and `kept`, to which every
  // answer's content is added when it is given.
  class common {
  public:
    common(const target& page, const right_answer& right, std::size_t /*at_once*/,
           std::string* kept = nullptr)
        : right_(&right), kept_(kept), page_(&page), request_(request(page)), part_(16 * 1024) {}

    // The most bytes of a request's stream: of a scenario's when `differ`.
    [[nodiscard]] static std::size_t most_of_one(const target& page, bool differ) {
      return request(page).size() + (differ ? scenario::most_text + 200 : 0); // a length and a type
    }
    // The bytes of a request's stream, with the words of a scenario's request when there are some.
    [[nodiscard]] static std::vector<std::byte> request(const target& page,
                                                        const request_text* words = nullptr) {
      vtr::qpack::encoder head;
      std::vector<std::byte> fields;
      std::vector<std::byte> unused;
      const auto add = [&](std::string_view name, std::string_view value) {
        const std::size_t most = vtr::qpack::encoder::max_line_size(name, value);
        const std::size_t at = fields.size();
        fields.resize(at + most);
        unused.resize(most);
        fields.resize(at + head.encode(fields.data() + at, unused.data(), name, value).section);
      };
      head.begin_section(0);
      add(":method", words != nullptr ? words->method : "GET");
      add(":scheme", "https");
      add(":authority", page.authority);
      add(":path", words != nullptr ? words->path : page.path);
      for (const header& each : page.headers)
        add(each.name, each.value);
      std::string value;
      if (words != nullptr)
        fields_of(*words, value, add);
      std::array<std::byte, vtr::qpack::encoder::max_prefix_size> prefix;
      const std::size_t before = head.end_section(prefix.data());

      std::vector<std::byte> out(vtr::http3::max_frame_header_size);
      out.resize(vtr::http3::write_frame_header(out.data(), vtr::http3::frame_type::headers,
                                                before + fields.size()));
      out.insert(out.end(), prefix.begin(), prefix.begin() + static_cast<std::ptrdiff_t>(before));
      out.insert(out.end(), fields.begin(), fields.end());
      if (words != nullptr && !words->body.empty()) {
        const std::size_t at = out.size();
        out.resize(at + vtr::http3::max_frame_header_size);
        out.resize(at + vtr::http3::write_frame_header(
                            out.data() + at, vtr::http3::frame_type::data, words->body.size()));
        const auto body = std::as_bytes(std::span(words->body));
        out.insert(out.end(), body.begin(), body.end());
      }
      return out;
    }

  private:
    friend class http3;
    const right_answer* right_;
    std::string* kept_;
    const target* page_;
    request_text words_; // of a scenario's request, while it is written
    std::vector<std::byte> request_;
    std::vector<std::byte> part_; // of a stream, while it is looked at
    http3_fields fields_;
  };
  // Of a request that is sent.
  struct mark {
    std::uint64_t stream = 0;
    bool refused = false; // the server has said that it will not do it, nor any later one
    http3_answer answer{};
  };

  // `of` outlives it.
  explicit http3(common& of) : of_(&of) {}

  // A new connection, whose handshake is over. It outlives the use of this one.
  void begin(quic_end& way) {
    way_ = &way;
    theirs_ = {};
    greeted_ = short_of_streams_ = owes_word_ = false;
    broke_ = {};
    unsaid_.clear();
    const vtr::quic::transport_parameters& peer = way.connection->peer_parameters();
    most_ = peer.initial_max_streams_bidi;
    duration idle = vtr::time::seconds(30); // quic::config's, which this side has said
    if (peer.max_idle_timeout_ms != 0 && peer.max_idle_timeout_ms < 30'000)
      idle = vtr::time::milliseconds(static_cast<std::int64_t>(peer.max_idle_timeout_ms));
    asks_each_ = idle / 2;
    asks_at_ = way.loop->now() + asks_each_;
  }

  // As http1::fill, but for two things: it is one datagram, so there may be more; and requests can
  // be among those sent with no bytes here, when the network has as much on its way as it takes.
  // `under_way` of them are sent and not ended before this.
  template <class MarkOf, class CallOf = no_calls>
  outgoing fill(std::size_t unsent, MarkOf&& mark_of, std::size_t under_way,
                CallOf&& call_of = {}) {
    vtr::quic::connection& one = *way_->connection;
    const instant now = way_->loop->now();
    if (now >= one.next_timeout())
      one.on_timeout(now);
    if (now >= asks_at_) {
      (void)one.ping();
      asks_at_ = now + asks_each_;
    }
    std::size_t count = 0;
    short_of_streams_ = false;
    for (; count < unsent && !over() && takes_more() && greet(); ++count) {
      const auto stream = one.open_stream(vtr::quic::stream_kind::bidi);
      if (!stream) { // the server takes no more at once, or this side has no place for one
        forget_said();
        short_of_streams_ = under_way + count + unsaid_.size() < way_->requests_held;
        break;
      }
      const call its = call_of(count);
      if (of_->right_->of != nullptr) {
        of_->right_->of->write(its, of_->words_);
        of_->request_ = common::request(*of_->page_, &of_->words_);
      }
      put(*stream, of_->request_, vtr::io::write_option::flush_and_shutdown_write);
      mark& kept = mark_of(count) = {.stream = *stream};
      kept.answer.expects(its);
    }
    // A server may grant the next stream only when it knows that its last answer has come, and
    // that this side would say up to 25 ms later (RFC 9000 13.2.1), unless it has more to send.
    if (short_of_streams_ && std::exchange(owes_word_, false))
      (void)one.ping();
    const auto next = one.send(out_, now);
    return {std::span(out_).first(next.size), count};
  }
  // When it is to be called again, whatever comes.
  [[nodiscard]] instant wakes_at() const noexcept {
    return std::min(asks_at_, way_->connection->next_timeout());
  }

  // As http1::feed: one datagram, of which nothing is left.
  template <class Asked>
  std::size_t feed(std::span<std::byte> bytes, bool /*full*/, Asked& asked) {
    vtr::quic::connection& one = *way_->connection;
    const instant now = way_->loop->now();
    one.receive(bytes, way_->from, 0, now);
    asks_at_ = now + asks_each_;
    vtr::quic::event what;
    while (broke_.empty() && one.poll_event(what)) {
      using kind = vtr::quic::event_kind;
      const bool reset = what.kind == kind::stream_reset;
      if (!reset && what.kind != kind::readable)
        continue;
      if (vtr::quic::is_server_initiated(what.stream))
        hear_server(what.stream, reset, asked);
      else if (reset)
        hear_reset(what.stream, what.code, asked);
      else
        hear_answer(what.stream, asked);
    }
    return bytes.size();
  }

  // The connection is of no more use.
  [[nodiscard]] bool over() const noexcept {
    return !broke_.empty() || way_->connection->state() != vtr::quic::conn_state::established;
  }
  // As http1's. The streams that are open are answered though it takes no more (RFC 9114 5.2).
  [[nodiscard]] bool takes_more() const noexcept { return !theirs_.goaway(); }
  [[nodiscard]] static bool gave_back(const mark& one) noexcept { return one.refused; }
  [[nodiscard]] std::string_view ended_with() const noexcept {
    using state = vtr::quic::conn_state;
    const vtr::quic::connection& one = *way_->connection;
    if (one.state() != state::draining && one.state() != state::closed)
      return {};
    const vtr::quic::close_info& why = one.close_reason();
    if (why.reset)
      return "a stateless reset: the server does not know the connection any more";
    if (why.local)
      return {};
    return why.app ? name_of_h3(why.code) : std::string_view(name_of_quic(why.code));
  }
  // A rule of HTTP/3, or one of QUIC's that its connection has found broken. INTERNAL_ERROR would
  // be this side's own.
  [[nodiscard]] std::string_view broke() const noexcept {
    const vtr::quic::close_info& why = way_->connection->close_reason();
    if (!broke_.empty() || !why.local || why.app || why.idle || why.code <= 1)
      return broke_;
    return name_of_quic(why.code);
  }
  // No stream ends so.
  template <class Asked>
  void closed(Asked&) noexcept {}

  // As http1's. There is something to say after most datagrams, and only QUIC knows.
  [[nodiscard]] static constexpr bool holds() noexcept { return false; }
  [[nodiscard]] static constexpr bool owes() noexcept { return true; }
  // By its first word: a server grants streams one by one as others end, and keeps to that number.
  [[nodiscard]] std::size_t most_at_once() const noexcept { return most_; }
  // The last fill() had requests that wait for the server to grant them a stream.
  [[nodiscard]] bool waits_for_server() const noexcept { return short_of_streams_; }

  // As http1::fate_of.
  [[nodiscard]] fate fate_of(std::size_t, const mark& one, bool, bool any) const noexcept {
    const bool by_error = !ended_with().empty() || !broke().empty();
    if (one.refused)
      return by_error ? fate::thrown_back : fate::announced;
    if (one.answer.begun() || !any)
      return fate::lost;
    return by_error ? fate::thrown_back : fate::dropped;
  }

private:
  // Opens this side's control stream, before the first request. False while the server allows none.
  bool greet() {
    if (greeted_)
      return true;
    const auto stream = way_->connection->open_stream(vtr::quic::stream_kind::uni);
    if (!stream)
      return false;
    constexpr vtr::http3::settings ours{.max_field_section_size = answer_reader::head_room};
    std::array<std::byte, 64> hello{static_cast<std::byte>(vtr::http3::stream_type::control)};
    const std::size_t size = 1 + vtr::http3::settings_frame_size(ours);
    VTR_ASSERT(size <= hello.size());
    vtr::http3::write_settings(hello.data() + 1, ours);
    put(*stream, std::span(hello).first(size), vtr::io::write_option::flush);
    greeted_ = true;
    return true;
  }
  // On a new stream, whose place has room for a whole request.
  void put(std::uint64_t stream, std::span<const std::byte> bytes, vtr::io::write_option how) {
    const auto wrote = way_->connection->write(stream, bytes, how);
    VTR_ASSERT(wrote && *wrote == bytes.size());
  }

  // Ends the connection, since the server broke this rule.
  void refuse(http3_error why) noexcept {
    broke_ = name_of_h3(vtr::http3::code(why));
    way_->connection->close(vtr::http3::code(why));
  }
  // The streams of ended requests whose places are free by now are no more in unsaid_.
  void forget_said() {
    std::erase_if(unsaid_, [this](std::uint64_t stream) {
      return way_->connection->send_acknowledged(stream);
    });
  }
  // A request has ended.
  void note_unsaid(std::uint64_t stream) {
    if (way_->connection->send_acknowledged(stream))
      return;
    if (unsaid_.size() >= way_->requests_held)
      forget_said();
    unsaid_.push_back(stream);
  }

  // Calls `take(bytes)` with all that has come on a stream, until one says false. True when the
  // stream has ended.
  template <class Take>
  bool read_all(std::uint64_t stream, Take&& take) {
    bool ended = false;
    while (!ended) {
      const auto got = way_->connection->read(stream, of_->part_, ended);
      if (!got || (*got != 0 && !take(std::span(of_->part_).first(*got))) || (*got == 0 && !ended))
        return false;
    }
    return true;
  }

  template <class Asked>
  void hear_server(std::uint64_t stream, bool reset, Asked& asked) {
    http3_error wrong = http3_error::no_error;
    const bool ended = read_all(stream, [&](std::span<const std::byte> bytes) {
      wrong = theirs_.feed(stream, bytes);
      return wrong == http3_error::no_error;
    });
    if (wrong == http3_error::no_error && (ended || reset))
      wrong = theirs_.ended(stream);
    if (wrong != http3_error::no_error)
      return refuse(wrong);
    if (const auto first = theirs_.goaway())
      for (std::size_t i = 0; i < asked.count(); ++i)
        if (mark& one = asked.mark_of(i); one.stream >= *first)
          one.refused = true;
  }

  // Of its request among those that are sent; their count when there is none.
  template <class Asked>
  static std::size_t place_of(std::uint64_t stream, Asked& asked) {
    std::size_t place = 0;
    while (place < asked.count() && asked.mark_of(place).stream != stream)
      ++place;
    return place;
  }
  void read_away(std::uint64_t stream) {
    (void)read_all(stream, [](std::span<const std::byte>) { return true; });
  }

  template <class Asked>
  void hear_reset(std::uint64_t stream, std::uint64_t code, Asked& asked) {
    owes_word_ = true;
    read_away(stream);
    const std::size_t place = place_of(stream, asked);
    if (place == asked.count())
      return;
    note_unsaid(stream);
    if (code == vtr::http3::code(http3_error::request_rejected) && // RFC 9114 4.1.1
        !asked.mark_of(place).answer.begun())
      asked.refused(place);
    else
      asked.cut_off(place, name_of_h3(code));
  }

  template <class Asked>
  void hear_answer(std::uint64_t stream, Asked& asked) {
    const std::size_t place = place_of(stream, asked);
    if (place == asked.count()) // of a request that has ended: only its place is freed
      return read_away(stream);
    http3_answer& answer = asked.mark_of(place).answer;
    http3_error wrong = http3_error::no_error;
    const bool ended = read_all(stream, [&](std::span<const std::byte> bytes) {
      wrong = answer.feed(bytes, *of_->right_, of_->kept_, of_->fields_);
      return wrong == http3_error::no_error && !answer.bad();
    });
    if (wrong == http3_error::no_error && ended && !answer.bad() && answer.in_frame())
      wrong = http3_error::frame_error;
    if (wrong != http3_error::no_error) {
      refuse(wrong);
      asked.malformed(place);
      return;
    }
    if (answer.bad())
      (void)way_->connection->stop_sending(stream,
                                           vtr::http3::code(http3_error::request_cancelled));
    else if (!ended)
      return;
    owes_word_ = true;
    note_unsaid(stream);
    if (answer.whole() && !answer.bad())
      asked.ended(place, answer.judge(*of_->right_), answer.status());
    else if (answer.begun() || answer.bad())
      asked.malformed(place);
    else
      asked.cut_off(place, "");
  }

  // RFC 9114 8.1, RFC 9204 6. Any other number is H3_NO_ERROR (RFC 9114 9): servers use some at
  // random, and some end with 0.
  static std::string_view name_of_h3(std::uint64_t code) noexcept {
    constexpr std::array<std::string_view, 17> names = {"",
                                                        "H3_GENERAL_PROTOCOL_ERROR",
                                                        "H3_INTERNAL_ERROR",
                                                        "H3_STREAM_CREATION_ERROR",
                                                        "H3_CLOSED_CRITICAL_STREAM",
                                                        "H3_FRAME_UNEXPECTED",
                                                        "H3_FRAME_ERROR",
                                                        "H3_EXCESSIVE_LOAD",
                                                        "H3_ID_ERROR",
                                                        "H3_SETTINGS_ERROR",
                                                        "H3_MISSING_SETTINGS",
                                                        "H3_REQUEST_REJECTED",
                                                        "H3_REQUEST_CANCELLED",
                                                        "H3_REQUEST_INCOMPLETE",
                                                        "H3_MESSAGE_ERROR",
                                                        "H3_CONNECT_ERROR",
                                                        "H3_VERSION_FALLBACK"};
    constexpr std::array<std::string_view, 3> qpack = {
        "QPACK_DECOMPRESSION_FAILED", "QPACK_ENCODER_STREAM_ERROR", "QPACK_DECODER_STREAM_ERROR"};
    if (code >= 0x100 && code < 0x100 + names.size())
      return names[code - 0x100];
    if (code >= 0x200 && code < 0x200 + qpack.size())
      return qpack[code - 0x200];
    return {};
  }

  common* of_;
  quic_end* way_ = nullptr; // from begin() on
  http3_server_streams theirs_;
  std::array<std::byte, 1200> out_;
  std::size_t most_ = 0;
  duration asks_each_{};
  instant asks_at_{}; // when the server is to be asked for a sign, if none comes before
  bool greeted_ = false;
  std::string_view broke_;            // the rule of HTTP/3 that the server broke, and was told
  std::vector<std::uint64_t> unsaid_; // ended requests that the server has not said it has: their
                                      // streams have their places still, but for some of late
  bool short_of_streams_ = false;
  bool owes_word_ = false; // a stream has ended, and the server may not know yet that it has
};

} // namespace load
