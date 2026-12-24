// A playlist whose songs are blocks of whatever memory it is given: allocators_playlist.cpp
// and allocators_playlist_test.cpp share it.
#pragma once

#include <cstdio>
#include <vtr/allocators/pool.hpp>

// guide: playlist
template <vtr::alloc::allocator Memory = vtr::alloc::default_pool>
class playlist {
public:
  explicit playlist(Memory& memory) : memory_(memory) {}
  playlist(const playlist&) = delete;
  ~playlist() {
    while (song* first = first_) {
      first_ = first->next;
      vtr::alloc::destroy(memory_, first);
    }
  }

  // False when there is no memory for it; the playlist is then as it was.
  bool add(const char* title) {
    song* added = vtr::alloc::create<song>(memory_, title);
    if (!added)
      return false;
    *end_ = added;
    end_ = &added->next;
    return true;
  }
  void show() const {
    for (const song* s = first_; s; s = s->next)
      std::printf("  %s\n", s->title);
  }

private:
  struct song {
    const char* title;
    song* next = nullptr;
    explicit song(const char* t) : title(t) {}
  };
  Memory& memory_;
  song* first_ = nullptr;
  song** end_ = &first_;
};
// guide: end
