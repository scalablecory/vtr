// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// A folder of downloads: a picture that was cut short is fetched again, and a file that is
// no picture gets an icon. And a chat server that sends away whoever is quiet for a minute.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>

namespace png {

enum class error : std::uint8_t { not_png = 1, cut_short };
constexpr vtr::error_list<error, 2> errors_of(error) noexcept {
  return {"png", {{error::not_png, "not a PNG file"}, {error::cut_short, "the file is cut short"}}};
}

struct size {
  unsigned width, height;
};

size read_size(std::span<const std::byte> file) {
  if (file.size() >= 4 && vtr::load_be32(file, 0) != 0x89504e47)
    vtr::raise<vtr::malformed_data>(error::not_png);
  if (file.size() < 24)
    vtr::raise<vtr::malformed_data>(error::cut_short);
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

} // namespace png

void show(const char* name, std::string_view file) {
  try {
    const auto [width, height] = png::read_size(std::as_bytes(std::span(file)));
    std::printf("%s: %u x %u\n", name, width, height);
  } catch (const vtr::malformed_data& e) {
    std::printf("%s: %s, %s\n", name, e.what(),
                e.is(png::error::cut_short) ? "fetching it again" : "showing an icon");
  }
}

// In the order in which they were last heard. A session that ends leaves the list.
struct session : vtr::auto_unlink_hook {
  const char* name;
  int heard = 0; // when, in seconds
  explicit session(const char* n) : name(n) {}
};

class lobby {
public:
  void heard(session& s, int now) {
    if (s.linked())
      quietest_first_.erase(s);
    s.heard = now;
    quietest_first_.push_back(s);
  }
  void send_away_the_quiet(int now) {
    for (session& s : quietest_first_) {
      if (now - s.heard < 60)
        break;
      std::printf("%3d s: %s was quiet for a minute\n", now, s.name);
      quietest_first_.erase(s); // the loop goes on from the next
    }
  }
  void show(int now) const {
    std::printf("%3d s:", now);
    for (const session& s : quietest_first_)
      std::printf(" %s", s.name);
    std::printf("\n");
  }

private:
  vtr::intrusive_list<session> quietest_first_;
};

int main() {
  using namespace std::string_view_literals;
  show("cat.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0\x08\2\0\0\0"sv);
  show("notes.txt", "Milk, eggs, and a birthday present for Ada."sv);
  show("half.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0"sv);

  lobby room;
  session ada("Ada"), grace("Grace"), linus("Linus");
  room.heard(ada, 0);
  room.heard(grace, 10);
  room.heard(linus, 20);
  room.heard(ada, 45);
  {
    session guest("a guest");
    room.heard(guest, 50);
    room.show(50);
  } // the guest hangs up, and is in no list any more
  session twin = ada; // the same name, and in no list
  room.show(50);
  room.send_away_the_quiet(75);
  room.show(75);
  std::printf("the twin is in a list: %s\n", twin.linked() ? "yes" : "no");
}
