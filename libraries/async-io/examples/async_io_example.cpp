// async-io: the vocabulary every backend shares. Cancellation (a source, tokens and
// registrations that run when it fires), errors, IPv4 addresses, and the op table that
// keeps an operation's state (and buffer) until its terminal completion, with generation
// IDs so a stale completion is recognized.
#include <cstdio>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/op_table.hpp>

namespace {
struct payload {
  int fd = -1;
};
int cancelled = 0;
void on_cancel(vtr::io::cancel_registration*) noexcept { ++cancelled; }
} // namespace

int main() {
  vtr::io::cancel_source src;
  vtr::io::cancel_token tok = src.token();
  vtr::io::cancel_registration reg;
  (void)tok.register_callback(reg, &on_cancel);
  src.request_cancel();
  std::printf("canceled: %s, callbacks run %d\n", tok.requested() ? "yes" : "no", cancelled);

  char text[16];
  text[vtr::io::format(vtr::io::ipv4_address::from_octets(192, 168, 0, 7), text)] = 0;
  std::printf("address %s, error %s\n", text, vtr::io::to_string(vtr::io::error::timed_out).data());

  vtr::io::op_table<payload, 8> ops;
  auto* s = ops.allocate();
  const vtr::io::op_id id = ops.id_of(*s);
  ops.abandon(*s);           // the caller went away; the slot waits for the completion
  (void)ops.complete(id, 0); // terminal: the slot is released
  (void)ops.complete(id, 0); // a stale duplicate is recognized and ignored
  std::printf("ops in use %zu, stale completions %llu\n", ops.in_use(),
              static_cast<unsigned long long>(ops.stats().stale_completions));
  return cancelled == 1 && ops.in_use() == 0 ? 0 : 1;
}
