// A chat server sends away whoever has said nothing for a minute. The sessions are kept in
// the order in which they were last heard, by links inside the sessions themselves.
#include <cstdio>
#include <vtr/core/intrusive.hpp>

// guide: session
struct session : vtr::list_hook {
  const char* name;
  int heard = 0; // when, in seconds

  explicit session(const char* n) : name(n) {}
  session(const session&) = delete; // a copy would have the links of the original
  session& operator=(const session&) = delete;
  ~session() {
    if (linked())
      vtr::intrusive_list<session>::erase(*this);
  }
};
// guide: end

// guide: lobby
class lobby {
public:
  void heard(session& s, int now) {
    if (s.linked())
      quietest_first_.erase(s);
    s.heard = now;
    quietest_first_.push_back(s);
  }
  void send_away_the_quiet(int now) {
    while (!quietest_first_.empty() && now - quietest_first_.front().heard >= 60)
      std::printf("%3d s: %s was quiet for a minute\n", now, quietest_first_.pop_front()->name);
  }
  void show(int now) {
    std::printf("%3d s:", now);
    quietest_first_.for_each([](session& s) { std::printf(" %s", s.name); });
    std::printf("\n");
  }

private:
  vtr::intrusive_list<session> quietest_first_;
};
// guide: end

int main() {
  // guide: evening
  lobby room;
  session ada("Ada"), grace("Grace"), linus("Linus");
  room.heard(ada, 0);
  room.heard(grace, 10);
  room.heard(linus, 20);
  room.heard(ada, 45);
  room.show(45);
  {
    session guest("a guest");
    room.heard(guest, 50);
  } // the guest hangs up, and is in no list any more
  room.show(50);
  room.send_away_the_quiet(75);
  room.show(75);
  // guide: end
}
