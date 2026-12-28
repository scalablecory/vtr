// What a box locks and the name that opens it are given by name: in the wrong order the content
// would be lost. One use per VTR_CASE, which must not compile (CMakeLists.txt); case 0 compiles.
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/passphrase_box.hpp>

using namespace vtr;

void use(const crypto::box& box, const crypto::passphrase_box& file, std::span<std::byte> room,
         std::string_view text) {
#if VTR_CASE == 0
  (void)box.lock({.name = "notes", .content = text});
  (void)box.lock(room, {.name = "notes", .content = text});
  (void)file.lock({.name = "notes", .content = text});
  (void)file.lock(room, {.name = "notes", .content = text});
#elif VTR_CASE == 1
  (void)box.lock(text, "notes");
#elif VTR_CASE == 2
  (void)box.lock({text, "notes"});
#elif VTR_CASE == 3
  (void)box.lock({{}, text, "notes"});
#elif VTR_CASE == 4
  (void)box.lock({.content = text});
#elif VTR_CASE == 5
  (void)box.lock({.name = "notes"});
#elif VTR_CASE == 6
  (void)box.lock(room, text, "notes");
#elif VTR_CASE == 7
  (void)box.lock(room, {text, "notes"});
#elif VTR_CASE == 8
  (void)file.lock(text, "notes");
#elif VTR_CASE == 9
  (void)file.lock({text, "notes"});
#elif VTR_CASE == 10
  (void)file.lock(room, text, "notes");
#endif
}
