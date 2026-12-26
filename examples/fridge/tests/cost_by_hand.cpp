// What a report takes on the parts of net::machine put together without it (cost.hpp): the card,
// the stack, an address of each family and a resolver. Nobody here watches the cable, waits for
// the address, says what is wrong, gives the address back, or reaches the machine from itself.
#include "cost.hpp"

#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine.hpp> // machine_config's limits, for the same stack
#include <vtr/net_config/resolver.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>

using namespace vtr;

namespace {

class by_hand {
public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = net::tcp6_stream;
  using listener_type = net::tcp6_listener;
  using socket_type = net::udp6_socket;
  using resolver_type = net::resolver<net::leased_address, net::any_address6>;

  explicit by_hand(measured_board& on)
      : board_(&on), card_(on.make_card(frames_)), settings_(settings(on, card_)),
        stack_(settings_, net::machine_config{}.all_limits(),
               net::ipv6_config{.stable_secret = random::make_key(on.entropy()),
                                .reassembly = frames_},
               time::clock_ref(on.loop()), frames_, buffers_.pools()),
        four_(stack_, on.loop(), {.seed = random::make_key(on.entropy()), .hostname = "fridge-3"}),
        six_(stack_, on.loop(), {.seed = random::make_key(on.entropy())}) {
    net::attach_device(stack_, card_);
    loop().spawn(net::receive_loop(stack_, card_, frames_, stop_.token()));
    loop().spawn(four_.run(stop_.token()));
    loop().spawn(six_.run(stop_.token()));
  }

  exec::executor& loop() noexcept { return board_->loop(); }
  platform::entropy& entropy() noexcept { return board_->entropy(); }
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    co_return co_await stack_.tcp6_connect(to, stop);
  }
  listener_type listen(const io::ipv6_endpoint& at) { return stack_.tcp6_listen(at.port()); }
  socket_type bind(const io::ipv6_endpoint& at) { return stack_.udp6_bind(at.port()); }
  resolver_type resolver() {
    return resolver_type(stack_, loop(), {.seed = random::make_key(entropy())}, four_, six_);
  }
  [[nodiscard]] bool has_address() const noexcept { return !four_.now().address.is_any(); }
  bool poll() noexcept {
    bool some = board_->poll();
    some |= card_.poll();
    some |= stack_.poll();
    return some;
  }
  void wait(time::instant until) noexcept {
    board_->wait(std::min({until, stack_.next_deadline(), card_.next_deadline()}));
  }

private:
  static net::stack_config settings(measured_board& on, measured_board::card_type& card) {
    on.start(card);
    return {.secret = random::make_key(on.entropy()), .mac = card.mac(), .tcp = {.nodelay = true}};
  }

  measured_board* board_;
  paged_buffer_pool<> frames_{2048};
  measured_board::card_type card_;
  net::stack_config settings_;
  net::tcp_buffer_pools<> buffers_{settings_};
  net::protocol_stack<net::stack_protocols{.ipv6 = true}> stack_;
  net::leased_address four_;
  net::any_address6 six_;
  io::cancel_source stop_;
};

task<void> weigh_and_tell(by_hand& net, measured_board& pc, unsigned before, bool& over) {
  co_await weigh(net, pc, before, [&net] { return net.has_address(); });
  over = true;
}

} // namespace

int platform::app_main() noexcept try {
  const unsigned before = pages_now();
  static measured_board pc;
  static by_hand net(pc);
  print("cost: the object is %u bytes\n", static_cast<unsigned>(sizeof(net)));
  bool over = false;
  net.loop().spawn(weigh_and_tell(net, pc, before, over));
  exec::event_loop(net.loop(), [&] { return over; }, net);
  print("cost: done\n");
  return 0;
} catch (const failure& e) {
  print("%s\n", e.what());
  return 1;
}
