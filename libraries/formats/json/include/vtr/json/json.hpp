// All of `json` for a program with a heap: structs with standard containers read and written
// in one call each (read.hpp, text.hpp), described by `members` or `fields`, with the bound
// on their memory (memory.hpp) and what lies below them. No other header of the library
// includes this one: a program without a heap takes bind.hpp, and members.hpp if it likes.
#pragma once

#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>
#include <vtr/json/memory.hpp>
#include <vtr/json/read.hpp>
#include <vtr/json/text.hpp>
