// How a server's connection ends, as a state that a test can walk through without a connection:
// what its sends and the server's stop say about the time that is left, and what the close has to
// do first. http::connection keeps one and asks it. Part of server.hpp.
//
// The facts that it keeps, and which of them can be true together:
//
//   a send is under way   with any other but `waited`, which is said when nothing is sent
//   the stream may keep   the last send was no io::flush. With any other
//   lost                  a send failed or ran out of its time. With any other
//   waited                the connection ended while it waited for a request. Never with `cut
//                         short`, which is an answer's
//   cut short             an answer that has begun isn't whole, and the client couldn't tell: it
//                         never will be, or is not yet and the connection's end would end it
//   answered              a whole answer went before this request's. With any other
//   the sends' end        unset until the stop comes during a send, or a send comes after the stop
#pragma once

#include <cstdint>
#include <vtr/io/write_mode.hpp>
#include <vtr/time/time.hpp>

namespace vtr::http::detail {

class connection_ending {
public:
  // What the close does.
  enum class close : std::uint8_t {
    reset,       // the client must not take a part of an answer for the whole
    late_reset,  // the same, once the whole answer before that part has had time to arrive
    flush_first, // what the stream still keeps goes down, and then the output ends
    orderly      // the output ends
  };

  // A send of this level begins at `now`, and may take `timeout`: when it has to end. All sends
  // after the stop have one end together, or a handler that goes on writing to a client that goes
  // on reading would hold the server's end for good.
  time::instant begins(io::write_mode mode, time::instant now, time::duration timeout,
                       bool stopped) noexcept {
    // Nothing may follow the end, a flush neither.
    kept_ = mode.level() != io::flush && !mode.ends();
    if (!stopped)
      return now + timeout;
    if (until_ == time::instant{})
      until_ = now + timeout;
    return until_;
  }
  // Whether the time of all sends is over: one that the stream takes at once would outrun a timer.
  [[nodiscard]] bool over(time::instant now) const noexcept {
    return until_ != time::instant{} && until_ <= now;
  }
  // Whether a send is under way, from its begin to its end.
  void sending(bool now) noexcept { sending_ = now; }
  // What a send said, passed on. One that failed or ran out of its time has none after it, and the
  // stream owes nothing more.
  bool sent(bool went) noexcept {
    if (!went) [[unlikely]]
      lost_ = true;
    return went;
  }
  // The stop: a send that is under way keeps its own time, and the later ones have theirs from
  // now. Without one, their time begins with the first.
  void stopped(time::instant now, time::duration timeout) noexcept {
    if (sending_)
      until_ = now + timeout;
  }

  // Whether the stream may still keep bytes of an earlier send.
  [[nodiscard]] bool may_keep() const noexcept { return kept_; }

  // The connection ended before a request's head was whole; `waiting` when no byte of it came.
  void without_request(bool waiting) noexcept { waited_ = waiting; }
  // An answer whose head went out ends here, without its rest. Also said when one begins whose end
  // is the connection's (HTTP/1.0 without a length): whatever ends that connection, a refused frame
  // too, has cut it, until it is whole.
  void cut_short() noexcept { cut_ = true; }
  // The last byte of the answer has gone, or none of it ever will.
  void whole() noexcept { cut_ = false; }
  [[nodiscard]] bool cut() const noexcept { return cut_; }
  // A request was answered whole, and the connection goes on. A reset drops what the stream still
  // has of that answer, and what its client has received and not read (RFC 9293 3.10.7.4).
  void answered() noexcept { answered_ = true; }

  // The close drops what the stream still has of an answer that was to keep the connection (TLS
  // has a part until TCP takes it). Neither the server's stop nor a client that has ended its
  // side and still reads waits for that.
  [[nodiscard]] close how() const noexcept {
    if (cut_)
      return answered_ ? close::late_reset : close::reset;
    return kept_ && !lost_ ? close::flush_first : close::orderly;
  }
  // Whether the stop ends the reading behind the close too: no request is unanswered, and no
  // answer could be lost.
  [[nodiscard]] bool ends_with_stop() const noexcept { return waited_; }

private:
  time::instant until_{}; // when all sends after the stop end; unset until it is known
  bool sending_ = false, kept_ = false, lost_ = false, waited_ = false, cut_ = false,
       answered_ = false;
};

} // namespace vtr::http::detail
