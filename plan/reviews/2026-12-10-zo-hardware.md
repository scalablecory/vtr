# Hardware and fidelity audit of the software ZO plan

Index: ids `HZ-`. Subject: Hardware and fidelity audit of the software ZO plan.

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

## Archived primary-source audit addendum

2026-12-10. Recovered manufacturer PDFs and pages through archive replay; a
reviewer independently inspected the specification/brief PDFs and checked the
PDF implications before the research/plan update; the parent additionally traced
the original review/manual links. These extend HZ-04,
HZ-05 and HZ-06; they are evidence limitations, not runtime bugs.

- The original specification (Dec. 2009, v1.0) and 2010 brief say maximum input
  **2.0 V**, without peak/peak-to-peak/RMS convention. The original product page
  says **1.4 Vpp (0.5 Vrms)**. These declarations cannot calibrate a nonlinear knee
  or prove a production revision. The original review's 2.0 Vpp/0.5 Vrms pairing
  is itself inconsistent for a sine. Preserve each source's actual units.
- The original noise/THD/THD+N numbers lack the reference amplitude, full test
  conditions and spectral data. They do not specify a dBFS noise generator, and
  their residuals cannot be separated by subtracting unlike-conditioned figures.
- The brief's page-3 graph has no numerical gain ticks or intermediate frequency
  ticks. Its treble families illustrate SmartVector technology, not measured
  original-ZO treble controls. Its analog-filter declaration is stronger evidence
  of signal-path category than the reviewer's speculation about dynamic gain.
- The original user guide explicitly describes larger contour changes near green
  and smaller changes near red. Its "continuous" mode scans four of the same 32
  settings per second; it is not a continuously variable analog parameter.
- The ZO2 tips describe up to 20 dB near 30 Hz **depending on source/load**, warn
  about strong-contour/high-volume distortion, and describe green as suppressing
  bass entry. The troubleshooting page distinguishes USB-source charging noise.
  None establishes automatic overload protection, a level-adaptive algorithm,
  unity minimum contour, or the cause of the preferred original texture.
- A recovered original-ZO review reports RMAA bass peaks around 20–60 Hz but does
  not link raw captures/complex response. Its MP3 link is described as a preliminary
  **Fullspec** demonstration, not a calibrated original-ZO before/after reference.

Disposition: record exact archive capture URLs and PDF hashes, retain independent
product/profile identities, and carry these limits into F0/F3/F4/F5. Missing BOM,
calibrated original captures and causal listening evidence remain open.

Final independent read-only re-review checked the updated research, plan, source
ledger, factored program and streaming query clarification. All four PDF hashes
match the retrieved bytes. Four research tests pass: 1400 node-response points,
2800 expression comparisons, worst relative discrepancy 2.65e-13. The reviewer
also independently derived the sixth-order factorization and positive-component
fixed-setting Routh argument; 1400 separate expression checks agreed within
1.05e-15. No substantive accuracy issue was found in these updates. This is
documentation/ideal-model evidence only: BOM, calibrated hardware captures,
digital realization and owner listening validation remain missing.
