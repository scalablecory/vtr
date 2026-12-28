// What a box locks and the name that opens it are given by name: in the wrong order the content
// would be lost. So are a typed password and the line that was kept for it. They are written in the
// call, or they could point at what is gone. And a cost is written with its type, or one more pair
// of braces would make it a weak one. One use per VTR_CASE, which must not compile
// (CMakeLists.txt); case 0 compiles.
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/crypto/password.hpp>

using namespace vtr;

void use(const crypto::box& box, const crypto::passphrase_box& file, std::span<std::byte> room,
         std::string_view text, random::entropy_ref& chance) {
#if VTR_CASE == 0
  (void)crypto::passphrase_box::make(text, crypto::argon2_cost{64 * 1024, 3}, chance);
  (void)crypto::passphrase_box::make(text, crypto::weak_cost{{64, 3}}, chance);
  (void)box.lock({.name = "notes", .content = text});
  (void)box.lock(room, {.name = "notes", .content = text});
  (void)file.lock({.name = "notes", .content = text});
  (void)file.lock(room, {.name = "notes", .content = text});
  constexpr crypto::argon2_cost cost{64 * 1024, 3};
  const auto line = crypto::keep_password(text, cost, chance);
  if (const auto in = crypto::check_password({.typed = text, .kept = line}, cost))
    (void)in.outdated();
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
#elif VTR_CASE == 11
  const crypto::to_lock kept{.name = "notes", .content = text};
  (void)box.lock(kept);
#elif VTR_CASE == 12
  crypto::to_lock kept{.name = "notes", .content = text};
  (void)file.lock(room, kept);
#elif VTR_CASE == 13
  (void)crypto::passphrase_box::make(text, {{{64, 3}}}, chance);
#elif VTR_CASE == 14
  (void)crypto::passphrase_box::make(text, {{{{64, 3}}}}, chance);
#elif VTR_CASE == 15
  // What was typed in the place of what was kept: whoever knows the line would get in.
  (void)crypto::check_password(text, "kept", crypto::argon2_cost{64 * 1024, 3});
#elif VTR_CASE == 16
  (void)crypto::check_password({text, "kept"}, crypto::argon2_cost{64 * 1024, 3});
#elif VTR_CASE == 17
  (void)crypto::check_password({.typed = text}, crypto::argon2_cost{64 * 1024, 3});
#elif VTR_CASE == 18
  (void)crypto::check_password({.kept = text}, crypto::argon2_cost{64 * 1024, 3});
#elif VTR_CASE == 19
  const crypto::login kept{.typed = text, .kept = text};
  (void)crypto::check_password(kept, crypto::argon2_cost{64 * 1024, 3});
#elif VTR_CASE == 20
  (void)crypto::keep_password(text, {{{64, 3}}}, chance);
#elif VTR_CASE == 21
  // The answer is no number, and is not kept in a bool by accident.
  const bool in = crypto::check_password({.typed = text, .kept = text}, crypto::argon2_cost{});
  (void)in;
#endif
}
