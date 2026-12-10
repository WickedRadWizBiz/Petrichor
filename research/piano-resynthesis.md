# Piano resynthesis research: fully synthesised Piano I

Generated 2026-12-10, revised in round 2. Scope: how to make a modal piano indistinguishable from the Salamander Grand V3 recordings without sample playback.

Conventions
- FINDING = sourced. Each has a link and a verbatim quote that I read. Round-1 quotes came from abstracts or full-text excerpts that Scite returned (tagged "via Scite"). Round-2 quotes come from local files in the Salamander SFZ package, quoted from the file itself (tagged "local file"). I did not read the full text of paywalled papers.
- INFERENCE = my recommendation for this engine. It is not sourced.
- Unverified = no verbatim quote in hand, so it is kept out of the findings and listed in section 8.
- Limits of round 2. Every outbound WebFetch and curl host was refused by the session proxy (arxiv.org, export.arxiv.org, doi.org, pubmed, aes.org, frontiersin.org all failed; hal.science, ccrma, itu.int and springeropen.com were already blocked). WebSearch worked, but it returns paraphrased summaries, not page text, so nothing from it can be quoted. Scite is out of quota. Result: Part B and C items that needed a web source are in section 8, with the leads found; the only new Findings are from local files and one round-1 Scite quote moved into place.

---

## 1. High-resolution analysis and resynthesis (ESPRIT, matrix pencil, HR methods)

### Findings

F1.1 ESPRIT separates components that Fourier analysis cannot, inside a single instrument partial.
- Le Carrou, Gautier & Badeau (2009), Acta Acustica, https://doi.org/10.3813/aaa.918202 (via Scite)
- "These sympathetic modes generate the presence of multiple spectral components in each partial of the tone. Resolution of Fourier analysis does not permit their identification. A high resolution Method, called ESPRIT, is used to separate the spectral components which are very close one to another."

F1.2 Model order must be chosen explicitly, and underestimating it biases the result.
- Badeau, David & Richard (2006), IEEE TSP, https://doi.org/10.1109/tsp.2005.861899 (via Scite)
- "it is well known that under-evaluating the model order biases the estimation. In this paper, we analyze the perturbation induced by an erroneous model order, and we present an error bound for the estimated parameters. Based on this theoretical framework, we propose a new method for selecting an appropriate modeling order, which consists in minimizing the error bound."

F1.3 ESPRIT can be extended beyond constant-amplitude damped sinusoids.
- Badeau, David & Richard (2006), IEEE TSP, https://doi.org/10.1109/tsp.2006.870556 (via Scite)
- "We show that this Polynomial Amplitude Complex Exponentials (PACE) model is the most general model tractable by high resolution methods."

F1.4 High-resolution methods assume constant-frequency sinusoids.
- Neri, Depalle & Badeau (2021), DAFx, https://doi.org/10.23919/dafx51585.2021.9768262 (via Scite)
- "high-resolution methods estimate superimposed components with accuracy close to the theoretical limits, but only for sinusoids with constant frequencies."

F1.5 Beating and two-stage decay are a pair of damped sinusoids per partial.
- Bank, Avanzini, Borin et al. (2003), EURASIP JASP, https://doi.org/10.1155/s1110865703304093 (via Scite)
- "The idea comes from the observation that the behavior of two coupled strings can be described by a pair of exponentially damped sinusoids [40]." ([40] is Weinreich 1977.)
- "Five to ten resonators have been found to be enough for high-quality sound synthesis." The resonators are added only for "those partials whose beating and two-stage decay are prominent. The others will have simple exponential decay."
- "A robust way of calculating decay times is fitting a line by linear regression on the logarithm of the amplitude envelopes."

F1.6 The attack's non-modal part gets in the way of fitting modes near onset.
- Masuyama, Kusano & Yatabe (2019), Acoust. Sci. Tech., https://doi.org/10.1250/ast.40.186 (via Scite)
- "their accurate decomposition around the onset is not an easy task, especially when the sounds have sharp onsets and contain the non-modal percussive components such as the attack."

F1.7 Fast sequential LS decomposition into sines plus residual has been applied to a real piano note.
- David & Badeau (2007), ASPAA, https://doi.org/10.1109/aspaa.2007.4392992 (via Scite)
- "The technique is extended to basis of exponentially increasing or decreasing frequency components, which provides a fast and enhanced decomposition of rapidly varying segments of the sound. Finally, the proposed method is successfully applied to a real piano note."

F1.8 Laroche & Meillier: one excitation signal drives several piano filters.
- https://doi.org/10.1109/89.279282 (via Scite)
- "it is possible to calculate a single excitation signal that, when fed into different filters, generates very accurate synthetic tones."

F1.9 The Salamander package has only 30 sampled keys. Every other key is the nearest sampled key transposed by the sampler.
- Salamander SFZ, `Data/region.txt`, file:///home/user/sfzinstruments/salamandergrandpiano/Data/region.txt (local file)
- "lokey=23 hikey=25 pitch_keycenter=24 ... sample=C1$VEL.$EXT"; "region_label=29 ... lokey=104 hikey=106 pitch_keycenter=105 sample=A7$VEL.$EXT"; "region_label=30 ... lokey=107 hikey=108 pitch_keycenter=108 sample=C8$VEL.$EXT" (regions 01 to 30).
- README, file:///home/user/sfzinstruments/salamandergrandpiano/README.md line 8 (local file): "16 Velocity layers Sampled in minor thirds from the lowest A."
- Reading the file: regions are three keys wide with the centre key sampled (A0 covers 21-22 only, C8 covers 107-108), so the sampler moves a sample by at most one semitone, up or down. The Petrichor engine has to supply all 88 keys. The recordings are the reference only on the 30 sampled keys, so "indistinguishable" on the 58 other keys is judged against the sampler's own transposed output, which is itself a shifted sample.

### Inference (not sourced)
- Poles (frequency and damping) are properties of the string, bridge and soundboard. They should not change with velocity. Amplitudes, phases and the hammer spectrum do change.
- Fit the poles once per key by pooling the 16 layers (joint ESPRIT or a shared-pole nonlinear least-squares refinement). Per-layer, per-partial complex amplitudes then follow by linear least squares on the fixed poles. This is the same shape as the engine's current "unit energy at V = 80 + hardness re-voicing" design, but with pole sharing made explicit.
- ESPRIT can find several components inside one partial (F1.1). A coupled-string partial, as in a piano, has the same structure as the harp's.
- Loud low notes may show a pitch glide. If so, it is a chirp, and F1.4 says constant-frequency HR methods do not cover it. I found no quoted source for the glide, so check the recordings before spending effort on it (section 8).
- F1.8 suggests that one excitation can be shared across keys and velocities.
- Keys between the sampled ones: see Recommendations, item 5. No quoted source covers how published systems handle all 88 keys (section 8).

---

## 2. Physics the model must reproduce, and what listeners notice

### Findings

F2.1 Double decay needs two modes of different bridge coupling. Both unison strings and the two polarisations of a single string produce it.
- Woodhouse (2021), JASA 150(6), https://doi.org/10.1121/10.0009012 (via Scite)
- "Double decays have indeed been reported experimentally in piano notes (Martin, 1947; Weinreich, 1977), and many authors, Weinreich included, have suggested that the double-decay effect is an important ingredient of the sound."
- "The two polarisations of transverse motion in a single string can produce a similar effect."
- "The piano is indeed predicted to show double decays over most of its range."
- "all played notes above about 330 Hz seem likely to produce strong double decays (based on the two string polarisations)."

F2.2 Beating and two-stage decay defined.
- Bank et al. (2003) as F1.5: "beating and two-stage decay, the first refers to an amplitude modulation overlaid on the exponential decay, and the latter means that tone decays are faster in the early part than in the latter."
- "two or three slightly mistuned strings are sounded together when a single piano key is pressed (except for the lowest octave)".

F2.3 Una corda comparison: with all strings struck, beating shows up in spectrograms.
- Miranda Valiente, Squicciarini & Thompson (2024), https://doi.org/10.1088/1742-6596/2909/1/012036 (via Scite)
- "When all strings are struck, the transverse vibration shows beating. This effect is audible and evidenced in the spectrograms, where the amplitude of partials oscillates over time."

F2.4 Tuning and the bridge can create "false beats" and mistuning between unison strings.
- Capleton (2004), JASA, https://doi.org/10.1121/1.1636461 (abstract only, via Scite)
- "'False beats' in a single string partial can be 'inherited' by a partial of the coupled unison's spectrum, and mistunings between the strings can eliminate or reduce the appearance of this inheritance."

F2.5 Longitudinal modes and phantom partials: the physics.
- Bank & Sujbert (2005), JASA, https://doi.org/10.1121/1.1868212 (via Scite)
- "Longitudinal vibration of piano strings greatly contributes to the distinctive character of low piano notes."
- "the main source of phantom partials is the transverse to longitudinal coupling"
- "the longitudinal component of the tone can be treated as a quasi-harmonic spectrum with formantlike peaks at the longitudinal modal frequencies."
- Counter-view: Rokni et al. (2017), https://doi.org/10.1121/1.5006351, "phantom partials can occur in the absence of string motion ... nonlinearity in the non-string components may be responsible for some of the power in the phantom partials."
- Quadratic dependence: Etchenique et al. (2015), https://doi.org/10.1121/1.4916708, "the amplitude of the longitudinal waves are quadratically related to the transverse displacement of the string".

F2.6 Longitudinal components are audible in ABX tests but have a limited range.
- Bank & Lehtonen (2010), JASA-EL, https://doi.org/10.1121/1.3453420 (via Scite)
- "The recorded fortissimo sounds of two grand and one upright pianos have been resynthesized with and without longitudinal components and used in ABX type listening tests. Results suggest that the longitudinal components are audible up to note C5. However, a second test seeking the importance of the difference shows that the effect of longitudinal components for the range A3 − C5 is subtle. This means that modeling the phenomenon up to around note A3 only is acceptable for sound synthesis applications."

F2.7 Inharmonicity: pitch shift and phases are perceptible.
- Anderson & Strong (2005), https://doi.org/10.1121/1.1882963: "pitch increase ranged from approximately two and a half semitones at low fundamental frequencies to an eighth of a semitone at higher fundamental frequencies."
- Galembo, Askenfelt & Cuddy (2001), https://doi.org/10.1121/1.1391246: "Listening tests showed that listeners are able to discriminate between tones having different starting phase relations ... A piano-like inharmonicity gives a characteristic randomizing effect of the phase relations over time in tones starting with nonrandom phase relations."
- Rocchesso & Scalcon (1999), https://doi.org/10.1109/89.784113: "Acoustic piano tones were resynthesized by changing the bandwidth of correct positioning of partials. Cutoff frequencies of inharmonicity for different pitches have been established by psychoacoustic experimentation." Abstract only, with no numbers.

F2.8 Action noise is audible, and sources other than the string differ between touches.
- Goebl, Bresin & Fujinaga (2014), JASA, https://doi.org/10.1121/1.4896461 (via Scite)
- "touch-dependent sound components make sounds with identical hammer velocities but produced with different touch forms clearly distinguishable ... musicians could identify pressed and struck touches. When the finger-key sounds were removed from the sounds, the effect vanished"; "Musicians were able to discriminate between piano tones that contain a key-bottom sound from those that do not."

F2.9 A perceptually weighted loss helps when fitting hammer-string parameters.
- Bensa, Gipouloux & Kronland-Martinet (2005), JASA, https://doi.org/10.1121/1.1929230 (via Scite)
- "The criterion, based on the tristimulus concept, takes into account the spectral energy density in three bands ... The parameters thus estimated provided a better sound quality than the one obtained using a global energetic criterion. Both the sound's attack and its brightness were better preserved."

(Undamped treble strings and sympathetic strings, planned as F2.10+, have no quoted source in hand: see section 8.)

### Inference (not sourced)
- F2.4 implies per-partial beat rates are not a smooth function of partial number or key. Measure them, do not model them smoothly.
- Keep per-partial complex pair (prompt, aftersound) with measured, non-smoothed beat rates. Add a third component only where the data shows it (two polarisations: F2.1 supports it above about 330 Hz).
- F2.6 is the best direct evidence on a perceptual cut-off, but its tones were fortissimo only. For a "listeners cannot tell" target, the ABX-audible limit is C5, so "acceptable" at A3 is not enough.
- Longitudinal and phantom partials: below about C5 add a transverse-to-longitudinal modal path, or fit the phantom lines directly as extra low-level partials. A free-fit extra pole near each predicted sum or difference frequency captures them without modelling the mechanism.
- Cues probably noticed first (no direct ranking study found): attack and action noise (F2.8), beating and double decay (F2.1-2.3), inharmonic pitch and phase behaviour (F2.7), then longitudinal content (F2.6). Section 6 now orders work by measured error instead, since the audit measures the gaps.

---

## 3. The non-partial (stochastic) part as synthesis

### Findings

F3.1 Commuted synthesis moves the soundboard response into an excitation table.
- Bank et al. (2003) summary of Smith & Van Duyne (1995), https://doi.org/10.1155/s1110865703304093 (via Scite): "the soundboard response is stored in an excitation table and fed into a digital waveguide string model. The hammer is modeled as a linear filter whose parameters depend on the hammer-string collision velocity. The hammer filter parameters have to be precalculated and stored for all notes and hammer velocities."
- "The original motivation for commuted synthesis was to avoid the high-order filter which is needed for high quality soundboard modeling."

F3.2 Soundboard can be synthesised by a multirate split: a low-frequency chain plus a short high-frequency residual FIR.
- Same paper: "a target impulse response H_t(z) is calculated by measuring the force-pressure transfer function of a real piano soundboard. Then, this is lowpass-filtered and downsampled by a factor of 8 ... The impulse response of the low-frequency chain is now subtracted from the target response H_t(z) providing a residual response containing energy above 2.2 kHz. This residual response is made minimum phase and windowed to a short length (50 tap)."

F3.3 The modal view of the soundboard, as used in recent physical models.
- Elie, Cotté & Boutillon (2022), Acta Acustica, https://doi.org/10.1051/aacus/2022024 (via Scite): "The calculation of the sound is split into four modules that compute respectively the modal basis of the stiffened soundboard, the string dynamics excited by the hammer, the soundboard dynamics excited by the string vibration, and the sound radiation."
- Soundboard paper by Boutillon and Ege (2013), JSV, https://doi.org/10.1016/j.jsv.2013.03.015 (via Scite): "Above f_lim, most modes appear to be localised, presumably due to the irregularity of the spacing and height of the ribs."
- Attribution caveat: I could not check which of the 2013 JSV Boutillon/Ege papers this DOI is. See section 8. The quote itself is as Scite returned it.

F3.4 Bank & Chabassier review that state-of-the-art digital pianos neglect inaudible phenomena and add perceptually important ones "by signal processing tricks".
- https://doi.org/10.1109/msp.2018.2872349 (via Scite)
- "finding numerically optimized signal processing models that allow sound synthesis in real time by neglecting inaudible phenomena, and adding some perceptually important features by signal processing tricks."

F3.5 Sound-effect synthesis evaluation: additive synthesis reached "not significantly different from the reference" in a listening test.
- Moffat & Reiss (2018), ACM TAP, https://doi.org/10.1145/3165287 (via Scite)
- "The additive synthesizer is the only synthesis method not considered significantly different from the reference sample across all sounds classes."
- Stimuli were general sound effects, not piano (source scope).

F3.7 Salamander's release content: what a note-off adds beyond the decay.
- Salamander README, file:///home/user/sfzinstruments/salamandergrandpiano/README.md lines 9-10 (local file): "Hammer noise releases chromatically sampled in onle one layer." and "String resonance releases in minor thirds in three layers."
- `Salamander Grand Piano V3.sfz` global block (local file): "trigger=release", "note_polyphony=1", "off_time=0.5". That block applies to both `Data/str_res.txt` and `Data/hammer.txt`.
- `Data/hammer.txt` (local file): "group_label=rel", "amp_veltrack=82", "volume=-37", "rt_decay=2"; "<region> region_label=01 key=21 sample=rel1.$EXT" through "region_label=88 key=108 sample=rel88.$EXT". So there are 88 release-noise samples, one per key, in one velocity layer; `ls Samples | grep -c rel` gives 88.
- `Data/str_res.txt` (local file): "<group> group_label=harmL volume=-4 amp_veltrack=94 rt_decay=6 lovel=45", "<group> group_label=harmS amp_veltrack=95 rt_decay=7 hivel=44" and "<group> group_label=harmV3 amp_veltrack=96 rt_decay=2 group=5". Regions run in minor thirds, from "sample=harmLA0.$EXT" (A0) to "lokey=86 hikey=88 pitch_keycenter=87 sample=harmLD#6.$EXT". There is no string-resonance release above key 88.
- The `rt_decay` and `amp_veltrack` values are SFZ settings for the sampler's release-tail level. They are not measured damper times.

F3.8 Salamander's pedal noise: separate samples for pedal down and up, on CC64 changes.
- `Data/pedal.txt` (local file): "group_label=pedalD", "on_locc64=127", "<region> region_label=1 lorand=0 hirand=0.5 sample=pedalD1.$EXT"; "group_label=pedalU", "on_locc64=0", "sample=pedalU1.$EXT"; two random-selected variants each (pedalD1-2, pedalU1-2); "lokey=-1 hikey=-1" (not triggered by any key).

F3.9 The sustain pedal changes the decay of the strings, not just the noise.
- Lehtonen, Välimäki et al. (2007), JASA, https://doi.org/10.1121/1.2756172 (via Scite)
- "The sustain pedal is found to increase the decay time of partials in the middle range of the keyboard".

F3.10 The body and room answer the strike for a long time, at a level well above the noise floor (project measurement, not literature).
- `research/audit-2026-12-10.md` section 2 item 1 (local file, measured with `Tools/hybrid/compare_to_recordings.py`): "At C6 v8, 0.64 s after the strike, the recording still has -70 to -89 dB in the 79-800 Hz bands (the note's fundamental is 1046 Hz), about 20 dB above those bands' noise floor; the synthesis has nothing there (-140 dB)."
- Same file, section 1: from A4 up the early and late third-octave errors are 20-50 dB. The late error is 20.8 dB on average over the 8 measured keys.
- The audit attributes this to "the soundboard, case and room answering the strike, and undamped/sympathetic strings". The audit does not separate the three, so this is an estimate to be tested (recommendation 1).

### Inference (not sourced)
- F3.1 is table playback, so it is not allowed under the no-sample rule unless the table is itself synthesised.
- F3.3 supports a discrete modal soundboard only at low frequency. Above the limit, a statistical model (damped noise with a measured T60 per band) is a plausible replacement. I did not find a quoted source that says noise-like is the right model, so treat it as a hypothesis for the ABX test.
- The sources I could not quote are the SMS decomposition (Serra & Smith 1990). Section 8 holds the unverified material. The deterministic-plus-stochastic split is the idea in Inference 1-3 below; I treat it as my own design until quoted.
- Replace the recorded residual snippet with three synthesised components, each fitted from the Salamander residual (recording minus deterministic resynthesis):
  1. Soundboard "knock": a bank of 10 to 30 fixed low-frequency damped modes (30 to 500 Hz) per key region, with amplitudes proportional to hammer force. Fit with ESPRIT on the first 100 ms of the residual.
  2. Hammer and action noise: filtered noise with a time-varying spectral envelope on ERB or Bark bands (about 24 to 40 bands), with an envelope per velocity layer that is a decaying exponential or gamma shape. About 3 numbers per band and layer.
  3. Key-bottom and finger-key thumps: short, low-passed damped-mode bursts tied to velocity (F2.8).
- The first 5 to 20 ms may need a deterministic broadband pulse (the felt-impact shape) rather than noise. This is a hypothesis to test by ABX.
- Release (F3.7): the recordings contain a release transient for every key and a resonance tail for keys up to 88. A synthesised version needs (a) per-key band envelopes for the damper-fall noise, fitted from `rel*.flac`, and (b) a finite damper-damping trajectory applied to the modes at note-off, so the partials die as in the recordings and not abruptly. Damping-time figures from the literature are in section 8, not in hand.
- Pedal (F3.8, F3.9): fit the pedal down and up noise from `pedalD*`/`pedalU*`, triggered on CC64 changes. Pedal-down should also change the modes' decay times (F3.9).
- Body and room (F3.10): a per-band decaying stereo tail (T60 per third-octave band, with L/R coherence), fitted after subtracting the partials, driven at strike and at damper fall. Method sources (velvet noise, differentiable FDN, Schroeder backward integration) were not quotable this round: section 8.

---

## 4. Perceptual evaluation and how to run a blind test

### Findings

F4.1 Listener count matters.
- Wester, Valentini-Botinhao & Henter (2015), Interspeech, https://doi.org/10.21437/interspeech.2015-689 (via Scite)
- "Our analysis of Blizzard 2013 data shows that for a MOS test measuring naturalness a stable level of significance is only reached when more than 30 listeners are used." The domain is speech.

F4.2 Listeners weight artefacts and discontinuities heavily when judging naturalness.
- Mayo, Clark & King (2011), Speech Communication, https://doi.org/10.1016/j.specom.2010.10.003 (via Scite)
- "listeners place a great deal of perceptual importance on the presence of artifacts and discontinuities in the speech, somewhat less importance on aspects of segmental quality". Speech, so an analogy only.

F4.3 Numeric tolerances (JNDs) for a modal piano.
- None quoted this round. Only qualitative JND evidence is in hand (F2.6, F2.7). The table of Järvelä/McAdams/Gunawan/Grey values is in section 8 as to-do.

### Inference (not sourced)
- Prior piano ABX design on one synthesis component: F2.6 (resynthesised recorded notes with and without the component, then a second test on the size of the difference).
- BS.1116 (small impairments) and MUSHRA (intermediate quality, hidden reference and anchors) are the usual standards for this kind of test. I could not quote them (section 8), so take the exact screening rules from the Recommendations text when they can be read.

Test protocol for "indistinguishable":
1. Use ABX or, better, a forced-choice triangle or 3-AFC test. Target a per-listener proportion correct statistically equal to chance (50 percent for ABX).
2. Present loudness-matched pairs (within 0.1 dB, using the existing `--calibrate` levels). Use identical MIDI velocities and fixed per-key renders. Randomise order.
3. Pre-register stimuli: all 30 sampled keys at three velocities, plus off-sample keys (the other 58, since the recordings only cover the 30 sampled keys: F1.9), plus chords and a short musical excerpt. Include note release (damper fall), release in the treble where strings are undamped, sustain-pedal down and up (F3.8, F3.9) and part-pedalling. Off-sample, release and pedal stimuli are required, since they are where the recordings and the model differ most (F3.7, F3.10).
4. Use at least 30 listeners (F4.1) including trained piano tuners and sound engineers. Include a positive control (a deliberately degraded render, such as a 2 dB spectral error) to prove the test can detect impairments.
5. Report effect size with a confidence interval, not only a p-value. A null result from a small panel is weak evidence.
6. Do the objective metrics first as a gate: 1/3-octave spectral distance, per-partial envelope error, then run listening tests only when the gate passes.

---

## 5. Stereo

### Findings
I found little primary literature that models close-miked stereo piano per partial. Related findings:

F5.1 Radiation pattern depends on velocity and register.
- Rogińska, Mathew & Anderson (2013), https://doi.org/10.1121/1.4800047 (via Scite)
- "The spectral energy generated by and emitted from the instrument is further complicated by the sound production mechanism (hammers, strings), the attack velocity, and results in independently complex behaviors depending on the register of the piano."

F5.2 The perceived sound depends on listening (microphone) position.
- Jenei-Kulcsár & Fiala (2023), https://doi.org/10.3311/ppee.21181 (via Scite)
- "the perceived sound can differ significantly for different listening positions, even for the same harmonic decay pattern."

F5.3 Radiation can be modelled from the soundboard modes upward: Elie et al. (2022) (F3.3) have radiation as the fourth module after the soundboard modal basis.

F5.4 The Salamander recording geometry: a spaced pair, close above the strings.
- README line 11 (local file), file:///home/user/sfzinstruments/salamandergrandpiano/README.md: "Two AKG c414 disposed in an AB position ~12cm above the strings."
- Project measurement (`research/audit-2026-12-10.md` section 2 item 5, local file): "The recording's image is per key and per partial (spaced pair; L/R correlation from +0.70 at A0 to -0.81 at C5); the synthesis uses a key pan plus a generic prompt-minus-aftersound side signal."

Not found this round: Cook et al. 1955 (spatial coherence of diffuse fields), Bader/Plath/Ziemer, Weinzierl et al. 2017, Bank/Zambon/Fontana 2010 (section 8).

### Inference (not sourced)
- Because every partial is a decaying complex mode, each mode can have its own complex stereo gain. Fit the left and right channels with the same shared poles, and store per-partial per-channel complex amplitudes. That models the spaced pair exactly for that partial, because a pure damped mode seen by two microphones differs only by a complex gain.
- The aftersound mode and the prompt mode can have different gains, which reproduces apparent movement of the image as the note decays.
- The noise components (hammer, knock, body tail) need an inter-channel correlation per band (a coherence value from the recording), implemented by mixing two noise sources.
- A spaced pair (F5.4) gives arrival-time differences, which show as a phase slope with frequency across partials. The per-partial complex gain captures that. Do not smooth phase across partials.
- Mono compatibility check: sum L and R of the render and compare it to the sum of the recording.

---

## 6. Recommendations for Petrichor (all inference), ordered by measured error

Measured errors (audit-2026-12-10, section 1, means over 8 keys x 4 velocities): third-octave distance 15.9 dB (attack 6.9, early 20.1, late 20.8); partial envelopes 7.1 dB (4.0 to 17.8, worst at A7); velocity-curve spread 4.7 dB (10.6 at A7). Targets in the brief: third-octave at most 2 dB, partial envelopes at most 1.5 dB.

1. Body, room and undamped-string ringing (largest error: 20 to 50 dB from A4 up; F3.10). Add a per-band decaying stereo tail: T60 and L/R coherence per third-octave band, fitted after subtracting the partials from the recording, driven at strike and at damper fall. Where the strings are undamped in the treble, do not apply a damper on release (the audit lists them among the causes; the damper limit and whether a Yamaha C5 has duplex scaling are unverified, section 8). Extend sympathetic coupling beyond the current A1-G#3 combs and fit it to `harm*.flac` (F3.7). Test: render C6 v8 and compare the 79-800 Hz bands at 0.64 s against the audit numbers.
2. Partial components (4 to 18 dB). Third-pole option per partial with ESTER-style order selection (F1.2), mainly above about 330 Hz (F2.1) and for partials with false beats (F2.4); at most about 5 to 10 extra resonators per key (F1.5). Pool the 16 layers for pole estimation, refine by nonlinear least squares over the full decay, fit damping in the log-amplitude domain (F1.5), then solve amplitudes per layer by linear LS. Weight the loss perceptually (F2.9) and report per-partial error in dB. Add free-fit phantom/longitudinal poles below about C5 (F2.5, F2.6). High-pass the recordings at 16 Hz (zero-phase) before fitting, as the audit says.
3. Synthesised attack (5 to 10 dB over the first 250 ms; the recorded residual is excluded by the no-sample rule). Replace it with the knock bank, banded noise and key-bottom bursts of section 3, fitted to the residual after subtracting the deterministic part (F1.6, F2.8). Test whether the first 5 to 20 ms need a deterministic pulse.
4. Velocity curve (4.7 dB spread, 10.6 at A7). Fit the level offset per key and layer from the recordings as a smooth function of velocity, then verify with `--calibrate 0 1`.
5. Release, pedal and off-sample keys (not yet in the audit; the recordings carry them, F3.7, F3.8, F1.9).
   - Release/damper noise: per-key band envelopes fitted from `rel*.flac`, plus a finite damper damping trajectory on the modes at note-off.
   - Pedal noise: fits of `pedalD*`/`pedalU*`, triggered on CC64 changes, plus the longer decay with pedal down (F3.9).
   - Unsampled keys (58 of 88): interpolate the smooth parameters in log f (inharmonicity B, decay versus frequency, hammer spectrum, level, body); copy the non-smooth ones (beat rates, false beats, third pole) from the nearest sampled key, as the sampler does. Check chromatic runs by ABX.
6. Stereo. Store per-partial complex gain per channel on shared poles. Store per-band interchannel coherence for the noise and the body tail (F5.4). Compare the L/R correlation per key with the audit's +0.70 (A0) to -0.81 (C5).
7. Measuring "indistinguishable". Objective gate as in the brief (1/3-octave distance at most 2 dB, partial envelopes at most 1.5 dB), plus a blind forced-choice test per section 4. A pass needs the positive control detected and the real comparison at chance. JND tolerances from the literature are not in hand this round (F4.3, section 8). Until they are, the brief's 2 dB and 1.5 dB stand as the project's tolerances, and the C5 cut-off for longitudinal content (F2.6) is the only sourced perceptual limit.
8. Order of work, by measured error: (1) body/room and undamped-string ringing, (2) partial components, (3) synthesised attack, (4) velocity curve, (5) release, pedal and off-sample keys, (6) stereo, then the listening test. Item 1 is the biggest gap in the audit (20 dB late error, 40 to 53 dB at C6 and A7), so the blind test will fail on it first if it is left.

---

## 7. Source list

Via Scite (round 1):
- https://doi.org/10.3813/aaa.918202 (Le Carrou, Gautier, Badeau 2009)
- https://doi.org/10.1109/tsp.2005.861899 (Badeau, David, Richard 2006, order selection)
- https://doi.org/10.1109/tsp.2006.870556 (Badeau et al. 2006, PACE)
- https://doi.org/10.23919/dafx51585.2021.9768262 (Neri, Depalle, Badeau 2021)
- https://doi.org/10.1109/aspaa.2007.4392992 (David, Badeau 2007)
- https://doi.org/10.1109/89.279282 (Laroche, Meillier 1994)
- https://doi.org/10.1155/s1110865703304093 (Bank, Avanzini, Borin et al. 2003)
- https://doi.org/10.1109/msp.2018.2872349 (Bank, Chabassier 2019)
- https://doi.org/10.1250/ast.40.186 (Masuyama et al. 2019)
- https://doi.org/10.1121/10.0009012 (Woodhouse 2021, JASA 150(6))
- https://doi.org/10.1088/1742-6596/2909/1/012036 (Miranda Valiente et al. 2024)
- https://doi.org/10.1121/1.1636461 (Capleton 2004)
- https://doi.org/10.1121/1.1868212 (Bank, Sujbert 2005)
- https://doi.org/10.1121/1.5006351 (Rokni et al. 2017)
- https://doi.org/10.1121/1.4916708 (Etchenique et al. 2015)
- https://doi.org/10.1121/1.3453420 (Bank, Lehtonen 2010)
- https://doi.org/10.1121/1.1882963 (Anderson, Strong 2005)
- https://doi.org/10.1121/1.1391246 (Galembo et al. 2001)
- https://doi.org/10.1109/89.784113 (Rocchesso, Scalcon 1999)
- https://doi.org/10.1121/1.4896461 (Goebl et al. 2014)
- https://doi.org/10.1121/1.1929230 (Bensa et al. 2005)
- https://doi.org/10.1121/1.2756172 (Lehtonen et al. 2007)
- https://doi.org/10.1051/aacus/2022024 (Elie et al. 2022)
- https://doi.org/10.1016/j.jsv.2013.03.015 (Boutillon, Ege 2013; attribution to check, section 8)
- https://doi.org/10.1145/3165287 (Moffat, Reiss 2018)
- https://doi.org/10.21437/interspeech.2015-689 (Wester et al. 2015)
- https://doi.org/10.1016/j.specom.2010.10.003 (Mayo et al. 2011)
- https://doi.org/10.1121/1.4800047 (Rogińska et al. 2013)
- https://doi.org/10.3311/ppee.21181 (Jenei-Kulcsár, Fiala 2023)

Local files (round 2, read directly):
- /home/user/sfzinstruments/salamandergrandpiano/README.md (lines 8-11)
- /home/user/sfzinstruments/salamandergrandpiano/Salamander Grand Piano V3.sfz (global block before the includes)
- /home/user/sfzinstruments/salamandergrandpiano/Data/region.txt, Data/hammer.txt, Data/str_res.txt, Data/pedal.txt
- /home/user/Petrichor/research/audit-2026-12-10.md (project measurements, sections 1 and 2)

Round 2 web: no new source was retrieved via WebFetch (network refused). The leads found by WebSearch are in section 8, marked as not quoted.

## 8. Unverified or missing (not in Findings)

Moved out of Findings this round (previously F3.5 and F4.4; text kept here, none of it quoted):
- Serra & Smith (1990), Computer Music Journal 14(4), SMS. A web-search summary (not a quote) says the deterministic part is sinusoids and the stochastic part is magnitude spectral envelopes applied to noise, with the residual formed by subtracting the deterministic part. Beauchamp, Fitz & Rodet (2000), https://doi.org/10.1017/s1355771800005070, compare six such systems including "noise modelling" (that fragment is not enough to support a claim). Restore only with a verbatim quote from https://repositori.upf.edu/items/544323f8-f0d0-4ee6-8824-8a9bac100502 (not fetched).
- ITU-R BS.1116 (ABC/HR, small impairments), MUSHRA BS.1534 (intermediate quality, hidden reference and anchors) and a screening rule (discard listeners who rate the hidden reference below 90 for more than 15 percent of items): from a web-search summary only. Primary PDFs at itu.int (blocked). Restore only with a quote from BS.1534 or a full-text mirror.
- Cramér-Rao bounds for colored noise, https://doi.org/10.1109/tsp.2008.921719 (Badeau et al. 2008): no quote was kept from round 1. The remark that these bounds give a floor for pole estimation is mine.

Round 2 web items not obtainable (WebFetch refused, WebSearch not quotable). Leads only:
- Part-pedaling: Lehtonen, Askenfelt & Välimäki (2009), JASA-EL, PubMed https://www.pubmed.gov/19640015/. A search tool summary (not a quote) says the abstract divides the tone into three stages: initial free vibration, damper-string interaction, final free vibration. Needs the abstract for damping-time figures. Also found by title only: "Simulation of piano sustain-pedal effect by parallel second-order filters" https://dafx.de/paper-archive/details/5mJ31JDQWZTHNiqjmf19mQ, and a 2012 part-pedaling model (Stulov and Lehtonen's group), not opened.
- Boutillon & Ege soundboard: arXiv:1305.3057 "Vibroacoustics of the piano soundboard: Reduced models, mobility synthesis, and acoustical radiation regime", JSV 332, 4261-4279 (2013), found via search listing. Related: arXiv:1210.3948 and arXiv:1212.2323 (Ege, Boutillon, Rébillat). A search summary says low-frequency models treat ribs and panel as a homogeneous orthotropic plate. I did not read what they model above f_lim. Also, I could not tell which of these papers has DOI 10.1016/j.jsv.2013.03.015, so F3.3's attribution to "Boutillon & Ege" needs a check.
- DDSP-Piano: Renault, Mignot & Roebel, JAES 71(9), 552-565 (2023); earlier DAFx 2022 "Differentiable Piano Model for MIDI-to-Audio Performance Synthesis". Links found: https://www.aes.org/e-lib/download.cfm/22231.pdf?ID=22231, https://dafx.de/paper-archive/details/_5jvqdya3I0yV4ZgRQWTPw. No arXiv listing was found. A search summary says the listening test put physical-modelling piano synthesizers above it in quality (not a quote). How it covers all 88 keys is not read.
- Not searched (network closed, and WebSearch cannot give quotes): Askenfelt, "transient components of the piano tone"; piano damper felt/release models; Conklin (JASA 1996); highest damper, undamped strings and duplex scaling (whether the Yamaha C5 has duplex scaling; the damper limit of about F#6); soundboard impulse-response decay; velvet noise (Välimäki et al. 2017); differentiable FDN; Schroeder 1965; Simionato physics-informed differentiable piano; Tellman, Haken & Holloway 1995; Caetano & Rodet 2013; Bank, Zambon & Fontana 2010; Cook et al. 1955; Bader, Plath, Ziemer and Weinzierl et al. 2017; Bensa, Jensen & Kronland-Martinet 2004; Chabassier, Chaigne & Joly 2013; "piano pitch glide tension modulation".
- JND table (item 10): Järvelä on inharmonicity audibility (ARLO 2001) and decay tolerances (JAES 2001); Järvelä's thesis; McAdams, Beauchamp & Meneguzzi 1999 (JASA 105(2)); Gunawan & Sen 2008 (JASA 123(1)); Grey & Moorer 1977; Rocchesso & Scalcon's cutoff values. None retrieved.
- Weinreich 1977 (JASA 62, 1474): cited through Woodhouse and Bank et al. only.
- Smith & Van Duyne 1995 commuted synthesis: via Bank et al. (F3.1) only; primary at ccrma.stanford.edu (blocked).
- Aramaki, Kronland-Martinet et al. piano analysis-synthesis; Conklin's phantom partials; typical dB accuracy of ESPRIT piano resynthesis: not found.
- Damper limit and release behaviour of real pianos (undamped treble strings, duplex scaling, sympathetic coupling beyond G#3): no source in hand. The only data is the Salamander file listing, whose resonance releases stop at key 88 (F3.7); that does not by itself show where the dampers end.
- To finish: allow arxiv.org, doi.org, pubmed, aes.org and dafx.de (plus hal.science, ccrma.stanford.edu, itu.int, springeropen.com) in the session network settings, or restore Scite quota, then rerun items 3 and 6 to 12 of plans/r1-round2.md.
