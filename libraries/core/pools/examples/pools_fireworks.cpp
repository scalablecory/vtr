// Fireworks: a pool of rockets, each made when it is lit and gone when it has burst.
#include <cstdio>
#include <vector>
#include <vtr/pools/object_pool.hpp>

// guide: rockets
struct rocket {
  int number;
  int height = 0;
  explicit rocket(int n) : number(n) {}
  ~rocket() { std::printf("rocket %d bursts at %d m\n", number, height); }
  rocket(const rocket&) = delete;
  rocket& operator=(const rocket&) = delete;
};

int main() {
  vtr::object_pool<rocket> rockets; // must be gone last, so it comes first
  std::vector<vtr::pool_ptr<rocket>> sky;

  for (int second = 1; second <= 4; ++second) {
    if (second <= 2)
      if (auto lit = rockets.acquire(second)) // an empty one: no more memory
        sky.push_back(std::move(lit));
    for (auto& r : sky)
      r->height += 50 * r->number;
    std::erase_if(sky, [](const auto& r) { return r->height >= 150; });
  }
  std::printf("in the air: %d\n", static_cast<int>(rockets.live()));
}
// guide: end
