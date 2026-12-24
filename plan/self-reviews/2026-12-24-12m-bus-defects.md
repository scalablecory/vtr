# Self-review: bus-defects, four defects the bus guides found

## 1. Header

- 2026-12-24; 12m's items from 12l's batches 9 and 10; branch `bus-defects`, merged as
  0060abf67.
- The lead: no conflicts and no fixes. After the merge `deps`, six host tests on three
  presets and five kernel QEMU tests passed.

## 2. Process

- Two items were suspicions, and the primary source settled each: the BCM2835 peripherals
  document (15.2) turned "a reader remembers Linux setting a bit" into a wrong register
  value, and the RP2350 datasheet (12.2.10.4) says nothing that would free the lines after
  an abort. I should have read both before fixing the two known defects: they were the
  larger half of the work, and I had sized them as notes.
- The order that worked for the I2C driver: the model first, then the driver. A mutant
  showed that the model was too kind (below).

## 3. Inefficiency

- The gate ran twice, 8 min 03 s and 8 min 34 s, because main moved during the first; a
  third merge of main followed the second. I looked for a moved main only after the first
  gate and its boots, and the plan was "gate, then boots, then report". Fetching just
  before the gate does not prevent this either. What helps: after a merge that touches
  none of the branch's components, run `ci.sh deps` and the changed components' tests, not
  the gate.
- A PAUSE came while the last `ci.sh deps` ran, and the harness then demanded the report.
  It went out with that step marked as not run, and the lead ran it.

## 4. Rework

- Two mutants of the I2C fix survived at first: `bsc_model.hpp` ended a STOP at once, so
  "the START was queued while the STOP goes out" could not happen in a test. The model now
  takes such a START after the STOP. A model that is quicker than the hardware hides the
  race the driver is about.
- Two older `rp2350` entries proved nothing: one survived and one hung. They had not run
  since they were written or moved; `--since main --skip-proven` would not have shown
  them. Running all of a test's entries once did.
- `tools/lint/rewrap.py` merged paragraphs of `bsc.hpp`'s header comment; rewritten by hand.
- One-letter members in a new test helper failed `short-name` at the lint.

## 5. The work product

- `dwc2::init(bus, dma, burst)` defaults to the BCM2835's bits. A chip that needs others
  and forgets the argument builds and may misbehave, and only the README says so. A
  required argument would be safer; worth doing when a second chip uses the driver.
- `fault` is one value for a late restart and for other failures, told apart by a counter.
  A caller with two devices on a bus must compare the counter before and after. If a
  second driver needs this, `bus_error` should get a value of its own.
- `bsc.hpp` and rp2350's `i2c.hpp` are not in `tests/freestanding/`, so no 32-bit build of
  mine covered them.

## 6. Scripts and tools

- `mutate.py` could list the entries that have never been run at the current code, over all
  specs, without running them: the two dead entries would have been on that list.
- `readme_image.py --check` fails for drift that main already has. It should say whether
  the branch caused it; I ran `footprint.py diff` to find out (+0).

## 7. Instructions

- The worker file asks for `readme_image.py measure --build --check` before the report, but
  not what to do when main itself has drifted.
- "On PAUSE ... let a gate past half finish" does not name `ci.sh deps`. I stopped it, as it
  had just begun.

## 8. Recommendations

- **rule** (drivers, "Register models"): a model takes at least the time the hardware
  takes for each step a driver can overlap (a STOP going out, an abort), or says it does
  not.
- **rule** (drivers): a magic register value is quoted from the manual of the chip it runs
  on, not from the IP vendor's; the `dwc2` value came from Synopsys's encoding.
- **script** (`mutate.py`): list entries with no verdict at this code.
- **script** (`readme_image.py --check`): name main's own drift as such.
- **code:** `bsc.hpp` and rp2350's `i2c.hpp` in the freestanding probe.
