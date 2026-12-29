// What a server says of a certificate and a key that it was given. In a file of its own, so that a
// server which makes its own links nothing of it.
#include <vtr/web/detail/given_identity.hpp>

#include <algorithm>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/net/secret_file_error.hpp>
#include <vtr/web/detail/kept_file.hpp>
#include <vtr/web/https_error.hpp>
#include <vtr/x509/der.hpp>

namespace vtr::web::detail {

namespace {

// Year, month and day with "-" between them, in UTC.
void add_date(line& out, std::int64_t at) noexcept {
  const auto first_of = [](std::int64_t year, unsigned month) {
    return x509::der::days_from_civil(static_cast<int>(year), month, 1);
  };
  const std::int64_t days = (at - ((at % 86400) + 86400) % 86400) / 86400;
  std::int64_t year = 1970 + days / 366;
  while (first_of(year + 1, 1) <= days)
    ++year;
  unsigned month = 1;
  while (month < 12 && first_of(year, month + 1) <= days)
    ++month;
  const auto two = [&](std::uint64_t number) { out << (number < 10 ? "-0" : "-") << number; };
  out << static_cast<std::uint64_t>(year);
  two(month);
  two(static_cast<std::uint64_t>(days - first_of(year, month) + 1));
}

// For whom it is, by its first name, and until which day.
line certified_line(const x509::certificate& leaf) noexcept {
  line out;
  std::uint64_t names = 0;
  std::string_view first;
  for (const std::string_view name : leaf.dns_names())
    if (names++ == 0)
      first = name;
  out << "its certificate is for ";
  if (names == 0)
    out << "no host name";
  else
    out << first.substr(0, most_of_a_path);
  if (names > 1)
    out << " and " << names - 1 << (names == 2 ? " more name" : " more names");
  out << ", until ";
  add_date(out, leaf.not_after);
  return out;
}

// Of a certificate that should have been renewed by now. certbot does it when a third of its days
// is left, or half of them for one of a few days: at a quarter it has tried for a while. Three
// weeks are enough for one that a person renews.
void tell_old(const x509::certificate& leaf, std::int64_t now, line_taker tell) noexcept {
  constexpr std::int64_t day = 86400;
  const std::int64_t left = leaf.not_after - now;
  if (left >= std::min((leaf.not_after - leaf.not_before) / 4, 21 * day))
    return;
  line out;
  out << "it ends in less than ";
  if (left < day)
    out << "a day";
  else
    out << static_cast<std::uint64_t>(left / day + 1) << " days";
  out << ": a new one should be here by now, so look why it is not";
  tell(out.view());
}

// Where this program may not go. certbot's own folder is such a place.
constexpr std::string_view own_copy =
    "certbot's files are for root alone: give this program a copy of both. web-server's guide has "
    "a script for that, under \"Copy certbot's files for the server\"";

void tell_wrong(const named_text& in, std::size_t at, std::string_view why, line_taker tell) {
  line out;
  out << in.name.substr(0, most_of_a_path) << ", line " << at << ": " << why;
  tell(out.view());
}

} // namespace

void given_identity::take(const named_text& chain, const named_text& key,
                          std::span<const std::string_view> names, std::optional<std::int64_t> now,
                          line_taker tell) {
  using x509_crypto::credentials_refusal;
  using x509_crypto::judged_at;
  const auto taken =
      given_.read(chain.text, key.text,
                  now ? std::optional(judged_at::seconds_since_1970(*now)) : std::nullopt);
  if (!taken) {
    const auto& why = taken.error();
    if (why.why == credentials_refusal::ended) {
      line out;
      out << chain.name.substr(0, most_of_a_path) << ": this certificate ended on ";
      add_date(out, why.last_second);
      out << ", so nobody would believe it: a new one is needed, unless this machine's clock is "
             "wrong";
      tell(out.view());
      raise<state_conflict>(https_error::certificate_ended);
    }
    tell_wrong(why.in_key() ? key : chain, why.line, why.text, tell);
    raise<malformed_data>(https_error::bad_credentials);
  }
  const auto made = signer::from_private(given_.key());
  if (!made) // read() made one of the same bytes
    raise<malformed_data>(https_error::bad_credentials);
  signer_.emplace(*made);

  const x509::certificate& leaf = given_.leaf();
  tell(certified_line(leaf).view());
  if (now && *now < leaf.not_before) {
    line early;
    early << "browsers refuse it until ";
    add_date(early, leaf.not_before);
    early << ", its first day, unless this machine's clock is wrong";
    tell(early.view());
  }
  if (now)
    tell_old(leaf, *now, tell);
  using x509_crypto::chain_order;
  if (given_.order() == chain_order::lacks_signer)
    tell("the certificate of who signed it is missing, so some programs refuse this server: take "
         "the file with the whole chain, which certbot calls fullchain.pem");
  if (given_.order() == chain_order::mixed_up)
    tell("of the certificates behind it, one is missing, at a wrong place or not of this chain, so "
         "some programs refuse this server: each must have signed the one before it, as in "
         "certbot's fullchain.pem");
  // The numbered names under .local are the same server's: one line is enough for them.
  bool told_local = false;
  for (const std::string_view name : names) {
    const bool local = name.ends_with(".local");
    if (given_.is_for(name) || (local && told_local))
      continue;
    told_local = told_local || local;
    line out;
    out << "it is not for " << name.substr(0, most_of_a_path)
        << ": browsers warn whoever comes by that name";
    tell(out.view());
  }
}

file_fault fault_of(const io_failure& reading) noexcept {
  if (reading.is(net::secret_file_error::folder_shut))
    return file_fault::folder_shut;
  return reading.is(net::secret_file_error::no_file) ? file_fault::no_file : file_fault::shut;
}

void raise_unusable(file_fault fault, std::string_view path, std::string_view what,
                    line_taker tell) {
  line out;
  const std::string_view name = path.substr(0, most_of_a_path);
  switch (fault) {
  case file_fault::missing:
    out << "there is no file " << name << ", where " << what << " should be";
    tell(out.view());
    raise<state_conflict>(https_error::no_credentials);
  case file_fault::shut:
    out << name << " is there, and this program may not read it";
    tell(out.view());
    tell(own_copy);
    raise<io_failure>(https_error::credentials_shut);
  case file_fault::folder_shut:
    out << name << " may be there or not: this program may not look into its folder";
    tell(out.view());
    tell(own_copy);
    raise<io_failure>(https_error::credentials_shut);
  case file_fault::no_file:
    out << name << " is not a file, and " << what << " should be there: give the path of the file";
    tell(out.view());
    raise<io_failure>(https_error::credentials_shut);
  case file_fault::too_large:
    break;
  }
  out << name << " is larger than 32 KiB: there is much more in it than " << what;
  tell(out.view());
  raise<malformed_data>(https_error::bad_credentials);
}

void raise_open_key(std::string_view path, bool can_read, bool can_write, std::string_view mend,
                    line_taker tell) {
  tell(open_file_line(path, "the server's key", can_read, can_write, !mend.empty()).view());
  while (!mend.empty()) // told whole: half of a command is none
    tell(next_line(mend));
  raise<state_conflict>(https_error::key_open_to_others);
}

file_texts::file_texts()
    : room_(static_cast<std::byte*>(alloc::pages::allocate(2 * most, alloc::page_bytes))) {
  if (room_ == nullptr)
    raise<out_of_space>(errc::no_buffer_space);
}
file_texts::~file_texts() {
  crypto::wipe({room_, 2 * most});
  alloc::pages::deallocate(room_, 2 * most, alloc::page_bytes);
}

} // namespace vtr::web::detail
