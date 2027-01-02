// Freestanding link probe (all supported freestanding profiles). Includes every portable library's
// and driver's public headers under the freestanding flags, and the build links every compiled
// (non-header-only) portable library and driver in whole (--whole-archive) against the selected
// platform runtime. A library that needs a runtime symbol the platform does not provide
// (memchr, std::terminate, __udivti3, ...) fails this link in its own phase instead of when
// an application first links it.
//
// Limit: header-only code is compiled here but only instantiated where an application uses
// it, so templates can still pull in missing symbols later. Libraries with sources get the
// full check. It also throws and catches once, through the in-tree C++ runtime.
// Whole-archive includes throw-trace's optional capture, so this image selects its
// wrap interface too. freestanding_link_probe_no_gc proves that an unused undefined
// reference fails this selected link; tests/freestanding/mutations.json restores GC.
#include <bit>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <expected>
#include <new>
#include <typeinfo>

#include <vtr/acpi/acpi.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_process/serial.hpp>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/contour/dynamics.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/question_stream.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ethernet/frame.hpp>
#include <vtr/ethernet/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/server.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/pieces.hpp>
#include <vtr/ip/reassembler.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/phy/link_follower.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/signal_filter/section.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/tcp/limited_connection.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/terminal.hpp>
#include <vtr/time/time.hpp>
#include <vtr/time/timer_heap.hpp>
#include <vtr/udp/packet.hpp>
#include <vtr/udp/udp.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>
#include <vtr/wav/wav.hpp>

#if __STDC_HOSTED__
#error "link probe must be compiled freestanding"
#endif

// Header-only classes with coroutines: every member is compiled, and links what it calls.
template class vtr::net::basic_leased_address<>;
template class vtr::net::basic_any_address<>;
template class vtr::net::basic_any_address6<>;
template class vtr::net::machine_name<1>;
template class vtr::net::basic_service_browser<>;
template class vtr::net::basic_lone_service_browser<>;

namespace {
// Exceptions and RTTI through the in-tree runtime (libraries/core/unwind and cxxabi, which
// every image links): a standard exception thrown through a pointer, so the compiler
// keeps the landing pad, and caught by its base.
[[gnu::noinline]] void throw_bad_alloc() { throw std::bad_alloc(); }
void (*volatile throw_fn)() = &throw_bad_alloc;

int throws_and_catches() {
  try {
    throw_fn();
  } catch (const std::exception& e) {
    return typeid(e) == typeid(std::bad_alloc) ? 0 : 21;
  }
  return 22;
}

// A theme worked out by this target's compiler, and the same color arithmetic at run time.
namespace theme = vtr::theme;
constexpr auto look = theme::from(0x6d28d9).third();
constexpr theme::checked<look, theme::dark> night;
static_assert(night[theme::roles::third] == theme::hex(0x2ad227));
bool colors_agree() {
  constexpr theme::hex ground = night[theme::roles::ground];
  constexpr theme::hex readable = theme::readable(0x6d28d9, ground);
  constexpr int in_a_terminal = theme::terminal256(readable);
  volatile std::uint32_t brand = 0x6d28d9;
  const theme::hex now = theme::readable(std::uint32_t{brand}, ground);
  return ground == theme::hex(0x0e0d14) && now == readable &&
         theme::terminal256(now) == in_a_terminal;
}

// An MDIO bus where nobody answers.
struct empty_bus {
  std::expected<std::uint16_t, vtr::phy::mdio_error> read(std::uint8_t, std::uint8_t) {
    return std::uint16_t{0xffff};
  }
  std::expected<void, vtr::phy::mdio_error> write(std::uint8_t, std::uint8_t, std::uint16_t) {
    return {};
  }
};

// The header-only calls of decision 0240, which no image makes otherwise: a datagram through a
// resolver, a frame, the reassembler and back, a connection that is closed, and a PHY's link.
int network_calls() {
  using namespace vtr;
  constexpr io::ipv4_endpoint from{io::ipv4_address::from_octets(192, 168, 1, 7), 40000},
      to{io::ipv4_address::from_octets(192, 168, 1, 20), 514};
  constexpr io::mac_address mine{{2, 0, 0, 0, 0, 7}}, theirs{{2, 0, 0, 0, 0, 20}};
  static std::array<std::byte, 128> room, frame;
  static ethernet::resolver<4> neighbors(
      mine, {.address = from.address(), .prefix_length = 24, .gateway = {}});
  const time::instant now{};
  if (neighbors.find(to.address(), now).answer != ethernet::answer::wait ||
      !neighbors.next_output(frame, now))
    return 24;
  neighbors.learn({ethernet::arp_op::reply, theirs, to.address(), mine, from.address()}, now);
  const auto way = neighbors.find(to.address(), now);
  const auto packet = udp::write_packet(room, from, to, "it is warm");
  if (!packet || way.answer != ethernet::answer::send ||
      !ethernet::write_frame(frame, {way.mac, mine, ethernet::type_ipv4}, *packet))
    return 24;
  static ip::reassembler<1, 256> pieces;
  bool heard = false;
  for (const std::span<std::byte> piece : ip::pieces_of(*packet, 1500, 1)) {
    const auto outer = ip::parse(piece, ip::verify::yes);
    const auto whole = outer ? pieces.add(*outer, now) : std::nullopt;
    heard = whole && udp::parse(*whole, ip::verify::yes);
  }
  if (!heard)
    return 25;
  static std::array<std::byte, 128> sends;
  // Not static: both have destructors, and an image has no `atexit`.
  vtr::fixed_buffer_pool<256, 2> received;
  tcp::limited_connection connection;
  connection.reset(received, sends, {});
  connection.open_active(random::key{1, 2}, from, to, now); // this key is for a probe alone
  connection.close(now, time::seconds(1));
  empty_bus bus;
  phy::link_follower port(phy::c22_phy(bus, 3));
  return port.poll(now) || port.trouble() != phy::error::absent ? 26 : 0;
}

// A network in which a printer said once what it is.
struct quiet_network {
  vtr::exec::executor* loop;
  std::span<const std::byte> said;
};
} // namespace

template <>
struct vtr::net::service_source<quiet_network> {
  static exec::executor& loop(quiet_network& net) noexcept { return *net.loop; }
  static random::key key(quiet_network&) noexcept { return {1, 2}; } // for a probe alone
  template <class Browser>
  static task<void> listen(Browser& browser, quiet_network& net, link_choice,
                           io::cancel_token stop) {
    const auto printer = io::ipv4_address::from_octets(192, 168, 1, 7);
    link_info link;
    link.number = 1;
    link.ipv4 = io::ipv4_address::from_octets(192, 168, 1, 20);
    link.ipv4_prefix = 24;
    const std::size_t at = browser.book().open(link, net.loop->now());
    browser.book().heard(at, net.said, io::ipv6_address::mapped(printer), net.loop->now());
    browser.has_news();
    (void)co_await net.loop->sleep_for(time::seconds(60), stop);
    browser.book().close(at, net.loop->now());
  }
};

namespace {
// A program with a net::service_browser, until its first news.
vtr::task<void> hears_of(vtr::net::service_browser& printers, bool& is_laser,
                         vtr::io::cancel_source& stop) {
  const auto news = co_await printers.next(vtr::time::seconds(5), stop.token());
  is_laser = news && news->address.port() == 631 && std::string_view(news->name) == "Laser";
  stop.request_cancel();
}
vtr::task<int> looks_for_a_printer(quiet_network& net) {
  vtr::net::service_browser printers(net, "_ipp._tcp");
  vtr::io::cancel_source stop;
  bool is_laser = false;
  co_await vtr::exec::when_all(stop, hears_of(printers, is_laser, stop),
                               printers.run(stop.token()));
  co_return is_laser ? 0 : 27;
}

// What such a program calls, with one printer.
int browsing_calls() {
  using namespace vtr;
  static std::array<std::byte, 512> message;
  dns::name type, name, host;
  type.assign("_ipp._tcp.local");
  name.assign("Laser._ipp._tcp.local");
  host.assign("laser.local");
  std::array<std::byte, 64> place{std::byte{0}, std::byte{0}, std::byte{0},
                                  std::byte{0}, std::byte{2}, std::byte{0x77}}; // port 631
  std::memcpy(place.data() + 6, host.bytes, host.size);
  constexpr std::array address{std::byte{192}, std::byte{168}, std::byte{1}, std::byte{7}};
  constexpr std::array no_text{std::byte{0}};
  dns::writer w(message);
  w.write_header({0, 0x8400, 0, 4, 0, 0});
  w.write_record(type, dns::type_ptr, dns::class_in, 120,
                 std::as_bytes(std::span(name.bytes, name.size)));
  w.write_record(name, dns::type_srv, dns::class_in, 120, std::span(place).first(6 + host.size));
  w.write_record(name, dns::type_txt, dns::class_in, 120, no_text);
  w.write_record(host, dns::type_a, dns::class_in, 120, address);
  platform::clock clock;
  exec::executor loop{time::clock_ref(clock)};
  quiet_network net{&loop, std::span(message).first(w.size())};
  return exec::run(loop, looks_for_a_printer(net));
}

// One question over a stream, which the server cannot read: it sends the header back.
int stream_calls() {
  using namespace vtr;
  static std::array<std::byte, 2048> incoming, outgoing;
  random::generator random(random::key{1, 2});
  dns::question_stream line(incoming, dns::carrier::encrypted, random);
  dns::stream_question www("www.example.com", dns::type_aaaa);
  line.ask(www);
  if (line.to_send(outgoing).size() != 2 + 128)
    return 28;
  outgoing[1] = std::byte{12};               // its length
  outgoing[4] = std::byte{0x81};             // an answer
  outgoing[5] = std::byte{0x81};             // a format error
  outgoing[7] = outgoing[13] = std::byte{0}; // no question, no OPT record
  std::memcpy(line.space().data(), outgoing.data(), 14);
  const bool said = line.received(14) && www.answer();
  return said && www.answer()->code == dns::rcode::format_error ? 0 : 29;
}
} // namespace

int vtr::platform::app_main() noexcept {
  if (const int failed = throws_and_catches(); failed != 0)
    return failed;
  if (const int failed = network_calls(); failed != 0)
    return failed;
  if (const int failed = browsing_calls(); failed != 0)
    return failed;
  if (const int failed = stream_calls(); failed != 0)
    return failed;
  // Exercise the header-only kernel at runtime too: inclusion alone cannot prove
  // its expected/error and floating arithmetic paths link on constrained targets.
  volatile double input = .25;
  signal_filter::section_state state{};
  const auto sample = signal_filter::advance({.5, .25, 0, -.25, 0}, state, input);
  if (!sample || *sample != .125 || state.z1 != .09375)
    return 1;
  volatile double rate = 48000;
  auto coefficients = contour::prepare(rate);
  auto band = filter_design::peaking(rate, 1000, .7, 3);
  if (!coefficients || !band)
    return 2;
  std::array<std::byte, 80> header{};
  auto header_size = wav::write_header({wav::format::pcm_s16, 1, 48000}, 1, header);
  wav::reader reader;
  if (!header_size || !reader.feed(std::span(header).first(*header_size)) || !reader.ready())
    return 3;
  std::array<std::byte, 4> bytes{std::byte{0}, std::byte{64}};
  std::array<float, 1> decoded{}, output{};
  if (!audio_sample::decode(wav::format::pcm_s16, std::span(bytes).first(2), decoded) ||
      decoded[0] != .5f)
    return 4;
  std::array<signal_filter::section_state, 4> states{};
  std::array<double, 1> work{};
  audio_process::cascade filter;
  if (!filter.bind(*coefficients, 1, {states, work}) ||
      filter.process(decoded, output).produced != 1 ||
      !audio_sample::encode(wav::format::float32, output, bytes))
    return 5;
  filter.unbind(); // Release exclusive frame/state views before the next composition.
  audio_dynamics::config dyn_config;
  dyn_config.amount = 1;
  dyn_config.curve.threshold_db = -120;
  auto plan = audio_dynamics::prepare(rate, dyn_config);
  if (!plan)
    return 6;
  std::array<signal_filter::section_state, 1> dyn_state{};
  std::array<audio_dynamics::group_state, 1> dyn_group{};
  std::array<audio_dynamics::group_geometry, 1> dyn_links{};
  std::array<double, 1> dyn_band{}, dyn_energy{};
  audio_dynamics::processor dyn;
  if (!dyn.bind(*plan, {1}, {dyn_state, dyn_group, dyn_links, dyn_band, dyn_energy}))
    return 7;
  contour::dynamic_cascade dynamic;
  if (!dynamic.bind(*coefficients, 1, {states, work}, .7, 1, {&dyn}) ||
      dynamic.process(decoded, output).produced != 1)
    return 8;
  dynamic.unbind();
  std::array<signal_filter::section_state, 1> second_state{};
  std::array<audio_dynamics::group_state, 1> second_group{};
  std::array<audio_dynamics::group_geometry, 1> second_links{};
  std::array<double, 1> second_band{}, second_energy{};
  audio_dynamics::processor second;
  if (!second.bind(*plan, {1},
                   {second_state, second_group, second_links, second_band, second_energy}))
    return 9;
  audio_process::serial_stage<contour::dynamics_stage, 2> wet{
      std::array{contour::dynamics_stage{&dyn}, contour::dynamics_stage{&second}}};
  audio_process::basic_cascade<decltype(wet)> serial;
  if (!serial.bind(*coefficients, 1, {states, work}, .7, 1, wet) || !dyn.set_controls({.5, .9}) ||
      serial.process(decoded, output).produced != 1)
    return 10;
  serial.unbind();
  using transition_bank = audio_process::basic_cascade<audio_process::no_stage, double>;
  transition_bank a, b;
  std::array<signal_filter::section_state, 4> target_states{};
  std::array<double, 1> target_work{}, source_frame{}, target_frame{};
  if (!a.bind(*coefficients, 1, {states, work}) ||
      !b.bind(*coefficients, 1, {target_states, target_work}, 1, .5))
    return 11;
  audio_transition::processor<transition_bank> transition;
  if (!transition.bind(a, 1, {source_frame, target_frame}) || !transition.transition_to(b, {4, 2}))
    return 12;
  const std::array<float, 6> transition_input{.25f, .5f, .25f, .5f, .25f, .5f};
  std::array<float, 6> transition_output{};
  if (transition.process(transition_input, transition_output).produced != 6 ||
      transition.active_bank() != &b)
    return 13;
  std::array<audio_meter::channel_state, 1> meter_states{};
  audio_meter::processor meter;
  if (!meter.bind(1, meter_states))
    return 14;
  for (float meter_sample : transition_output)
    if (!meter.process(std::span(&meter_sample, 1)))
      return 15;
  const auto reading = meter.read(0);
  if (!reading || reading->count != 6 || reading->rms <= 0)
    return 16;
  // The peripheral concepts (decision 0088): a simulated GPIO bank, and the checks and
  // arithmetic the SPI, I2C, I2S and PWM controllers share.
  gpio::sim::bank<4> pins;
  auto led = pins.take_output<1>(false);
  if (!led)
    return 17;
  led->write(true);
  if (!pins.level(1) || pins.take_output<1>(false).error() != gpio::error::in_use)
    return 18;
  auto button = pins.take_input<2>(gpio::pull::down);
  if (!button)
    return 18;
  auto pressed = button->wait_level(true);
  if (pressed.await_ready())
    return 18;
  pressed.await_suspend(std::noop_coroutine());
  pins.drive(2, true);
  if (!pins.poll() || !pressed.await_resume())
    return 18;
  const auto spi_message = spi::message::write_read(2, 2);
  if (!spi::check({}, 4, spi_message) || !i2c::address::seven(0x48).valid())
    return 19;
  std::array<std::byte, 4> sample_bytes{};
  i2s::store_sample(sample_bytes, 0, 24, -5);
  volatile std::uint32_t pwm_clock = 19'200'000;
  const auto pwm_wave =
      pwm::quantize({1'000'000, 250'000, pwm::polarity::normal, true}, pwm_clock, 2, 0xffff'ffff);
  if (i2s::load_sample(sample_bytes, 0, 24) != -5 || !pwm_wave || pwm_wave->period_ns != 1'000'000)
    return 20;
  // The square root at run time, by instruction or by integer root as the target has it,
  // links without a libm and gives constant evaluation's result.
  volatile double two = 2;
  if (fmath::sqrt(two) != std::bit_cast<double>(std::uint64_t{0x3ff6a09e667f3bcd}))
    return 23;
  if (!colors_agree())
    return 27;
  // An object of all cores, which no thread library is behind here.
  static sync::guarded<int> shared{27};
  shared.with([](int& it) { ++it; });
  if (shared.with([](const int& it) { return it; }) != 28)
    return 28;
  platform::print("freestanding link probe ok\n");
  return 0;
}
