// The calls of <vtr/secrets/calls.hpp>, for Windows: its files, and the console on the standard
// input. The same header is in secrets-linux; a program includes this name and links
// vtr::secrets-system.
//
// Who can use a file is what its list of rights says: a new one is for the person who runs the
// program, the system and the administrators. A disk without such lists (FAT) gives everybody
// every right. A path that is no UTF-8 is taken in the program's own code page, as the arguments
// of main() are written there.
#pragma once

#include <vtr/secrets/calls.hpp> // IWYU pragma: export
