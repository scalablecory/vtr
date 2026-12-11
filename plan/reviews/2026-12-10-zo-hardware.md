# Hardware and fidelity audit of the software ZO plan

2026-12-10. Reviewed documentation baseline `60f8d02`; this report precedes
corrections. Research-only reference/evidence accompanies the report. No released
audio implementation exists. Hardware claims are not confirmed by simulation.
Sources and evidence limits: [hardware investigation](../../research/projects/smartvektor-hardware.md).

## HZ-01: Product generations/control models are conflated

Confirmed documentation/evidence mismatch, not a code bug. The plan's two-tone
default is an owner requirement, but the ZO 2.3 primary manual describes a bass
contour plus gain/volume. The ZO FS manual separately documents bass and treble.
Treating the software default as literal original/2.3 hardware behavior would
select the wrong identification target. Keep the requested extension and record
separate original/2.3/FS/profile identities. Report exact revision uncertainty.

## HZ-02: An unloaded block translation is quantitatively wrong

Confirmed mathematical counterexample under explicit ideal assumptions, not a
measurement of production hardware. Figure 3's C1/R1 branch loads the adjustable
input network. `research/projects/smartvektor/ideal_circuit.py` compares eight-node
KCL with a loaded impedance expression (1400 points, discrepancy <= 2.65e-13).
Ignoring that loading changes a hypothetical response by 3.536 dB. Require the
loaded closed-loop reference before freezing an ordinary shelf/bell default.
The depicted model also rejects DC and eventually rolls off high frequencies.

## HZ-03: Patent labels do not prove implemented dynamics or phase enhancement

Confirmed limitation of the ideal schematic. X1 is wired as a follower. C1/R1 by
itself is high-pass, despite the prose's band-pass description. Frequency-dependent
reactance and gain are not evidence of amplitude-dependent compression/harmonic
generation. R5 has no voltage effect with ideal amplifier outputs, but can affect
real current loading. The physical chip behavior remains unverified. Arbitrarily
adding saturation, a millisecond delay or noise would not be a recovered design.

## HZ-04: Published amplitude/specification numbers are not a calibration

Confirmed source conflict: 1.47 Vpp (~0.520 Vrms sine) versus an independently
reported 0.250 Vrms high-mode input limit. Neither specifies enough conditions
to identify a clipping model. A 1 kHz THD claim does not bound distortion of boosted
sub-bass. Linked to SF-05: require calibrated volts/float units, load, mode,
frequency, supply state and distortion criterion for nonlinear matching.

## HZ-05: Response screenshots cannot establish original-ZO identity or character

Confirmed evidence gap. Published plots are for 2.3 and lack raw phase and absolute
gain calibration. The source declares 75 ohm Xonar D2 loopback at 24-bit/48 kHz.
Curves show coupled
peak movement/roll-off and midband level changes; level normalization must be
explicit. They do not identify a unique circuit/BOM or prove that a harmonic
generator produced the desired texture. Original-ZO reference data is still missing.

Correction after independent review: the report's initial version incorrectly
said the measurement termination was undeclared. The source's RMAA paragraph
does declare it; this correction leaves the phase/gain/original-unit gaps intact.

## HZ-06: A no-noise guarantee must have a scoped operational definition

Incomplete acceptance contract. "Only desired noise survives" is the sound target,
but software cannot recover arbitrary already-clipped/noisy source material or
control an unknown downstream amplifier/headphone. Define processor-added and
processor-amplified artifacts separately, identify the selected character, and
give measured limits/ranges. No arbitrary hiss injection or blanket cleanup should
be accepted as equivalent to the owner's preferred texture.

## Required follow-up

Track HZ-01 through HZ-06 and SF-05/SF-06 in the branch plan. Introduce profile and
calibration provenance, the loaded-circuit reference, early identification gates
and explicit unknowns. Reproduce digital response against the independent analog
reference before choosing the default macro path. A completed framework is not a
completed software ZO. Missing original hardware evidence is a fidelity blocker,
not a reason to stop research or substitute an arbitrary easier sound target.
