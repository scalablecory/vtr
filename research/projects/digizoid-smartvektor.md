# DigiZoid SmartVektor patent reading

Observed: 2026-12-10. Read from the published PDFs, including descriptions and
claims; visually inspected the application schematic and response plots and the
grant's block diagram, phase-offset illustration, damping plot and contour plot.
No circuit simulation, hardware measurements or legal opinion is included.

Follow-up: the [hardware investigation](smartvektor-hardware.md) now includes an
executable loaded ideal-circuit reference with hypothetical values, independently
cross-checked against node equations. It records the Figure 3/paragraph 0038
connection inconsistency and production-hardware evidence gaps. The original
reading below is historical context, not a claim that those gaps have been closed.

## Legal status (checked 2026-12-14)

From public records (Google Patents' legal events and the USPTO patent image). This is
fact-finding, not legal advice.

| Document | What it is | Status |
|---|---|---|
| US8787598 B2 | The patent: application 12/471,427 (filed 2009-05-25, provisional 61/056,040 of 2008-05-26), granted 2014-07-22, 11 claims. Assignee on its face: Paul G. Berg, not DigiZoid | Expired for failure to pay the 3.5-year maintenance fee, effective 2018-07-22. The Official Gazette of 2018-09-18 (1454 OG 106) lists it under "Patents which expired on July 22, 2018 due to failure to pay maintenance fees". None of the 430 weekly Gazette notices of reinstatements from then to 2026-12-08 lists it. With every fee paid it would have run to 2032-07-03 (1,135 days of term adjustment) |
| SMARTVEKTOR, reg. 4242547 | Trademark, class 9, owner digiZoid, Inc | Dead: cancelled under Section 8, 2019-06-14 (USPTO TSDR) |
| DIGIZOID (stylized), reg. 3961870 | Trademark, class 9, owner Paul G. Berg | Dead: cancelled under Section 8, 2017-12-22 (USPTO TSDR) |
| US20090290728 A1 | The same application's pre-grant publication | Became US8787598, so it is not a separate right |
| WO2010138515 | The PCT application (PCT/US2010/036083) | Ceased: no European phase entered (2012-06-20) and none in Germany (2011-11-25). No other national phase found |

No continuation, divisional, continuation-in-part or reissue was found, and no other
patent naming DigiZoid as assignee or Paul G. Berg as an audio inventor. A 2010 ZO
manual calls "SmartVector" and "LightScale" "patent pending"; no LightScale
publication exists. Not checked, because the sources refuse automated access or need an
account: Espacenet and Patentscope (foreign phases), the USPTO assignment records, a
full-text search of the application numbers, a trademark clearance search, and one
application filed 2023 and published 2025 naming a "Paul Berg" with other inventors
(subject unknown; likely someone else). A reinstatement petition still pending would
not show in the Gazette. Common-law trademark rights can outlive a cancelled
registration, so the names are used here only to identify the source, never as the
project's own names.

## Identification

The two matching US publications are **one application and its resulting patent**,
not two independent granted inventions. Both are titled *Dynamic
contoured-sound/subwoofer-synthesis audio system* and name Paul G. Berg as inventor.

| Publication | Date | Contents |
| --- | --- | --- |
| [US20090290728A1](https://patents.google.com/patent/US20090290728A1/en) | 2009-11-26 | Published application: 32 claims, 17 drawing sheets, component-level analog circuit |
| [US8787598B2](https://patents.google.com/patent/US8787598B2/en) | 2014-07-22 | Granted patent: 11 claims, 6 drawing sheets, functional block description |

Both identify application 12/471,427, filed 2009-05-25, claiming provisional
61/056,040 filed 2008-05-26. The grant's cover names **Paul G. Berg as assignee**,
rather than DigiZoid. The SmartVektor product connection is independently explicit
in the contemporary [DigiZoid ZO review](https://int64.org/2012/01/27/the-digizoid-zo/),
which identifies the application number.

Also located the related international publication
[WO2010138515A2](https://patents.google.com/patent/WO2010138515A2/en), published
2010-12-02 under PCT/US2010/036083. Its text is the application's (compared word by word,
2026-12-25: headings, hyphenation and scan errors differ, and the reference to the
provisional is gone), so it is no second SmartVektor invention.

**The two US texts describe the one invention very differently.** Between the application
and the grant the abstract, summary, Figures 3 to 6, detailed description and all claims
were replaced: the first draws a circuit, the second names nine function blocks. The
provisional and the USPTO's file history, which would say why, have not been read.

## Application: concrete analog implementation

Paragraphs 0034-0046 and Figures 3, 6-15 describe a single audio channel; the
circuit is duplicated for stereo. The audio path is analog. Digital potentiometers
select resistance values rather than digitizing or processing audio samples.

- **A: input adjustment.** R7, C5, A1 and R10 form an adjustable input divider/high
  pass network. Its setting changes the low-frequency content reaching X2.
- **B: primary amplifier.** X2 is an inverting op-amp stage, fed through C1 and R1.
  R4 supplies direct feedback. A further feedback path through C3 and R3 interacts
  with the second amplifier to shape gain versus frequency.
- **C: feedback shaping.** X1, R5, R6, C4 and C6 provide frequency-dependent
  feedback. The text describes this as a servo amplifier/simulated inductor. C6 is
  parallel to R3, shaping/limiting high-frequency gain.
- **D: treble adjustment.** A2 and R11 adjust the C4/R6 network and its treble
  contour. C2 blocks DC at the output; R2 represents a speaker or later amplifier.

The example provides 32 bass settings and 32 independent treble settings, giving
1,024 combinations (paragraph 0035). Increasing bass emphasis also shifts the
peak toward lower frequencies; treble adjustment changes both emphasis frequency
and gain. The high-frequency enhancement is optional in the application text
(0036). Independent application claims are 1, 15, 24, 28 and 31; the latter two
concern bass-contouring and simulated-inductor treble-contouring methods.

## Grant: gain, feedback, phase and damping

The granted description and Figure 3 organize the system into low-frequency
adjustment, integration/gain, low-frequency feedback, low-frequency phase offset,
band-pass feedback, output low-frequency damping, high-frequency adjustment,
high-frequency damping and high-frequency phase offset subsystems.

The description says frequency-dependent feedback offsets can span several milliseconds
relative to other frequencies (Figure 4), "creating a perception of added loudness,
spaciousness, and image broadening"; the application does not say this. It describes
damping as "a controlled decay of the output signal magnitude after the signal reaches a
threshold gain determined in conjunction with a setting", against "excess speaker
diaphragm displacement and speaker resonance", while Figure 5 illustrates frequency-domain
roll-off at the bass and treble extremes. The text does not say whether the threshold is
on the level of the music or on the gain at a frequency. For the second reading speak
Figure 5, which has frequency on its axis; claim 3, which ties the "non-linear" gain to
the signal's frequency composition; and that neither document draws a detector, an attack
or a release. Figure 6 shows adjustable peak frequency and gain at both ends of the audio
band.

What each block of the grant's Figure 3 is in the application's circuit (our reading; the
grant does not say it):

| Block of the grant | Circuit part |
|---|---|
| Low adjustment | R7, C5, A1, R10 |
| Integration and gain | X2, R1, C1 |
| Band-pass feedback | R4 |
| Low feedback control, low phase offset | C3 with R3 |
| High adjustment | C4, A2, R11, X1 |
| High damping | C6 |
| High phase offset | the phase of the same network |
| Low damping, after the loop | C2 with the load |

They differ in two more places. The circuit has two feedback paths, with the bass and the
treble shaping in series in one of them, and the grant draws three in parallel. And the
application bends the lowest bass down before the amplifier (section A, Figure 9), the
grant behind it. The phase offsets need no stage of their own: the circuit fitted to the
ZO2 2.3 shifts deep notes by milliseconds, and the treble by microseconds, so "several
milliseconds" of treble cannot come from it.

Independent granted claim 1 enumerates the system's subsystems, including both
bass and treble processing. Claims 2-7 add frequency-dependent/non-linear gain,
time offset, damping and user adjustment. Independent method claim 8 covers
attenuation, inversion/gain, feedback attenuation and reintegration; claims 9-11
add frequency-selective offset and damping. The application claim numbering and
circuit-oriented wording must not be substituted for these granted claims.

## Engineering interpretation and limits

The concrete disclosure is frequency-selective gain and phase shaping with
adjustable contours. The grant emphasizes reproducing existing natural bass and
sub-bass rather than replacing those frequencies with generated harmonics.

The application's schematic shows op-amps, resistors and capacitors, with no
explicit envelope detector or level-driven gain controller. With fixed settings
and ideal linear components, that topology is a linear filter. The patent's use
of "dynamic" and "non-linear" gain versus frequency therefore does not by itself
establish an amplitude-dependent compressor, automatic loudness tracking or
harmonic-generation mechanism. Such behavior would require additional evidence.

The drawings label components but do not give their numerical values. The response plots
do fix the ratios that shape the sound: one set of parts gives the five bass curves of
Figure 8 within 0.14 dB, only the bass resistance moving, and then predicts Figure 9
within 0.4 dB. Figure 8 peaks from 4.3 dB at about 72 Hz to 12.8 dB at about 35 Hz against
1 kHz, Figure 15 from 1.4 dB at about 7 kHz to 4.4 dB at about 17 kHz, falling above that.
The same circuit gives the measured curves of a ZO2 2.3
([hardware](smartvektor-hardware.md)).

The claims about all small speakers, distortion, perceived spaciousness or replacement of
a physical subwoofer are assertions in the disclosure, not measurements reproduced here.

## Downloaded primary sources

- [Application PDF](https://patentimages.storage.googleapis.com/ef/57/d5/fe7caa4217bd73/US20090290728A1.pdf)
- [Grant PDF](https://patentimages.storage.googleapis.com/1b/5b/1c/25ad94e780b9c1/US8787598.pdf)

Local PDFs, extracted text and selected rendered figures are in
`tmp/pdfs/smartvektor/` in this worktree.
