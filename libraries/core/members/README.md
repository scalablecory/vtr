# members

Status: experimental (0.1.0). Decision 0255.

Names: target `vtr::members`, include `<vtr/members/...>`, namespace `vtr::members`.

The members of a program's own plain struct, found by the compiler: how many there are,
their names, their types, and each of them in an object. It is for libraries that fill or
read somebody else's struct without a list of its members beside it, as `json` does. It is
no reflection: it sees plain structs of up to 32 members, and neither functions nor
bases. [USAGE.md](USAGE.md) shows it in use.

- `count_of<T>`, `name_of<T, I>` and `type_of<T, I>`, in constants.
- `tie_members<count>(object)`: a tuple of references to the members.
- `is_member_at<I>(&T::member)`: which place a pointer to a member has.
- `fault_of<T>()`: why a struct cannot be taken, for a message of the library's own.
- Nothing runs: a program holds the names that it uses, and no other text.

API: `vtr/members/members.hpp`.

Untrusted input: none.
Footprint gate: `members_footprint`.

## Files

- `include/vtr/members/members.hpp`: all of the calls.
- `include/vtr/members/detail/tie_members.hpp`: a struct's members as a tuple, up to 32.

## Ownership, cancellation, allocation

`tie_members` gives references into the object, which has to outlive them. The names are
constants of the program. Nothing is allocated, and nothing fails at run time.

## Limits and frames

- 32 members (`most_members`): each count is a branch of its own in the source, since
  C++23 has no structured binding of a computed length.
- Counting makes the compiler try up to 33 numbers of initializers for each struct.
- No coroutines, no frames.

## Known hazards

- **A renamed member is another name.** What a library makes of the names (a column, a key
  of a file) changes with the source. Say so in that library's documents.

## Not supported

Bases, constructors, private members, arrays written with brackets (`fault_of` names each)
and members that are references, which do not compile. Compilers other than GCC and Clang:
the first `static_assert` that reads a name refuses them.

## Verification

- `members_test`: structs of 0 to 33 members of many types, among them one whose
  constructor takes anything, one that can only be moved and a name outside ASCII; the
  references are the members themselves; a pointer to a member at its place alone; each
  fault. `json`'s tests go through every count from 1 to 32.
- `members_changed_runs`: the guide's program.

Mutations: `tests/mutations.json`.

## Benchmarks

`benchmarks/members_bench.cpp` (`members_bench`) compares two structs of eight members
through their tied members and by hand.
