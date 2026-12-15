# Phase 13g: Virtual-machine targets on QEMU: ticked items

The ticked items of [phase 13g](../phase-13g-virtual-machines.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

- Under: Open items of decision 0036, carried from phase 8... (open)
      - [x] `pl011` and `gicv2` moved to their own components (`hal/arm/<block>`) when the
        `raspi3b` platform becomes their second consumer. Done (decision 0059): one
        component, `hal/arm` (`vtr::arm`, target `arm`), holding both.
