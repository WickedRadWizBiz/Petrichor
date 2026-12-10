# Piano resynthesis research: fully synthesised Piano I

Generated 2026-12-10. Scope: how to make a modal piano indistinguishable from the Salamander Grand V3 recordings without sample playback.

Conventions
- FINDING = sourced. Each has a link and a verbatim quote. Quotes come from abstracts or full-text excerpts that Scite returned. I did not read the full text of paywalled papers.
- INFERENCE = my recommendation for this engine. It is not sourced.
- Unverified = I could not get a verbatim quote, so it is kept out of the findings and listed in section 8.
- Limits of this pass. Scite's quota ran out partway through. WebFetch could not reach hal.science, ccrma.stanford.edu, itu.int or springeropen.com (DNS blocked in this session), so the CCRMA, ITU-R and SMS primary texts were not read. Bank's thesis was not reached.

---

## 1. High-resolution analysis and resynthesis (ESPRIT, matrix pencil, HR methods)

### Findings

F1.1 ESPRIT separates components that Fourier analysis cannot, inside a single instrument partial.
- Le Carrou, Gautier & Badeau (2009), Acta Acustica, https://doi.org/10.3813/aaa.918202
- "These sympathetic modes generate the presence of multiple spectral components in each partial of the tone. Resolution of Fourier analysis does not permit their identification. A high resolution Method, called ESPRIT, is used to separate the spectral components which are very close one to another."
- Their object is a harp, not a piano. The multi-component-per-partial structure is the same one that coupled piano strings produce.

F1.2 Model order must be chosen explicitly, and underestimating it biases the result.
- Badeau, David & Richard (2006), IEEE TSP, https://doi.org/10.1109/tsp.2005.861899
- "it is well known that under-evaluating the model order biases the estimation. In this paper, we analyze the perturbation induced by an erroneous model order, and we present an error bound for the estimated parameters. Based on this theoretical framework, we propose a new method for selecting an appropriate modeling order, which consists in minimizing the error bound."
- The full-text excerpt shows the ESTER criterion compared with AIC, MDL, EDC, a gap criterion and others, "on synthetic signals and on a piano signal".

F1.3 ESPRIT can be extended beyond constant-amplitude damped sinusoids.
- Badeau, David & Richard (2006), IEEE TSP, https://doi.org/10.1109/tsp.2006.870556
- "We show that this Polynomial Amplitude Complex Exponentials (PACE) model is the most general model tractable by high resolution methods."
- Cramér-Rao bounds for frequencies, damping, amplitudes and phases in colored noise: https://doi.org/10.1109/tsp.2008.921719. These bounds give the floor on how well a per-partial pole can be estimated.

F1.4 Frequency-varying (chirp) components need a different estimator.
- Neri, Depalle & Badeau (2021), DAFx, https://doi.org/10.23919/dafx51585.2021.9768262
- "high-resolution methods estimate superimposed components with accuracy close to the theoretical limits, but only for sinusoids with constant frequencies."
- Piano pitch glide on loud low notes is a chirp.

F1.5 Beating and two-stage decay are exactly a pair of damped sinusoids per partial.
- Bank, Avanzini, Borin et al. (2003), EURASIP JASP, https://doi.org/10.1155/s1110865703304093
- "The idea comes from the observation that the behavior of two coupled strings can be described by a pair of exponentially damped sinusoids [40]." ([40] is Weinreich 1977.)
- "Five to ten resonators have been found to be enough for high-quality sound synthesis." The resonators are added only for "those partials whose beating and two-stage decay are prominent. The others will have simple exponential decay."
- Decay-time estimation: "A robust way of calculating decay times is fitting a line by linear regression on the logarithm of the amplitude envelopes."

F1.6 The attack's non-modal part gets in the way of fitting modes near onset.
- Masuyama, Kusano & Yatabe (2019), Acoust. Sci. Tech., https://doi.org/10.1250/ast.40.186
- "their accurate decomposition around the onset is not an easy task, especially when the sounds have sharp onsets and contain the non-modal percussive components such as the attack."

F1.7 Fast sequential LS decomposition into sines plus residual has been applied to a real piano note.
- David & Badeau (2007), ASPAA, https://doi.org/10.1109/aspaa.2007.4392992
- "The technique is extended to basis of exponentially increasing or decreasing frequency components, which provides a fast and enhanced decomposition of rapidly varying segments of the sound. Finally, the proposed method is successfully applied to a real piano note."

F1.8 Laroche & Meillier: one excitation signal drives several piano filters.
- https://doi.org/10.1109/89.279282
- "it is possible to calculate a single excitation signal that, when fed into different filters, generates very accurate synthetic tones."
- This is relevant to sharing residuals across velocities and keys.

### What I could not source
Aramaki & Kronland-Martinet's coupled-string work, a typical dB accuracy figure for ESPRIT piano resynthesis, and a source on sharing poles across velocities. Scite did not return these. The ASPAA, Bensa and Laroche papers are the closest. See section 8.

### Inference (not sourced)
- Poles (frequency and damping) are properties of the string, bridge and soundboard. They should not change with velocity. Amplitudes, phases and the hammer spectrum do change.
- Fit the poles once per key by pooling the 16 layers (joint ESPRIT or a shared-pole nonlinear least-squares refinement).
- Per-layer, per-partial complex amplitudes then follow by linear least squares on the fixed poles.
- This is the same shape as the engine's current "unit energy at V = 80 + hardness re-voicing" design, but with pole sharing made explicit.

---

## 2. Physics the model must reproduce, and what listeners notice

### Findings

F2.1 Double decay needs two modes of different bridge coupling. Both unison strings and the two polarisations of a single string produce it.
- Woodhouse (2022), JASA, https://doi.org/10.1121/10.0009012
- "Double decays have indeed been reported experimentally in piano notes (Martin, 1947; Weinreich, 1977), and many authors, Weinreich included, have suggested that the double-decay effect is an important ingredient of the sound."
- "The two polarisations of transverse motion in a single string can produce a similar effect."
- "The piano is indeed predicted to show double decays over most of its range."
- "all played notes above about 330 Hz seem likely to produce strong double decays (based on the two string polarisations)."

F2.2 Beating and two-stage decay defined.
- Bank et al. (2003) as above: "beating and two-stage decay, the first refers to an amplitude modulation overlaid on the exponential decay, and the latter means that tone decays are faster in the early part than in the latter."
- "two or three slightly mistuned strings are sounded together when a single piano key is pressed (except for the lowest octave)".

F2.3 Una corda comparison: with all strings struck, beating shows up in spectrograms. With one string, the decay is more even.
- Miranda Valiente, Squicciarini & Thompson (2024), https://doi.org/10.1088/1742-6596/2909/1/012036
- "When all strings are struck, the transverse vibration shows beating. This effect is audible and evidenced in the spectrograms, where the amplitude of partials oscillates over time."

F2.4 Tuning and the bridge can create "false beats" and mistuning between unison strings.
- Capleton (2004), JASA, https://doi.org/10.1121/1.1636461 (abstract only)
- "'False beats' in a single string partial can be 'inherited' by a partial of the coupled unison's spectrum, and mistunings between the strings can eliminate or reduce the appearance of this inheritance."
- Implication: per-partial beat rates are not a smooth function of partial number or key. Measure them, do not model them smoothly.

F2.5 Longitudinal modes and phantom partials: the physics.
- Bank & Sujbert (2005), JASA, https://doi.org/10.1121/1.1868212
- "Longitudinal vibration of piano strings greatly contributes to the distinctive character of low piano notes."
- "the main source of phantom partials is the transverse to longitudinal coupling"
- "the longitudinal component of the tone can be treated as a quasi-harmonic spectrum with formantlike peaks at the longitudinal modal frequencies."
- Counter-view, which affects whether phantoms are all string-borne: Rokni et al. (2017), https://doi.org/10.1121/1.5006351, "phantom partials can occur in the absence of string motion ... nonlinearity in the non-string components may be responsible for some of the power in the phantom partials."
- Quadratic dependence on transverse displacement: Etchenique et al. (2015), https://doi.org/10.1121/1.4916708, "the amplitude of the longitudinal waves are quadratically related to the transverse displacement of the string".

F2.6 Longitudinal components are audible in ABX tests but have a limited range.
- Bank & Lehtonen (2010), JASA-EL, https://doi.org/10.1121/1.3453420
- "The recorded fortissimo sounds of two grand and one upright pianos have been resynthesized with and without longitudinal components and used in ABX type listening tests. Results suggest that the longitudinal components are audible up to note C5. However, a second test seeking the importance of the difference shows that the effect of longitudinal components for the range A3 − C5 is subtle. This means that modeling the phenomenon up to around note A3 only is acceptable for sound synthesis applications."
- This is the best direct evidence on a perceptual cut-off. The tones were fortissimo only. For a "listeners cannot tell" target, the ABX-audible limit is C5, so "acceptable" at A3 is not enough.

F2.7 Inharmonicity: pitch shift and phases are perceptible.
- Anderson & Strong (2005), https://doi.org/10.1121/1.1882963: "pitch increase ranged from approximately two and a half semitones at low fundamental frequencies to an eighth of a semitone at higher fundamental frequencies."
- Galembo, Askenfelt & Cuddy (2001), https://doi.org/10.1121/1.1391246: "Listening tests showed that listeners are able to discriminate between tones having different starting phase relations ... A piano-like inharmonicity gives a characteristic randomizing effect of the phase relations over time in tones starting with nonrandom phase relations."
- Rocchesso & Scalcon (1999), https://doi.org/10.1109/89.784113: "Acoustic piano tones were resynthesized by changing the bandwidth of correct positioning of partials. Cutoff frequencies of inharmonicity for different pitches have been established by psychoacoustic experimentation." Abstract only, with no numbers. I did not recover the cutoff values.

F2.8 Action noise is audible, and sources other than the string differ between touches.
- Goebl, Bresin & Fujinaga (2014), JASA, https://doi.org/10.1121/1.4896461
- "touch-dependent sound components make sounds with identical hammer velocities but produced with different touch forms clearly distinguishable ... musicians could identify pressed and struck touches. When the finger-key sounds were removed from the sounds, the effect vanished"; "Musicians were able to discriminate between piano tones that contain a key-bottom sound from those that do not."

F2.9 A perceptually weighted loss helps when fitting hammer-string parameters.
- Bensa, Gipouloux & Kronland-Martinet (2005), JASA, https://doi.org/10.1121/1.1929230
- "The criterion, based on the tristimulus concept, takes into account the spectral energy density in three bands ... The parameters thus estimated provided a better sound quality than the one obtained using a global energetic criterion. Both the sound's attack and its brightness were better preserved."

### Inference (not sourced)
- Keep: per-partial complex pair (prompt, aftersound) with measured, non-smoothed beat rates (F2.4). Add a third component only where the data shows it (two polarisations: Woodhouse F2.1 supports it above about 330 Hz).
- Longitudinal and phantom partials: below about C5 add a transverse-to-longitudinal modal path, or fit the phantom lines directly as extra low-level partials from the analysis. The Salamander recordings already contain them, so a free-fit extra pole near each predicted sum or difference frequency captures them without modelling the mechanism.
- Which cues are probably noticed first (ranked from the sources above, with no direct ranking study found): attack and action noise (F2.8), beating and double decay (F2.1-2.3), inharmonic pitch and phase behaviour (F2.7), then longitudinal content (F2.6).

---

## 3. The non-partial (stochastic) part as synthesis

### Findings

F3.1 Commuted synthesis moves the soundboard response into an excitation table.
- Bank et al. (2003) summary of Smith & Van Duyne (1995): "the soundboard response is stored in an excitation table and fed into a digital waveguide string model. The hammer is modeled as a linear filter whose parameters depend on the hammer-string collision velocity. The hammer filter parameters have to be precalculated and stored for all notes and hammer velocities." https://doi.org/10.1155/s1110865703304093
- "The original motivation for commuted synthesis was to avoid the high-order filter which is needed for high quality soundboard modeling."
- This is table playback, so it is not allowed under the no-sample rule unless the table is itself synthesised (see inference).

F3.2 Soundboard can be synthesised by a multirate split: a low-frequency chain plus a short high-frequency residual FIR.
- Same paper: "a target impulse response H_t(z) is calculated by measuring the force-pressure transfer function of a real piano soundboard. Then, this is lowpass-filtered and downsampled by a factor of 8 ... The impulse response of the low-frequency chain is now subtracted from the target response H_t(z) providing a residual response containing energy above 2.2 kHz. This residual response is made minimum phase and windowed to a short length (50 tap)."

F3.3 The modal view of the soundboard, as used in recent physical models.
- Elie, Cotté & Boutillon (2022), Acta Acustica, https://doi.org/10.1051/aacus/2022024: "The calculation of the sound is split into four modules that compute respectively the modal basis of the stiffened soundboard, the string dynamics excited by the hammer, the soundboard dynamics excited by the string vibration, and the sound radiation."
- Boutillon & Ege (2013), https://doi.org/10.1016/j.jsv.2013.03.015: "Above f_lim, most modes appear to be localised, presumably due to the irregularity of the spacing and height of the ribs." Soundboard modes become dense and localised above a limit frequency, so a discrete modal model is only sensible at low frequency and noise-like behaviour is the right model above it.

F3.4 Bank & Chabassier review that state-of-the-art digital pianos neglect inaudible phenomena and add perceptually important ones "by signal processing tricks".
- https://doi.org/10.1109/msp.2018.2872349
- "finding numerically optimized signal processing models that allow sound synthesis in real time by neglecting inaudible phenomena, and adding some perceptually important features by signal processing tricks."

F3.5 Deterministic plus stochastic: the SMS decomposition.
- Serra & Smith (1990), Computer Music Journal 14(4). I could not retrieve a verbatim quote. A web-search summary (not a quote) says the deterministic part is sinusoids and the stochastic part is magnitude spectral envelopes applied to noise, with the residual formed by subtracting the deterministic part. See section 8. Beauchamp, Fitz & Rodet (2000), https://doi.org/10.1017/s1355771800005070, compare six such systems, including "noise modelling".

F3.6 Sound-effect synthesis evaluation: additive synthesis reached "not significantly different from the reference" in a listening test.
- Moffat & Reiss (2018), ACM TAP, https://doi.org/10.1145/3165287
- "The additive synthesizer is the only synthesis method not considered significantly different from the reference sample across all sounds classes."
- Stimuli were general sound effects, not piano.

### Inference (not sourced)
Replace the recorded residual snippet with three synthesised components, each fitted from the Salamander residual (recording minus deterministic resynthesis):
1. Soundboard "knock": a bank of 10 to 30 fixed low-frequency damped modes (30 to 500 Hz) per key region, with amplitudes proportional to hammer force. Fit with ESPRIT on the first 100 ms of the residual. This is a small commuted-synthesis-like term and it is key-independent apart from the driving force, since the soundboard is shared.
2. Hammer and action noise: filtered noise with a time-varying spectral envelope on ERB or Bark bands (about 24 to 40 bands), with an envelope per velocity layer that is a decaying exponential or gamma shape. Store about 3 numbers per band and layer.
3. Key-bottom and finger-key thumps: short, low-passed damped-mode bursts tied to velocity (F2.8).
- Matching only the spectral envelope may not be enough for the attack. Listeners are sensitive to its temporal fine structure, so the first 5 to 20 ms may need a deterministic broadband pulse (the hammer's felt-impact shape) rather than noise. This is a hypothesis to test by ABX.

---

## 4. Perceptual evaluation and how to run a blind test

### Findings

F4.1 Prior example of a piano ABX design on a single synthesis component: see F2.6. Resynthesised recorded notes from three pianos were compared with and without the component, and a second test asked how large the difference was.

F4.2 Listener count matters.
- Wester, Valentini-Botinhao & Henter (2015), Interspeech, https://doi.org/10.21437/interspeech.2015-689
- "Our analysis of Blizzard 2013 data shows that for a MOS test measuring naturalness a stable level of significance is only reached when more than 30 listeners are used." The domain is speech, but the statistical point carries over.

F4.3 Listeners weight artefacts and discontinuities heavily when judging naturalness.
- Mayo, Clark & King (2011), Speech Communication, https://doi.org/10.1016/j.specom.2010.10.003
- "listeners place a great deal of perceptual importance on the presence of artifacts and discontinuities in the speech, somewhat less importance on aspects of segmental quality".
- Speech, so an analogy only.

F4.4 Standards (from a web-search summary, not read at source): ITU-R BS.1116 (ABC/HR) is intended for small impairments. MUSHRA (BS.1534) is for intermediate quality and uses a hidden reference and anchors. A common screening rule is to discard listeners who rate the hidden reference below 90 for more than 15 percent of items. I could not retrieve a verbatim quote from the Recommendations, so treat this as unverified (section 8).

### Inference (not sourced)
Test protocol for "indistinguishable":
1. Use ABX or, better, a forced-choice triangle or 3-AFC test. Target a per-listener proportion correct statistically equal to chance (50 percent for ABX).
2. Present loudness-matched pairs (within 0.1 dB, using the existing `--calibrate` levels). Use identical MIDI velocities and fixed per-key renders. Randomise order.
3. Pre-register stimuli: all 30 sampled keys at three velocities, plus off-sample keys (interpolated), plus chords and a short musical excerpt. Include pedal and release behaviour, since the sustain pedal changes decay (Lehtonen et al. 2007, https://doi.org/10.1121/1.2756172: "The sustain pedal is found to increase the decay time of partials in the middle range of the keyboard").
4. Use at least 30 listeners including trained piano tuners and sound engineers. Include a positive control (a deliberately degraded render, such as a 2 dB spectral error) to prove the test can detect impairments.
5. Report effect size with a confidence interval, not only a p-value. A null result from a small panel is weak evidence.
6. Do the objective metrics first as a gate: 1/3-octave spectral distance, per-partial envelope error, then run listening tests only when the gate passes.

---

## 5. Stereo

### Findings
I found little primary literature that models close-miked stereo piano per partial. Related findings:

F5.1 Radiation pattern depends on velocity and register.
- Rogińska, Mathew & Anderson (2013), https://doi.org/10.1121/1.4800047
- "The spectral energy generated by and emitted from the instrument is further complicated by the sound production mechanism (hammers, strings), the attack velocity, and results in independently complex behaviors depending on the register of the piano."

F5.2 The perceived sound depends on listening (microphone) position.
- Jenei-Kulcsár & Fiala (2023), https://doi.org/10.3311/ppee.21181
- "the perceived sound can differ significantly for different listening positions, even for the same harmonic decay pattern."

F5.3 Radiation can be modelled from the soundboard modes upward.
- Elie et al. (2022) above: radiation is the fourth module after the soundboard modal basis.

### Inference (not sourced)
- Because every partial is a decaying complex mode, each mode can have its own complex stereo gain. Fit the left and right channels with the same shared poles, and store per-partial per-channel complex amplitudes (so inter-channel level difference and phase difference per partial). That models a coincident or spaced pair exactly for that partial, because a pure damped mode seen by two microphones differs only by a complex gain.
- The aftersound mode and the prompt mode can have different gains, which reproduces apparent movement of the image as the note decays. This is also a cheap way to match what the recording does.
- The noise components (hammer, knock) need an inter-channel correlation per band (a coherence value from the recording), implemented by mixing two noise sources.
- Spaced-pair arrival-time differences show up as a phase slope with frequency across partials. The per-partial complex gain captures that automatically. Do not smooth phase across partials.
- Mono compatibility check: sum L and R of the render and compare it to the sum of the recording.

---

## 6. Recommendations for Petrichor (all inference)

1. Components per partial. Default 2 complex poles (prompt and aftersound), as now. Allow a third pole per partial where the analysis finds it, using ESTER-style order selection (F1.2) on each partial's band-passed signal. Expect this mainly above about 330 Hz (two polarisations, F2.1) and in partials with false beats (F2.4). Use at most about 5 to 10 extra resonators per key for "prominent" cases, as Bank et al. found sufficient (F1.5).
2. Fitting. Pool the 16 velocity layers for pole estimation and refine by nonlinear least squares over the full decay, then solve amplitudes per layer by linear least squares. Fit the pole damping in the log-amplitude domain so late decay is as accurate as early decay. Weight the loss perceptually (tristimulus-like bands, F2.9) and report the error per partial in dB.
3. Phantoms and longitudinal modes. Add free-fit extra poles near predicted sum and difference frequencies below about C5 (F2.6). Validate with an ABX test of the same design as Bank & Lehtonen.
4. Residual as synthesis. Replace the recorded snippet with (a) a low-frequency soundboard-knock mode bank, (b) a banded time-varying noise envelope with a velocity dependence, (c) key-bottom and finger-key thump bursts. Fit each to the residual after subtracting the deterministic part. See section 3, and the caveat that the first milliseconds may need deterministic structure.
5. Stereo. Store per-partial complex gain per channel on shared poles. Store per-band interchannel coherence for the noise.
6. Which cues matter most. Attack and action noise first (F2.8), then beating and double decay (F2.1-F2.3), inharmonic pitch and phase (F2.7), then longitudinal (F2.6). Treat this ordering as a hypothesis to test rather than a result.
7. Measuring "indistinguishable". Objective gate as in the project goal (1/3-octave distance at most 2 dB, partial envelopes at most 1.5 dB), plus a blind forced-choice test per section 4. A pass needs the positive control detected and the real comparison at chance.
8. Suggested order of work: fix the objective error first (pole sharing, third pole, accurate amplitudes), then synthesise the residual, then stereo, then run the listening test. The residual is the part most likely to fail the blind test, because the 3 to 8 dB errors now are probably in the attack and the noise bands.

---

## 7. Source list (all retrieved via Scite unless noted)

- https://doi.org/10.3813/aaa.918202 (Le Carrou, Gautier, Badeau 2009)
- https://doi.org/10.1109/tsp.2005.861899 (Badeau, David, Richard 2006, order selection)
- https://doi.org/10.1109/tsp.2006.870556 (Badeau et al. 2006, PACE)
- https://doi.org/10.1109/tsp.2008.921719 (Badeau et al. 2008, CRB)
- https://doi.org/10.23919/dafx51585.2021.9768262 (Neri, Depalle, Badeau 2021)
- https://doi.org/10.1109/aspaa.2007.4392992 (David, Badeau 2007)
- https://doi.org/10.1109/89.279282 (Laroche, Meillier 1994)
- https://doi.org/10.1155/s1110865703304093 (Bank, Avanzini, Borin et al. 2003)
- https://doi.org/10.1109/msp.2018.2872349 (Bank, Chabassier 2019)
- https://doi.org/10.1250/ast.40.186 (Masuyama et al. 2019)
- https://doi.org/10.1121/10.0009012 (Woodhouse 2022)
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
- https://doi.org/10.1016/j.jsv.2013.03.015 (Boutillon, Ege 2013)
- https://doi.org/10.1017/s1355771800005070 (Beauchamp, Fitz, Rodet 2000)
- https://doi.org/10.1145/3165287 (Moffat, Reiss 2018)
- https://doi.org/10.21437/interspeech.2015-689 (Wester et al. 2015)
- https://doi.org/10.1016/j.specom.2010.10.003 (Mayo et al. 2011)
- https://doi.org/10.1121/1.4800047 (Rogińska et al. 2013)
- https://doi.org/10.3311/ppee.21181 (Jenei-Kulcsár, Fiala 2023)

That is 31 sources with quotes or abstracts. Scite did not run a `verify_papers` or `report_citations` pass because the quota ran out.

## 8. Unverified or missing (dropped from findings)

- Serra & Smith 1990 (SMS): web-search summary only. Primary text is at https://repositori.upf.edu/items/544323f8-f0d0-4ee6-8824-8a9bac100502 (not fetched).
- Smith & Van Duyne 1995 commuted synthesis: described via Bank et al. (F3.1). Primary at https://ccrma.stanford.edu/~jos/pasp05/Commuted_Piano_Synthesis.html (not fetched, host blocked).
- Weinreich 1977 (JASA 62, 1474): cited through Woodhouse and Bank et al. only, not retrieved.
- Aramaki, Kronland-Martinet et al. piano analysis-synthesis: not found by Scite.
- Conklin's phantom partial papers: not retrieved; Bank & Sujbert covers the physics.
- ITU-R BS.1116 and BS.1534: summaries only. Primary PDFs at itu.int (host blocked).
- Typical numeric accuracy of ESPRIT piano resynthesis and numeric JNDs for partial amplitude and decay: not found. Rocchesso & Scalcon's cutoff values are in the paper but not in the abstract.
- Close-miked stereo piano modelling: no primary source found. Section 5 inference is my own.
- To finish: allow hal.science, ccrma.stanford.edu, itu.int and springeropen.com in the session network settings, or provide Scite more quota.
