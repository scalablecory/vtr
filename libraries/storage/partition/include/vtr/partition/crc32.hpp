// The CRC-32 that GPT uses (UEFI 2.10 5.3.2), which is vtr/core/crc32.hpp's, under this
// library's namespace.
#pragma once

#include <vtr/core/crc32.hpp> // IWYU pragma: export

namespace vtr::partition {

using vtr::crc32;
using vtr::crc32_final;
using vtr::crc32_init;
using vtr::crc32_update;

} // namespace vtr::partition
