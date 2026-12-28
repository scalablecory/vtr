// The calls of <vtr/secrets/calls.hpp>, for Linux: its files, and the terminal on the standard
// input. The same header is in secrets-windows; a program includes this name and links
// vtr::secrets-system.
//
// Who can use a file is what its mode says: its user, its group and all others. A list of further
// people (an ACL) shows in the group's part of it. The end of what `ulimit -f` allows is told as a
// full disk.
#pragma once

#include <vtr/secrets/calls.hpp> // IWYU pragma: export
