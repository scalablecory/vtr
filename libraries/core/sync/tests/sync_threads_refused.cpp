// Compiled by sync_threads_refused_N (CMakeLists.txt) with -Werror: what is written wrongly
// with mailbox.hpp and workers.hpp does not compile, and says why. Case 0 compiles.
#include <array>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vtr/exec/program.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/sync/workers.hpp>

using namespace vtr;

namespace {
struct handle;
int shrink(int size) { return size / 2; }
int ask(const std::string& question) { return static_cast<int>(question.size()); }
int look_at(handle* device) { return device == nullptr; }
[[maybe_unused]] int read_text(const char* text) { return *text; }
[[maybe_unused]] int first_of(const float* samples) { return static_cast<int>(*samples); }
int total(const std::array<float, 2>& of) { return static_cast<int>(of[0] + of[1]); }
struct shop_error {};
[[maybe_unused]] task<int> fetch() { co_return 1; }
struct pinned {
  pinned() = default;
  pinned(pinned&&) = delete;
};
} // namespace

task<int> uses_all(exec::program& here, sync::workers& crew, sync::mailbox<int>& box,
                   io::cancel_token stop) {
  auto out = box.make_sender();
  int sum = co_await crew.run([] { return shrink(4); });
  const std::string text = "why?";
  sum += (co_await crew.run_with_copies(stop, ask, text)).value_or(0);
  sum += (co_await crew.run_with_copies(stop, total, std::array{1.0F, 2.0F})).value_or(0);
  sum += (co_await crew.run_with_copies(stop, look_at, nullptr)).value_or(0);
  if (!out.send(sum))
    co_return 0;
#if VTR_CASE == 1
  co_await crew.run(shrink(4));
#elif VTR_CASE == 2
  crew.run([] { return shrink(4); });
#elif VTR_CASE == 3
  co_await crew.run([] { return fetch(); });
#elif VTR_CASE == 4
  sum += co_await crew.run([&]() -> int& { return sum; });
#elif VTR_CASE == 5
  co_await crew.run([] { return pinned(); });
#elif VTR_CASE == 6
  (void)co_await crew.run_with_copies(stop, [&] { return ask(text); });
#elif VTR_CASE == 7
  (void)co_await crew.run_with_copies(
      stop, [](std::string_view view) { return view.size(); }, std::string_view(text));
#elif VTR_CASE == 8
  (void)co_await crew.run_with_copies(stop, ask, std::ref(text));
#elif VTR_CASE == 9
  (void)co_await crew.run_with_copies(stop, read_text, text.c_str());
#elif VTR_CASE == 10
  (void)co_await crew.run_with_copies(
      stop, [](io::cancel_token asked) { return asked.requested(); }, stop);
#elif VTR_CASE == 11
  (void)co_await crew.run_with_copies(stop, [](std::string& in) { in.clear(); }, text);
#elif VTR_CASE == 12
  out.send(1);
#elif VTR_CASE == 13
  if (out.try_send(1))
    ++sum;
#elif VTR_CASE == 14
  std::jthread([](auto to) { (void)to.send(1); }, out).join();
#elif VTR_CASE == 15
  exec::this_machine machine;
  sync::workers other(here.loop(), machine);
#elif VTR_CASE == 16
  sync::workers other(here.loop());
#elif VTR_CASE == 17
  box.start([] {});
#elif VTR_CASE == 18
  const float samples[2] = {1, 2}; // its copy would be its address
  sum += (co_await crew.run_with_copies(stop, first_of, samples)).value_or(0);
#elif VTR_CASE == 19
  sum += (co_await crew.run_with_copies(stop, read_text, "a literal")).value_or(0);
#elif VTR_CASE == 20
  const std::wstring wide = L"why?";
  (void)co_await crew.run_with_copies(
      stop, [](const wchar_t* at) { return *at == L'w'; }, wide.c_str());
#elif VTR_CASE == 21
  // `if (answer)` would be true for a job that failed.
  (void)co_await crew.run(
      stop, []() -> std::expected<int, shop_error> { return std::unexpected(shop_error()); });
#elif VTR_CASE == 22
  (void)co_await crew.run_with_copies(
      stop, []() -> std::expected<int, shop_error> { return std::unexpected(shop_error()); });
#elif VTR_CASE == 23
  exec::run([](auto& loop) -> task<void> {
    const sync::mailbox<int> other(loop);
    co_return;
  });
#elif VTR_CASE == 24
  exec::run([](auto& loop) -> task<void> {
    const sync::workers other(loop);
    co_return;
  });
#endif
  (void)here;
  co_return sum;
}
