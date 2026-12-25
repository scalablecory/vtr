// A camera has memory for three pictures. Whoever has a picture gives its memory back by
// letting go of it, and the camera can then take another.
#include <cstdio>
#include <cstring>
#include <vector>
#include <vtr/buffer/lease.hpp>

// guide: camera
class camera {
public:
  camera() = default;
  camera(const camera&) = delete; // the pictures point into this one

  // The next picture, or a lease without memory while all three are in use.
  vtr::lease take() {
    for (slot& s : slots_) {
      if (s.in_use)
        continue;
      s.in_use = true;
      vtr::lease picture = vtr::lease::lend(s.pixels, s); // calls s.give_back() when it ends
      std::memset(picture.append(sizeof s.pixels).data(), ++taken_, sizeof s.pixels);
      return picture;
    }
    return {};
  }

private:
  struct slot {
    bool in_use = false;
    alignas(64) std::byte pixels[320 * 240];
    void give_back() noexcept { in_use = false; }
  };
  slot slots_[3];
  int taken_ = 0;
};
// guide: end

// guide: use
camera door;

int main() {
  std::vector<vtr::lease> to_save;
  for (int second = 1; second <= 6; ++second) {
    if (vtr::lease picture = door.take()) {
      std::printf("second %d: picture %d\n", second, std::to_integer<int>(picture.bytes()[0]));
      if (second != 2) // nobody at the door in the second one: it goes back here
        to_save.push_back(std::move(picture));
    } else {
      std::printf("second %d: no memory, %zu pictures wait\n", second, to_save.size());
      to_save.clear(); // saved: the camera has its memory back
    }
  }
}
// guide: end
