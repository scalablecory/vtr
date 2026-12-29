// The shop's cold sessions: those that no cache can have, each used once (contract.md). Which is
// the next one lies in a file beside the database, which ../database.py makes new with each copy of
// the data. Every run counts it up there, so no person has to know it, two runs at once take
// different ones, and one that is broken off has used no more than the file says.
#pragma once

#include <cstdint>
#include <string>

namespace load {

// The file's whole content: COLD_FILE in ../database.py. `next` changes only by std::atomic_ref.
struct cold_line {
  std::uint32_t next = 1;
  std::uint32_t last = 200'000;
};
static_assert(sizeof(cold_line) == 8);

// In how many of 100 requests one goes along.
inline constexpr std::uint32_t cold_in_100 = 5;

// The file, mapped into this process.
class cold_file {
public:
  // Throws: std::runtime_error, with a line for the person, when it is none, or cannot be written.
  explicit cold_file(const std::string& name);
  cold_file(const cold_file&) = delete;
  cold_file& operator=(const cold_file&) = delete;
  ~cold_file();

  [[nodiscard]] cold_line& line() const noexcept { return *line_; }

private:
  cold_line* line_ = nullptr;
};

} // namespace load
