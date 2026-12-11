# ZO hardware investigation and the software reference

2026-12-10. Research, not an exact recovered product schematic. The
[patent notes](digizoid-smartvektor.md) and [component study](smartvektor-components.md)
remain context; this document adds primary-manual distinctions, actual plot
inspection and an executable ideal-circuit reference. The
[hardware review](../../plan/reviews/2026-12-10-zo-hardware.md) records plan issues
before their correction.

## What is established, and for which product

| Product/source | Established observation | Limit of the evidence |
| --- | --- | --- |
| Original ZO: [2010 manufacturer release](https://www.prnewswire.com/news-releases/digizoid-introduces-the-zotm-personal-subwoofer-for-portable-audio-92304124.html) and [user guide](https://www.manualslib.com/manual/827910/Digizoid-Zo.html) | 32 selectable subwoofer contours, multifunction control | No recovered BOM, original-unit transfer/phase/noise data or verified chip identifications |
| ZO 2.3: [manufacturer Smart Start Guide Rev. C, mirrored](https://manualzz.com/doc/32904475/zo2-smart-start-guide) | One contour selector plus low/high gain; low mode adds volume attenuation; low battery changes gain mode | This is not a separate bass/treble control model; no circuit schematic |
| ZO FS: [manufacturer 2014 Quick Start Guide, mirrored](https://www.manualzz.com/doc/66681733/digizoid-zofs-quick-start-manual) | Separate bass and treble settings, SVT setting and volume; volume spans attenuation/gain without the ZO2 gain-mode scheme | This later product must not silently become the original/2.3 reference |
| ZO2 family: [Audioholics review quoting manufacturer](https://www.audioholics.com/amplifier-reviews/digizoid-zo2) | Analog audio path, digitally selected resistance/control; no ADC/DAC audio conversion described | A digital potentiometer or MCU does not establish DSP; part numbers remain unknown |
| ZO2 changes: [contemporary comparison](https://newatlas.com/digizoid-zo2-personal-subwoofer-review/22320/) | Revised amplifier/input circuitry and contours; reported TI 16-bit control MCU | Manufacturer-derived specs and listening report, not traced board-level reverse engineering |

The software's two-tone default remains the owner's requirement. Describe it as
the intended software extension of the family/patent, and keep a bass-only ZO/ZO2
reference configuration for identification. Do not claim the original or 2.3 had
two independent tone controls, or silently substitute the ZO FS sound target.

The original production circuit, the patent embodiment, the ZO2 revisions and the
ZO FS cannot be treated as one interchangeable device. Record a target/profile ID
with each reference curve, measurement and preset mapping. The owner's exact
second-unit revision remains 2.2 or 2.3, not resolved by the published 2.3 review.

## Measurement evidence inspected

The [2012 ZO 2.3 review](https://int64.org/2012/01/27/the-digizoid-zo/) provides
four response plots. Viewed the original PNGs, not only their captions:
[low contours](https://int64.org/2012/01/27/the-digizoid-zo/fr_low.png),
[high contours](https://int64.org/2012/01/27/the-digizoid-zo/fr_high.png),
[gain comparison](https://int64.org/2012/01/27/the-digizoid-zo/fr_lowhigh.png), and
[other-amplifier comparison](https://int64.org/2012/01/27/the-digizoid-zo/penguin_compare.png).

The bass peak moves downward as strength increases; the response falls again
below that peak. High contours also show a lower mid/treble plateau relative to
the source trace. Therefore a fixed low shelf or gain-only interpolation is not
established as equivalent. The high/low-gain traces overlap as displayed; their
level-alignment procedure is unknown. The author specifies Xonar D2 line-out to
line-in, a 75 ohm load,
24-bit/48 kHz RMAA testing. Normalization and calibrated input voltages are not
given, so the traces cannot identify absolute gain or the clipping boundary.

The same review reports residual hiss with sensitive IEMs and control clicks.
It also reports other headphone pairings without audible hiss. These observations
support load/sensitivity/setup dependence, not a universally noiseless ZO2 or a
confirmed explanation of the preferred original texture. The review is credited
to Cory Nelson; whether it is the owner's review/raw data has been asked, not assumed.

Review correction: the first version of this investigation missed the RMAA
termination/setup statement. Independent review caught it and the source text
was re-read; the 75 ohm setup above replaces that erroneous "load not given" claim.

Plot digitization may later provide approximate fitting anchors with explicit
pixel/axis uncertainty. It is not raw complex-response data, a phase measurement
or an original-ZO measurement. Do not freeze exact default coefficients from it.

## Hardware numbers cannot yet calibrate coloration

The contemporary comparison reports maximum input of 1.47 Vpp in high gain and
2.8 Vpp in low gain. For a sine these convert to about 0.520 and 0.990 Vrms. The
independent 2.3 review reports 0.250 and 1.0 Vrms, respectively. The high-gain
limits differ by about 6.36 dB. Possible reasons include revision, contour,
frequency and distortion criterion; none is established. Do not average them or
select the number that makes a preferred saturation model convenient.

Likewise a quoted THD value at 1 kHz does not characterize a 30 Hz boosted signal,
and reported output-power/impedance numbers are not measurements of the original
unit. Headphone output current, supply/battery voltage, source impedance and
frequency-dependent load can all affect a real amplifier but are absent from the
ideal patent voltage model. A software processor cannot reproduce a physical
load interaction without either identifying that interaction or declaring a
reference termination and a deliberately idealized target.

For every future nonlinear reference dataset record:

- Model/revision, serial/board evidence if available, contour and gain/volume settings.
- Input volts per digital amplitude unit, waveform RMS/peak/crest convention,
  generator/source impedance, output load and measurement tap.
- Supply/battery condition, charging state, instrument levels and bandwidth/weighting.
- DAC/ADC loopback calibration and latency/polarity alignment, capture clipping checks.
- Small-signal response and a level sweep through the operating range, including
  bass, midband, high band and multitones. Do not peak-normalize each nonlinear
  capture before identification; keep calibrated gain and distortion evidence.

The sample representation float32 is not an amplitude calibration. A configuration
such as `input_volts_per_unit_peak` must explicitly establish any volts-dependent
coloration threshold. It cannot be inferred from a nominal [-1,1] convention.

## Deriving Figure 3 instead of guessing its EQ

Source: [US20090290728A1 Figure 3 and paragraphs 0038-0045](https://patents.google.com/patent/US20090290728A1/en).
Assume ideal op-amps with AC-grounded bias, linear resistors/capacitors, rheostat
resistances P1/P2 for A1/A2, and resistive external load R2. No numeric component
values are claimed. The source has no resistance beyond R7 in this reference.

Source inconsistency: paragraph 0038 puts the A1 tap at the output side of C1,
whereas Figure 3 draws it before C1. This reference explicitly follows Figure 3.
That choice must not be mistaken for verification of the production board.

Let `s = j * 2*pi*f` and `parallel(a,b) = 1/(1/a + 1/b)`:

```text
Rb     = P1 + R10
Rt     = P2 + R11
Zin    = R1 + 1/(s*C1)
Zsrc   = R7 + 1/(s*C5)
Za     = parallel(Rb, Zin)
F      = (Rt + 1/(s*C4)) / (R6 + Rt + 1/(s*C4))
Zfb    = 1/(s*C3) + parallel(R3, 1/(s*C6))

Va/Vin = Za / (Zsrc + Za)
Vo/Va  = -(1/Zin) / (1/R4 + F/Zfb)
Vl/Vo  = R2 / (R2 + 1/(s*C2))
H(s)   = (Va/Vin) * (Vo/Va) * (Vl/Vo)
```

`Va` is after C5, `Vo` is the X2 output and `Vl` is the external-load voltage.
The full expression includes the loading of the input divider by C1/R1 and the
secondary feedback path. It is not the product of independently unloaded patent
blocks. C1/R1 alone is a high-pass network under this ideal assumption; calling it
a band-pass does not establish a separate upper cutoff.

In Figure 3, X1's output is wired back to its inverting input, so it is an ideal
voltage follower for the filtered non-inverting voltage. R5 connects the two ideal
amplifier outputs through resistance; it changes supplied current, not this ideal
voltage transfer. Real output impedance/current limits could make R5 matter.
The text's differential/servo/inductor terminology does not replace analyzing
these connections. This deduction does not identify the production amplifier IC.

For finite positive values of the depicted components and finite Rb/Rt/R2, the
reference has third-order rejection at DC (C5, C1 and C2) and first-order eventual
high-frequency roll-off (the C3/C6 path). It therefore cannot be replaced by an
unbounded bass shelf all the way to DC. Ideal fixed-setting behavior is linear:
it changes amplitude and phase but does not itself generate harmonics, hiss or
an envelope-dependent gain trajectory. Those require additional identified facts.

The research-only [reference program](smartvektor/ideal_circuit.py) independently
assembles eight node equations and compares their solution with this impedance
expression for 200 hypothetical parts sets at seven frequencies. On 2026-12-10:

```text
python3 research/projects/smartvektor/ideal_circuit.py
1400 complex-response comparisons; worst relative discrepancy 2.65e-13
hypothetical input-loading counterexample: 3.536 dB discrepancy
DC/high-frequency asymptotic checks pass
```

This validates the algebra/numeric agreement of two formulations, not the parts
values, finite-op-amp behavior, product response, stability under moving controls,
or a digitally discretized implementation. It is not a released library; generic
math used by shipped DSP must still be an independently shippable primitive.

## What has not been recovered

Searches of public patent/product/manual/review material have not recovered a
verified original-ZO BOM, op-amp/digital-potentiometer model numbers, production
schematic, original-unit complex response or calibrated nonlinear residual.
The current manufacturer site was inaccessible through the research tool.
An archive CDX query for the old technology pages also timed out without data;
it is not evidence that no archived pages exist. Marketing references to advanced
materials do not identify a capacitor dielectric, nonlinear element or its role.
An image associated with the newatlas MCU caption was downloaded and visually
checked; it depicts the enclosure, not a legible board. It cannot identify chips
or traces. Do not turn that caption into a claimed PCB teardown.

The provisional/PCT relationship and hypothetical circuit are not substitutes for
these missing facts. Actual component identification needs legible board evidence,
manufacturer documentation or a traceable circuit inspection. No purchase,
destructive teardown or contact with third parties has been performed.

## Identification experiments that affect the software design

1. Fit and compare small-signal **complex** response, preserving gain/polarity and
   delay calibration. Magnitude alone cannot identify an added allpass response.
2. Start with the loaded linear circuit/low-order measured model, not a compressor
   or saturation assumption. Compare a matching linear contour against the reference.
3. Sweep input level with fixed gain/contour/load. If normalized complex response
   changes or residual harmonics/IMD appear, characterize their thresholds and
   recovery before selecting a nonlinear mechanism.
4. Repeat with a high-impedance termination and representative resistive/complex
   loads. Separate the enhancement contour from amplifier/transducer interaction.
5. Check silence, burst tails, power/bypass/control transitions and interchannel
   behavior. Separate random source/charging hiss from signal-correlated character.
6. Compare at matched loudness with fixed documented settings and the owner's
   source/headphones/music. Confirm the preferred character survives after removing
   identified unwanted artifacts. Level, headphone response and settings are
   confounders, not proof of a particular mechanism.

Software work can proceed with explicit reference uncertainty; exact-hardware
fidelity cannot be declared from generic EQ tests or patent prose. The deliverables
must retain separate gates for the framework, loaded circuit mathematics,
digital-response fidelity, calibrated level/load behavior and owner-selected sound.
