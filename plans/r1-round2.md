# r1 round 2: fix the judge's findings in research/piano-resynthesis.md

Rules: a Finding needs a link and a verbatim quote you read (arXiv, doi.org landing, pubs.aip.org/IEEE/MDPI abstract, or a
local file); else Inference or section 8. Scite is out of quota: tag new sources "via WebFetch <host>" in section 7. Blocked:
hal.science, ccrma, itu.int, springeropen.com (try link.springer.com, arXiv). Keep section numbers 1-8.

## A. Structural fixes (first, no searching)
1. F3.5 (SMS), F4.4 (BS.1116/MUSHRA): remove from Findings, move text to section 8, leave a one-line Inference pointer in 3 and
   4. Restore only with a verbatim primary quote (repositori.upf.edu PDF for Serra & Smith; any full-text BS.1534 mirror).
2. F1.1 last line, F1.4 "pitch glide is a chirp", F2.4 "Implication": move each to its section's Inference. F1.4 may return only
   with a quoted source (queries: "piano pitch glide tension modulation", "initial pitch glide string tension modulation").
3. F3.3: drop "noise-like ... is the right model". Find Boutillon & Ege on arXiv ("Boutillon Ege vibroacoustics piano
   soundboard reduced models") and quote what they model above f_lim (wave-like/waveguide behaviour).
4. Woodhouse is "(2021), JASA 150(6)": fix F2.1, section 7, and every "2022".
5. Rec 8: replace "3 to 8 dB errors now" with audit section 1 means: third-octave attack 6.9 dB (5.1-9.5), early 20.1, late
   20.8; partial envelopes 7.1 (4.0-17.8 at A7); velocity spread 4.7 (10.6 at A7).

## B. Coverage gaps (search, then add Findings where named)
6. Release/damper and pedal noise -> F3.7+. First quote local primary sources: /home/user/sfzinstruments/salamandergrandpiano/
   README.md lines 8-10 ("Hammer noise releases chromatically sampled in onle one layer", "String resonance releases in minor
   thirds in three layers"); SFZ facts: rel1-rel88.flac one per key, trigger=release (Data/hammer.txt); harmL/harmS/harmV3
   A0-C6 (Data/str_res.txt); pedalD1-2, pedalU1-2 (Data/pedal.txt). Then search "piano damper felt string release model",
   "piano key release noise", "part-pedaling effect piano" (Lehtonen, Askenfelt, Valimaki 2009 JASA-EL), "sustain pedal
   noise", "Askenfelt transient components of the piano tone" (KTH STL-QPSR). Quote any damping-time figures.
7. Undamped treble and sympathetic strings -> F2.10+. Queries: "piano highest damper undamped strings", "duplex scaling
   aliquot piano", "Conklin design and tone in the mechanoacoustic piano" (JASA 1996); look in Lehtonen 2007 for a quote on
   undamped strings. Verify the damper limit (about F#6) and whether a Yamaha C5 has duplex scaling, else section 8.
8. Body and room ring-down -> F3.8+. Quote audit section 2 item 1 as a project measurement (C6 v8, 0.64 s, 79-800 Hz at -70
   to -89 dB, ~20 dB above floor; synthesis -140 dB). Search "piano soundboard impulse response decay time", "late
   reverberation velvet noise" (Valimaki et al. 2017, MDPI Appl. Sci.), "differentiable feedback delay network" (arXiv),
   Schroeder 1965 backward integration (JASA). Quote per-band T60 estimation and tail synthesis methods.
9. Keys between sampled ones -> F1.9+. Quote local Data/region.txt ("lokey=23 hikey=25 pitch_keycenter=24 ... sample=C1"):
   the sampler transposes the nearest sampled key by at most +-1 semitone. Search "DDSP-Piano Renault Mignot Roebel"
   (arXiv/JAES 2023), "physics-informed differentiable piano Simionato" (arXiv), "timbre morphing additive synthesis"
   (Tellman, Haken, Holloway 1995; Caetano & Rodet 2013). Quote how each covers all 88 keys.

## C. Thin areas
10. Q4 JNDs -> section 4, small table with quotes. Queries: "Jarvelainen audibility inharmonicity stringed instrument"
    (ARLO 2001), "Jarvelainen Tolonen perceptual tolerances decay parameters" (JAES 2001), "Jarvelainen beating two-stage
    decay dual-polarization", Jarvelainen PhD thesis (aaltodoc.aalto.fi); McAdams, Beauchamp & Meneguzzi 1999 JASA 105(2);
    Gunawan & Sen 2008 JASA 123(1); Grey & Moorer 1977. Retry Rocchesso & Scalcon cutoff values via an author PDF.
11. Q5 stereo -> section 5. Quote README line 11 (AKG C414 AB pair ~12 cm above the strings). Search "spatial coherence
    diffuse field spaced microphones" (Cook et al. 1955 JASA), "grand piano radiation microphone array" (Bader/Plath/Ziemer;
    Weinzierl et al. 2017 anechoic database), "modal-based real-time piano synthesizer" (Bank, Zambon, Fontana 2010 TASLP).
12. Q3 piano attack/noise -> section 3. Fetch arxiv.org/abs/2409.06513 and quote it; also "hybrid resynthesis hammer-string
    interaction piano" (Bensa, Jensen, Kronland-Martinet 2004 EURASIP), "piano hammer noise neural synthesis", Chabassier,
    Chaigne & Joly 2013 JASA abstract.

## D. Recommendations (section 6)
13. Reorder by measured error: (1) body/room and undamped-string ringing (20-50 dB from A4 up), (2) partial components,
    (3) synthesised attack, (4) velocity curve, (5) stereo, then the listening test. Rewrite rec 8 to match.
14. Add recs (Inference, each citing its new F-items): release/damper noise from fits to rel*.flac (per-key band envelopes
    plus a finite damper damping trajectory on the modes); pedal noise from pedalD/U fits on CC64 changes; undamped treble
    keys stay undamped on release, and sympathetic coupling extends beyond the A1-G#3 combs, fitted to harm*.flac; a
    per-band decaying stereo body/room tail (T60 and L/R coherence per third-octave band, fitted after subtracting partials),
    driven at strike and damper fall; unsampled keys: interpolate smooth parameters in log f (B, decay vs f, hammer spectrum,
    level, body), copy non-smooth ones (beat rates, false beats, third pole) from the nearest sampled key, ABX chromatic runs.
15. Rec 7 gets JND tolerances (item 10); section 4 protocol adds release, pedal, off-sample stimuli. Update sections 7 and 8;
    final pass: every Finding has link + quote and no unsourced gloss.
