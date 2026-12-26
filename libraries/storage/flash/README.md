# flash

Status: experimental (0.1.0). Decision 0218.

Names: target `vtr::flash`, include `<vtr/flash/...>`, namespace `vtr::flash`.

Raw flash: memory that is erased in large units and programmed in small ones, and that
nothing can overwrite in place. The library is the contract a flash driver keeps, the
suite that tests it, and a device in memory for testing what is written over a flash. It
is no filesystem, and `io::block_device` is for media that can be overwritten.
[USAGE.md](USAGE.md) shows it in use.

- One concept for memory, SPI NOR and a microcontroller's own flash: read, program, erase.
- Any number of operations at once; they take turns by the page or the erase unit, so a
  read never waits for the whole of a long erase.
- A device in memory that cuts the power at any step, and makes what the contract leaves
  open different at each read.
- Counts of a user's mistakes that a real part would let pass.

API: `vtr/flash/flash.hpp` (`flash::device`, `geometry`, `check_read`, `check_program`,
`check_erase`), `vtr/flash/memory_device.hpp` (`memory_device`),
`vtr/flash/testing/contract.hpp` (`run_case`, `case_names`).

```cpp
co_await flash.erase(0, flash.geometry().erase_unit);  // throws if the part fails
vtr::lease page = pool.try_acquire();
fill(page.append(256));
auto wrote = co_await flash.program(0, std::move(page)); // the lease comes back
auto got = co_await flash.read(16, 32, std::move(wrote.buffer));
```

Untrusted input: none.
Footprint gate: `flash_footprint`.

## Files
- `include/vtr/flash/flash.hpp`: the contract, the geometry, the request checks, the
  concept.
- `include/vtr/flash/turn.hpp`: how a driver gives its operations turns on the part.
- `include/vtr/flash/memory_device.hpp`: the device in memory.
- `include/vtr/flash/detail/memory_device_impl.hpp`: its member functions.
- `include/vtr/flash/testing/contract.hpp`: the contract suite: what a fixture has, the
  cases' names, `run_case`.
- `include/vtr/flash/testing/detail/contract_cases.hpp`: the cases.
- `include/vtr/flash/testing/operations.hpp`: the operations with their endings as values,
  for the suite and a device's own tests.

## Ownership, cancellation, allocation
A lease is the device's from the call until the operation completes, and every completion
brings it back: `read` appends to it, `program` writes its active region. `memory_device`
keeps its bytes and states in the caller's two spans, which must outlive it, and it must
outlive its operations.

A canceled operation that still waits for its turn has changed nothing. One that runs
stops between two pieces: the piece the part is working on is waited for, and the whole
range is then unspecified until it is erased. An operation whose task is destroyed leaves
the same. Nothing is allocated but one coroutine frame for each operation.

### Errors
- `read`, `program`, `erase` throw `invalid_argument` for a range that is empty, past the
  end or off the units, or a lease without room (nothing has changed); `io_failure` with
  `timed_out` for a part that stays busy, `not_connected` with the power off, `io_failure`
  for a piece that failed; `state_conflict` (`read_only`) for a program or an erase of a
  protected part.
- Values: the bytes moved, `canceled`, and `no_buffer_space` where a driver ran out of
  memory (`memory_device` never does).
- After a throw the lease is back in its pool and the device takes the next operation
  (basic guarantee). A program or erase that had begun leaves its range unspecified.
- `memory_device`'s constructor throws `invalid_argument` for a configuration that is not
  `valid()` or storage that does not fit it.

## Limits and frames
- Offsets are 64 bits; one read or program is what a lease holds. Any number of operations
  may wait: each is linked through its own frame.
- One frame for each operation of `memory_device`.
- `memory_device` keeps one byte of state for each program unit.

## Known hazards
- **Erased is not the same as reads 0xFF.** A range that a cut erase left may read as all
  ones once and differently later. Only a completed erase says that a range is erased.
- **A cut may reach past the operation.** The contract promises that a power cut damages
  only the range of what was running; that is assumed, and one manufacturer's text about a
  suspended operation says the whole page or erase unit may be corrupted. Test with
  `cut_damage::whole_page` too, and keep what must survive out of a page that is
  programmed again.
- **Success is the part's word.** A completed program means that the part reported itself
  done, not that the cells hold the data. Read back what must be known.
- **Operations in flight have no order.** An erase together with anything in its units, or
  a program with a read of its bytes, has no defined result; `memory_device` counts them
  (`forbidden_overlaps`).

## Not supported
A filesystem, wear levelling, bad blocks (NAND), erase suspend, parts whose erase units
differ over the device (a driver refuses them), more than one core using a device.

## Verification
- `flash_test`: 29 cases. The contract suite on `memory_device` in five configurations:
  program units of 1, 16 and 256 bytes, one size for all units, and the wider damage; the
  power is cut at each step of an erase and a program over it. Then the geometry and range
  checks; ranges that are unspecified after a cancellation, a destroyed task, a cut and a
  failure, and that they keep their value until the next start, or fail half of their
  reads, when asked to; both damages of a cut, and the page that the device says; how long
  a read waits; the counted mistakes; a stuck, a failing and a read-only part; refused
  configurations.
- The suite fails a case that a fixture has no hook for, so it cannot be counted as
  passed.
- `flash_power_runs`: settings in `kept` survive two power cuts at each pair of steps.
- `flash_first_runs`: written over in place, settings are lost by some cuts, and in `kept`
  by none. `flash_log_runs`: the guide's log erases nothing on a chip that holds something
  else, and starts again after a cut at each step of its first entries.
- Mutation specs: `tests/mutations.json`, each killed by the test it names.

## Benchmarks
`flash_bench` measures `memory_device`, for those who test over it, and no flash part.
With GCC 14.2 on a Ryzen 9 5950X under WSL2, not pinned, at a load of 3.2: 2.9 us to erase
a 4 KiB unit and program its 16 pages, 2.1 us to read 4 KiB, in 16-byte program units.
