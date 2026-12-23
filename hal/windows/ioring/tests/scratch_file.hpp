// What the I/O ring tests need of Windows: files of their own, and pipes, whose reads stay
// under way for as long as the test wants (a disk always answers).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace vtr::ioring::testing {

// A file of `bytes` zero bytes in `folder`, or in a folder of the tests' own under the
// user's temporary one, removed at the end; and what another program would do to it.
class scratch_file {
public:
  explicit scratch_file(std::uint64_t bytes, const std::string& folder = {});
  scratch_file(const scratch_file&) = delete;
  scratch_file& operator=(const scratch_file&) = delete;
  ~scratch_file();
  [[nodiscard]] const char* path() const noexcept { return path_.c_str(); }
  void resize(std::uint64_t bytes);
  [[nodiscard]] int byte_at(std::uint64_t offset) const; // -1: none there
  void put(std::uint64_t offset, std::string_view bytes);
  // Whether the parts never written take no room on the disk (a sparse file). False again
  // only while the file is empty.
  void set_sparse(bool sparse);

private:
  std::string folder_; // removed with the file; empty when it is not the tests' own
  std::string path_;
};

// The folder of this program when it was started over the network, as from WSL's file
// system; empty when not.
std::string network_folder();
// A file of the user's own on a volume that Windows calls write-protected: this program, by
// way of the read-only mount that WSLg keeps of WSL's file system. Empty when there is none.
std::string write_protected_file();

// A pipe: `reader` is a handle for a ring, whoever owns it closes it.
class pipe {
public:
  pipe();
  pipe(const pipe&) = delete;
  pipe& operator=(const pipe&) = delete;
  ~pipe();
  void* reader = nullptr;
  // Puts bytes in the pipe; false when no reader is left.
  bool put(std::string_view bytes);

private:
  void* writer_ = nullptr;
};

// The handles this process has open.
unsigned open_handles();

} // namespace vtr::ioring::testing
