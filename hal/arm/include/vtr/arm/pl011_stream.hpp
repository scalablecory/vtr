// A PL011 as an io::byte_stream (decision 0011): an interrupt-driven serial port with a
// receive and a transmit ring, and one stream on it at a time.
//
// The serial line has no connection, so the stream gives the line's own signal a
// meaning: a BREAK (the line held low for longer than a character) ends the stream.
// shutdown_write() and close() send one after the last byte has left the UART; a received
// BREAK is end of file (read returns 0) once the bytes before it are read, and bytes after
// it are dropped and counted until the next stream is connected.
//
// Completions are delivered from poll(), which the composition calls when the UART's
// interrupt line fires (its sink line; on raspi4b the PL011's wired SPI) and after
// rearming it. An operation whose result is known when it starts (bytes waiting, room in
// the ring, the stream closed) completes at once, without suspending. A cancellation
// calls the port's kick (set_kick), which should make the poller run (self_interrupt of
// its line); the canceled operation completes from that poll.
//
// No busy waits: the BREAK is a sequence of steps taken at polls (the transmitter
// drained, the line held in BREAK for two character times, released). While a step is
// pending each poll kicks the poller (set_kick), so the core runs other work between
// polls; a transmitter that flow control holds is waited for, never cut off.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vtr/arm/pl011.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::arm::pl011 {

// A byte FIFO of N (a power of two) bytes.
template <std::size_t N>
class byte_ring {
  static_assert(N > 0 && (N & (N - 1)) == 0, "a power of two");

public:
  [[nodiscard]] std::size_t size() const noexcept { return tail_ - head_; }
  [[nodiscard]] std::size_t room() const noexcept { return N - size(); }
  [[nodiscard]] bool empty() const noexcept { return head_ == tail_; }
  bool push(std::uint8_t b) noexcept {
    if (room() == 0)
      return false;
    buf_[tail_++ % N] = b;
    return true;
  }
  bool pop(std::uint8_t& b) noexcept {
    if (empty())
      return false;
    b = buf_[head_++ % N];
    return true;
  }
  void clear() noexcept { head_ = tail_ = 0; }

private:
  std::uint8_t buf_[N]{};
  std::size_t head_ = 0, tail_ = 0;
};

// What a port has seen since it was opened.
struct port_counters {
  std::uint64_t received = 0, sent = 0, breaks = 0, errors = 0, overruns = 0;
  std::uint64_t after_eof = 0;   // bytes received after the BREAK that ended the stream
  std::uint64_t drain_waits = 0; // shutdowns that found the transmitter still busy
};

// `Uart` moves the bytes: uart<B> (the CPU, from the FIFOs), or a device with the same
// functions that uses DMA (`vtr/bcm2835/pl011_dma.hpp`).
template <regs::bus B, time::clock Clock, std::size_t RxBytes = 512, std::size_t TxBytes = 512,
          class Uart = uart<B>>
class port {
public:
  class stream;

  port(B bus, Clock clock) noexcept : uart_(bus), clock_(clock) {}
  // The device built in place from `args`, for one that is not made from a bus alone.
  // Throws what its constructor does.
  template <class... Args>
  port(std::in_place_t, Clock clock, Args&&... args)
      : uart_(std::forward<Args>(args)...), clock_(clock) {}
  port(const port&) = delete;
  port& operator=(const port&) = delete;

private:
  // An operation's cancellation registration: which flag to set, whose poller to kick.
  struct cancel_hook : io::cancel_registration {
    cancel_hook(port* o, bool* f) noexcept : owner(o), flag(f) {}
    port* owner;
    bool* flag;
  };

public:
  // Opens the UART for interrupts (uart::open: `clock_hz` 0 keeps the firmware's rate;
  // `baud` also times the BREAK) and empties the rings. False if the rate is impossible.
  bool open(std::uint64_t clock_hz, std::uint32_t baud, bool loopback = false) noexcept {
    if (baud == 0 || !uart_.open(clock_hz, baud, loopback))
      return false;
    char_ns_ = 10'000'000'000ll / baud; // start, eight data bits, stop
    rx_.clear();
    tx_.clear();
    counts_ = {};
    eof_ = shut_ = shut_sent_ = closed_ = drain_counted_ = false;
    release_break();
    open_ = true;
    return true;
  }
  // Masks the UART's interrupts and ends loopback (the console may use it again); a BREAK
  // still held is released. Waiting operations complete with error::closed at the next
  // poll.
  void stop() noexcept {
    release_break();
    shut_ = false; // no BREAK is begun on a stopped port
    uart_.close();
    open_ = false;
    closed_ = true;
  }
  // The stream on this port (one at a time: a new one takes the port over, and starts
  // with the bytes received since the last BREAK; the last one's BREAK, if still held,
  // is released). The last one's handle is then a closed one, and what still waits on it
  // completes with error::closed at the next poll; until then the new stream's read (or
  // write) gives no_buffer_space where the old one's waits.
  stream connect() noexcept {
    if (current_)
      current_->p_ = nullptr;
    if (reader_)
      reader_->ended_ = true;
    if (writer_)
      writer_->ended_ = true;
    release_break();
    closed_ = !open_;
    shut_ = shut_sent_ = eof_ = drain_counted_ = false;
    kick(); // characters that arrived before open raise no interrupt on QEMU's PL011
    return stream(this);
  }
  // Called on a cancellation, from inside request_cancel: it must not resume anything,
  // only make the poller call poll() soon.
  void set_kick(void (*fn)(void*) noexcept, void* ctx) noexcept {
    kick_ = fn;
    kick_ctx_ = ctx;
  }

  // Services the UART, then completes the operations that can: the reader first.
  void poll() noexcept {
    rx_side in{*this};
    tx_side out{*this};
    const events e = uart_.service(in, out);
    counts_.received += e.received;
    counts_.sent += e.sent;
    counts_.breaks += e.breaks;
    counts_.errors += e.errors;
    counts_.overruns += e.overruns;
    advance_break();
    if (reader_ && finish_read(*reader_)) {
      auto* op = std::exchange(reader_, nullptr);
      op->reg_.unregister();
      op->h_.resume();
    }
    if (writer_ && finish_write(*writer_)) {
      auto* op = std::exchange(writer_, nullptr);
      op->reg_.unregister();
      op->h_.resume();
    }
    if (break_pending() || e.rx_left)
      kick(); // the next step of the BREAK, or the characters service left, next poll
  }
  [[nodiscard]] const port_counters& counters() const noexcept { return counts_; }
  [[nodiscard]] Uart& device() noexcept { return uart_; }
  // When poll() must run though no interrupt came: for a device that has such times (uart<B>
  // has none, and no next_due()).
  [[nodiscard]] time::instant next_due() const noexcept { return uart_.next_due(); }

  class read_op {
  public:
    read_op(port* p, vtr::lease l, io::cancel_token t) noexcept : p_(p), l_(std::move(l)), t_(t) {}
    read_op(const read_op&) = delete;
    read_op& operator=(const read_op&) = delete;
    ~read_op() {
      if (p_ && p_->reader_ == this) // abandoned while suspended: nothing is in flight
        p_->reader_ = nullptr;
    }
    bool await_ready() noexcept {
      if (!p_ || p_->reader_)
        return fail(p_ ? io::error::no_buffer_space : io::error::closed);
      if (l_.empty() || l_.tailroom() == 0)
        return fail(io::error::invalid_argument);
      return p_->finish_read(*this);
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      h_ = h;
      p_->reader_ = this;
      if (!t_.register_callback(reg_, &on_cancel))
        canceled_ = t_.requested();
    }
    // Throws: state_conflict (closed) on a closed stream or one closed while the read
    // waited; invalid_argument for a lease with no spare room. Values: bytes, 0 at the
    // BREAK, canceled, no_buffer_space (another read waits).
    io::completion<std::size_t> await_resume() {
      return io::raise_failures(io::completion<std::size_t>{std::move(r_), std::move(l_)});
    }

  private:
    friend class port;
    bool fail(io::error e) noexcept {
      r_ = std::unexpected(e);
      return true;
    }
    static void on_cancel(io::cancel_registration* r) noexcept {
      auto& hook = *static_cast<cancel_hook*>(r);
      *hook.flag = true;
      hook.owner->kick();
    }
    port* p_;
    vtr::lease l_;
    io::cancel_token t_;
    cancel_hook reg_{p_, &canceled_};
    std::coroutine_handle<> h_;
    io::result<std::size_t> r_{0};
    bool canceled_ = false;
    bool ended_ = false; // its stream is no longer the port's: connect() made another
  };

  class write_op {
  public:
    write_op(port* p, vtr::lease l, io::cancel_token t, io::write_option o) noexcept
        : p_(p), l_(std::move(l)), t_(t), o_(o) {}
    write_op(const write_op&) = delete;
    write_op& operator=(const write_op&) = delete;
    ~write_op() {
      if (p_ && p_->writer_ == this)
        p_->writer_ = nullptr;
    }
    bool await_ready() noexcept {
      if (!p_ || p_->writer_)
        return fail(p_ ? io::error::no_buffer_space : io::error::closed);
      return p_->finish_write(*this);
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      h_ = h;
      p_->writer_ = this;
      if (!t_.register_callback(reg_, &on_cancel))
        canceled_ = t_.requested();
    }
    // Throws: state_conflict (closed) on a closed stream, one closed while the write
    // waited, or after the shutdown. Values: bytes taken, canceled, no_buffer_space
    // (another write waits).
    io::completion<std::size_t> await_resume() {
      return io::raise_failures(io::completion<std::size_t>{std::move(r_), std::move(l_)});
    }

  private:
    friend class port;
    bool fail(io::error e) noexcept {
      r_ = std::unexpected(e);
      return true;
    }
    static void on_cancel(io::cancel_registration* r) noexcept {
      auto& hook = *static_cast<cancel_hook*>(r);
      *hook.flag = true;
      hook.owner->kick();
    }
    port* p_;
    vtr::lease l_;
    io::cancel_token t_;
    io::write_option o_;
    cancel_hook reg_{p_, &canceled_};
    std::coroutine_handle<> h_;
    io::result<std::size_t> r_{0};
    bool canceled_ = false;
    bool ended_ = false; // its stream is no longer the port's: connect() made another
  };

  // The byte stream: a handle on the port (movable; on a moved-from or closed one every
  // operation throws state_conflict (closed)). Converted (decision 0096).
  class stream {
  public:
    stream() noexcept = default;
    stream(stream&& o) noexcept { take(o); }
    stream& operator=(stream&& o) noexcept {
      if (this != &o) {
        close();
        take(o);
      }
      return *this;
    }
    ~stream() { close(); }

    read_op read(vtr::lease l, io::cancel_token t = {}) noexcept {
      return read_op(p_, std::move(l), t);
    }
    write_op write(vtr::lease l, io::cancel_token t = {},
                   io::write_option o = io::write_option::none) noexcept {
      return write_op(p_, std::move(l), t, o);
    }
    // Throws: state_conflict (closed) on a closed stream.
    void shutdown_write() {
      if (!p_ || p_->closed_)
        io::raise_failure(io::error::closed);
      p_->begin_shutdown();
    }
    // Ends the stream: a BREAK after the last byte written (as shutdown_write), then the
    // handle lets go; waiting operations throw state_conflict (closed).
    void close() noexcept {
      if (!p_)
        return;
      if (!p_->closed_) {
        p_->begin_shutdown();
        p_->closed_ = true;
        p_->kick();
      }
      p_->current_ = nullptr;
      p_ = nullptr;
    }

  private:
    friend class port;
    explicit stream(port* p) noexcept : p_(p) { p->current_ = this; }
    void take(stream& other) noexcept {
      p_ = std::exchange(other.p_, nullptr);
      if (p_)
        p_->current_ = this;
    }
    port* p_ = nullptr; // null when closed, moved from, or no longer the port's stream
  };

private:
  friend class read_op;
  friend class write_op;
  friend class stream;

  struct rx_side {
    port& p;
    bool room() const noexcept { return p.rx_.room() > 0; }
    void put(std::uint8_t b) noexcept {
      if (p.eof_)
        ++p.counts_.after_eof;
      else
        p.rx_.push(b);
    }
    void mark_break() noexcept { p.eof_ = true; }
  };
  struct tx_side {
    port& p;
    bool get(std::uint8_t& b) noexcept { return p.tx_.pop(b); }
    // The BREAK's steps come from kicks, not the transmit interrupt (which says nothing
    // about the shifter going idle, and would fire on every return while the FIFO is
    // empty).
    bool waiting() const noexcept { return false; }
  };

  void kick() noexcept {
    if (kick_)
      kick_(kick_ctx_);
  }

  // Sets the read's result if it is known now: canceled, closed, bytes, or end of file.
  bool finish_read(read_op& op) noexcept {
    if (op.canceled_ || op.t_.requested())
      return op.fail(io::error::canceled);
    if (closed_ || op.ended_)
      return op.fail(io::error::closed);
    if (!rx_.empty()) {
      const bool was_full = rx_.room() == 0;
      std::size_t n = rx_.size();
      if (n > op.l_.tailroom())
        n = op.l_.tailroom();
      auto out = op.l_.append(static_cast<std::uint32_t>(n));
      for (std::size_t i = 0; i < n; ++i) {
        std::uint8_t b = 0;
        rx_.pop(b);
        out[i] = static_cast<std::byte>(b);
      }
      if (was_full) {
        uart_.room_again();
        kick(); // what waits in the FIFO may raise no interrupt of its own
      }
      op.r_ = n;
      return true;
    }
    if (eof_) {
      op.r_ = 0;
      return true;
    }
    return false;
  }

  // Sets the write's result if it is known now: canceled, closed, shut down, or bytes
  // taken into the ring (and the transmitter started).
  bool finish_write(write_op& op) noexcept {
    if (op.canceled_ || op.t_.requested())
      return op.fail(io::error::canceled);
    if (closed_ || op.ended_)
      return op.fail(io::error::closed);
    if (shut_) // decision 0096 R10: a write after the shutdown is a state conflict
      return op.fail(io::error::closed);
    const auto bytes = op.l_.bytes();
    std::size_t n = bytes.size() < tx_.room() ? bytes.size() : tx_.room();
    if (n == 0 && !bytes.empty())
      return false; // the ring is full: wait for poll to make room
    for (std::size_t i = 0; i < n; ++i)
      tx_.push(static_cast<std::uint8_t>(bytes[i]));
    if (n)
      transmit();
    if (n == bytes.size() && op.o_ == io::write_option::flush_and_shutdown_write)
      begin_shutdown();
    op.r_ = n;
    return true;
  }

  // Starts (or continues) a transmission from the ring: the FIFO is filled here, the
  // transmit interrupt kept while more waits.
  void transmit() noexcept {
    tx_side out{*this};
    counts_.sent += uart_.send(out);
  }

  void begin_shutdown() noexcept {
    if (shut_)
      return;
    shut_ = true;
    transmit();
    advance_break();
    if (break_pending())
      kick();
  }

  // A BREAK is due and not yet released.
  [[nodiscard]] bool break_pending() const noexcept { return shut_ && !shut_sent_; }

  // Takes the BREAK's next step if it is due, never waiting: once the ring is empty and
  // the transmitter drained, the line goes into BREAK; two character times later (at a
  // later poll) it is released and the stream's end is sent.
  void advance_break() noexcept {
    if (!break_pending() || !tx_.empty())
      return;
    if (!breaking_) {
      if (!uart_.drained()) {
        if (!drain_counted_) {
          drain_counted_ = true;
          ++counts_.drain_waits;
        }
        return;
      }
      uart_.set_break(true);
      breaking_ = true;
      break_until_ = clock_.now().ns + 2 * char_ns_;
      return;
    }
    if (clock_.now().ns < break_until_)
      return;
    release_break();
    shut_sent_ = true;
  }
  void release_break() noexcept {
    if (breaking_)
      uart_.set_break(false);
    breaking_ = false;
  }

  Uart uart_;
  Clock clock_;
  byte_ring<RxBytes> rx_;
  byte_ring<TxBytes> tx_;
  port_counters counts_{};
  read_op* reader_ = nullptr;
  write_op* writer_ = nullptr;
  stream* current_ = nullptr; // the handle that may use the port; it points back here
  void (*kick_)(void*) noexcept = nullptr;
  void* kick_ctx_ = nullptr;
  std::int64_t char_ns_ = 86'806; // 115200 baud
  std::int64_t break_until_ = 0;  // when a held BREAK may be released
  bool open_ = false, eof_ = false, shut_ = false, shut_sent_ = false, closed_ = true;
  bool breaking_ = false, drain_counted_ = false;
};

} // namespace vtr::arm::pl011
