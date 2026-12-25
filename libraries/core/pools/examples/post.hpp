// Writes letters into envelopes from any pool, for three of the examples.
#pragma once

#include <deque>
#include <string_view>
#include <utility>
#include <vtr/pools/buffer_pool.hpp>

// guide: write
// Puts a letter into the mailbox. false: there is no envelope, or the text is too long.
inline bool write_letter(vtr::buffer_pool& envelopes, std::deque<vtr::lease>& mailbox,
                         std::string_view text) {
  if (text.size() > envelopes.buffer_size())
    return false;
  vtr::lease letter = envelopes.try_acquire();
  if (!letter)
    return false;
  letter.append(text);
  mailbox.push_back(std::move(letter));
  return true;
}
// guide: end
