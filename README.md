# Petrichor Piano

Petrichor Piano is a modal piano played inside a storm. Each key is a string built from a bank of modal resonators: for Piano I, a real grand (the Salamander Grand Piano, a Yamaha C5) whose recordings are fitted with damped sinusoids (strings, soundboard body, hammer transients, release and pedal sounds) and resynthesised from those fits, with no recorded audio in the instrument; for Piano II, a Rhodes-style tine. The storm is made of the same physics:

- **Thunder is the hammer strike, with a rumble that bends the low strings.** How hard you play sets how far away the lightning is. A fortissimo is one bright contact overhead; a pianissimo reaches the string muffled by the air, with the hammer's soft re-contacts. Below middle C the thunder's rumble then rolls through the note for a few seconds without adding any sound: during each swell the string's pitch sags a few cents and its tone darkens toward the rumble's spectrum, while its level stays put (within about 1 dB), fading out toward middle C with thunder's register (Rumble, Rumble Decay). There is no separate thunder sound: you hear it all through the string.
- **Wind** either blows beside the piano (*overlay*: roar and whistling wires) or *fuses* into the notes, bending each note's pitch and timbre the way gusts bend a whistle's pitch, with each key moving at its own Strouhal tempo. The fused timbre moves the spectrum, not the level.
- **Rain** either falls beside the piano as a granular texture that listens to your playing and to the wind (*overlay*), or *fuses* into the sound: each drop that lands on a ringing string nudges the pitch of the partials in its impact band for a moment, so the note shimmers from inside without getting louder.

It builds as a VST3, AU and Standalone instrument (JUCE 8) with an offline React UI. The sound comes from a JUCE-free C++17 engine, so you can test it and render audio from the command line without a host.

- 64 voices. A Piano II voice has up to 96 partials of two modes each (prompt and aftersound); a Piano I voice plays up to 320 fitted string modes, beside a shared body bank of 1024 poles and a pool of 1024 strike and release modes. Voices are stolen by kinetic energy.
- Events are sample accurate, because the plug-in splits every block at MIDI timestamps. Modulation runs at a 32-sample control rate, counted from `prepare()`, so the output does not depend on the host's block sizes (see [Control rate and host blocks](#control-rate-and-host-blocks)).
- After `prepare()`, the engine is real-time safe and deterministic: it allocates nothing, takes no locks, and uses fixed seeds.

### Overlay and Fuse

Wind and Rain each have an **Overlay ↔ Fuse** slider. The blend is equal-power: overlay gain $\cos(b\pi/2)$, fuse amount $\sin(b\pi/2)$. On both sides the storm follows the playing (**Storm Follow**, see [Storm follows the playing](#storm-follows-the-playing)).

| | Overlay (left) | Fuse (right) |
|---|---|---|
| **Wind** | The wind is its own sound beside the piano: a roar that follows dynamic pressure ($\propto U^2$) and three wires whistling at $f = St\,U/D$ (`wind_air`). The notes are untouched. Harder, faster playing raises the mean wind (`storm_follow`). | The wind lives inside the notes: each note's pitch follows the local wind like an Aeolian tone ($f \propto U$), gusts tilt its brightness and sweep a resonance through its partials (`wind_pitch`, `wind_timbre`), at the note's own level; the wind the playing raises (`storm_follow`) bends and tilts them further. |
| **Rain** | A texturiser-style layer beside the piano: Marshall-Palmer grains driven by the wind's gusts *and* by the piano: louder playing brings denser, louder drops whose tone leans toward the piano's (`rain_follow`); harder, faster playing also raises the rain rate itself (`storm_follow`). | A shimmer inside the piano sound: every drop kicks the pitch of the ringing partials in its impact band by a fraction of a cent to a few cents, relaxing in 40 ms; on puddles the kicks go sharp, like a bubble's rising chirp. Nothing is added: no hiss, no level. Silent when nothing is sounding. The rain the playing raises (`storm_follow`) lands more, smaller kicks. |
| **Piano I ↔ II** | I: a real grand, resynthesised: the Salamander Yamaha C5's strings, soundboard body and hammer transients as fitted modes, with its release, pedal and string-resonance sounds | II: a Rhodes-style tine piano: harmonic partials with a round fundamental, a bell ping at the attack, pickup "bark" when struck hard, a soft tip and no crack |
| **Thunder** | (no slider: always fused) | The strike is the lightning: velocity is distance, and the crack and the air absorption happen in the hammer-string contact. Below middle C the rumble then modulates the string (Rumble, Rumble Decay): a pitch sag and a darkening during each swell, no sound of its own. |

---

## Signal flow

```text
 MIDI in (all channels)          on-screen keyboard (UI -> native noteOn / noteOff -> lock-free UiNoteQueue)
            \                       /
             v                     v
 PluginProcessor::processBlock   reads the queue at sample 0, splits the block at every MIDI timestamp
             |
             v
 PetrichorEngine::process        control tick every 32 samples
 +-------------------------------------------------------------------------------------------+
 | note-ons -> activity A (velocity, rate) -> U and R raised (Storm Follow, open-loop)       |
 | StormWind     U(t) = U (1 + I G(t)),  G = Kolmogorov noise, corner U / (8.41 L)           |
 |   |  WindState { meanSpeed, speed, gust, gustFactor, intensity }                          |
 |   +--> RainTexture.beginBlock   R(t) -> Lambda -> flux -> Poisson drop events             |
 |   |        fused drops ------------------------> detune kicks on every ringing string     |
 |   +--> PianoVoice x 64      modal string: I = fitted string modes (PianoModel), II = tine |
 |   |      force = (gamma felt pulse + crack) * re-contacts h(t), exp(-alpha f^2 x) per mode |
 |   |      I: + PianoBody (shared): body bank G, strike modes K, release / pedal modes R    |
 |   |      fused wind: pitch (U_key/U)^depth, brightness tilt, band-pass weights (level-held)|
 |   |      fused rain: per-drop detune kicks on the partials in the drop's band              |
 |   |      rumble (< C4): pitch sag + darkening during the swells (level-held)              |
 |   |        +-- equal-power key pan (bass left) -----------------------> piano bus         |
 |   +--> SympatheticResonance free strings ring along (I) ------------------> piano bus     |
 |   +--> RainTexture.render   overlay grains (+ piano follow) -----------> dry bus           |
 |   +--> WindAir              overlay: roar ~ U^2, Aeolian wire whistles at St U / D        |
 |                                   sum -> master gain -> soft knee above 0.8 -> L / R      |
 +-------------------------------------------------------------------------------------------+
             |                                   |
             v                                   v
        host audio out             telemetry (atomics) -> editor timer, 30 Hz -> UI event
```

`d = (127 - V) / 126` is the strike's distance fraction: 0 when the strike is overhead and 1 at the storm's edge.

---

## The mathematics

Atmospheric physics lives in `Source/DSP/Atmosphere.h` (namespace `petrichor::atmos`). The modules call those functions instead of re-deriving the formulas. Every constant quoted below is the value used in the code.

### Rain

#### Marshall-Palmer drop size distribution

$$
N(D) = N_0\, e^{-\Lambda D}, \qquad N_0 = 8000\ \mathrm{m^{-3}\,mm^{-1}}, \qquad \Lambda = 4.1\, R^{-0.21}\ \mathrm{mm^{-1}}
$$

This gives the number of drops per cubic metre per millimetre of diameter. Heavier rain (larger $R$, in mm/h) flattens the exponential, so big drops become more common.

- **Code:** `atmos::marshallPalmerLambda()` and `atmos::marshallPalmerDensity()`. Diameters are limited to 0.1 to 6 mm (`kMinDropMM` and `kMaxDropMM`), because larger drops break up.
- **Sound:** $\Lambda$ sets both how many grains fire and how large each drop is, as described below. For example, $\Lambda$ is 4.10 at 1 mm/h, 2.65 at 8 mm/h and 1.43 at 150 mm/h.

#### Terminal velocity

$$
v_T(D) = \min\!\left(\sqrt{\frac{4\, g\, \rho_w\, D}{3\, \rho_a\, C_d}},\ 9.3\ \mathrm{m/s}\right)
$$

This is the drag-balanced fall speed of a sphere. The code uses $g = 9.81$, $\rho_w = 1000$, $\rho_a = 1.225$ and $C_d = 0.5$.

- **Code:** `atmos::terminalVelocity()`. For example, $v_T(2\ \mathrm{mm}) = 6.54$ m/s.
- **Approximation:** the pure sphere law overestimates the speed of large, flattened drops. The code caps it at the observed 9.3 m/s (Gunn & Kinzer), which applies from $D \approx 4$ mm upward.

#### Wind advection

$$
\mathbf{v} = \mathbf{v}_T + \mathbf{U}, \qquad \lvert \mathbf{v} \rvert = \sqrt{v_T^2 + U^2}, \qquad \sin\theta = \frac{U}{\lvert \mathbf{v} \rvert}
$$

A drop's trajectory is the vector sum of its fall speed and the horizontal wind, so it lands faster and at a slant.

- **Code:** `atmos::impactSpeed()` and `atmos::slantSine()`, called from `RainTexture::spawnGrain()`.
- **Sound:** the impact speed sets each grain's pitch and level. The slant biases the stereo position downwind: `pan = clamp(u (1 - 0.5 sin θ) + 0.6 sin θ)`, where `u` is uniform in [-1, 1].

#### Drop flux and Poisson arrivals

$$
F(R) = \int_{0.1\,\mathrm{mm}}^{6\,\mathrm{mm}} N(D)\, v_T(D)\, dD \quad [\mathrm{drops\ m^{-2}\,s^{-1}}], \qquad
\lambda_g = F \cdot A_c, \qquad P(k) = \frac{(\lambda_g t)^k e^{-\lambda_g t}}{k!}
$$

The distribution gives a concentration, but what you hear is an arrival rate: drops per second through a surface.

- **Code:** `atmos::dropNumberFlux()` computes the integral with Simpson's rule over 32 intervals. `RainTexture::controlTick()` multiplies the flux by a collector area $A_c$ = `kCollectorArea` = 0.015 m² to get a grain rate $\lambda_g$. `RainTexture::beginBlock()`, called once per control tick, draws exponential inter-arrival gaps, $\Delta t = -\ln u / \lambda_g$, so arrivals form a Poisson process; `RainTexture::render()` spawns each drop on its sample. Because the process is memoryless, the pending gap is rescaled when the rate changes.
- **Sound:** about 50 grains/s at 1 mm/h, 104 at 8 mm/h, 153 at 25 mm/h and 276 at 150 mm/h. At most 512 grains sound at once, and at most 8 are spawned per sample.
- **Beyond the spec:** the spec links density to $N(D)$. The code goes one step further and uses the physically correct arrival flux, $N \cdot v_T$.

#### Flux-weighted drop sampling

$$
p(D) \propto N(D)\, v_T(D), \qquad D \in [0.1, 6]\ \mathrm{mm}
$$

Fast drops reach the ground more often than their concentration suggests. A drop that lands is therefore drawn from the flux-weighted spectrum, not from $N(D)$.

- **Code:** `atmos::sampleImpactDiameter()` uses the inverse CDF of the truncated exponential, then accepts the sample with probability $v_T(D)/9.3$, retrying up to 16 times. At $R = 20$ mm/h the mean landing diameter is 0.73 mm, and the tests check the sampled mean against the analytic value to within 1 %.

#### Wind-coupled rain rate

$$
R(t) = R_0 \Bigl(1 + \min\!\bigl(\tfrac{\bar U}{8\ \mathrm{m/s}}, 1\bigr)\,\bigl(g(t) - 1\bigr)\Bigr)^{3c}, \qquad g(t) = 1 + I\, G(t)
$$

The spec links rainfall rate to the absolute amplitude of the wind LFO. $g(t)$ is the storm's gust factor (see "Storm gusts" under Wind), $R_0$ is `rain_rate`, and $c$ is `rain_coupling`. The $\min(\bar U/8, 1)$ term makes the swell depend on there actually being wind: in still air the rain does not breathe.

- **Code:** `RainTexture::controlTick()`, smoothed with a 0.25 s time constant.
- **Sound:** a gust raises $R$, which lowers $\Lambda$ (bigger drops) and raises the flux (denser grains). The gust also raises $U$, which raises the impact speed and makes the texture brighter. In a lull the rain thins to a sparse, low hiss. The tests require a gust (gust factor 1.5, 15 m/s) to more than double the grain rate of a lull (0.6, 6 m/s) and to raise the spectral centroid by more than 30 %.
- **Design choice:** the exponent $3c$ is not a meteorological law. At full coupling, $R$ scales like $U^3$, the same way wind power does.

#### Impact grains

$$
r = \sqrt{r_0^2 + u\,(r_1^2 - r_0^2)}, \qquad
A \propto \Bigl[(D/2)^{1.5}\,\tfrac{\lvert\mathbf v\rvert}{6.5}\Bigr]^{0.7} \min\!\Bigl(1, \frac{0.8\ \mathrm{m}}{r}\Bigr), \qquad
e(t) = A\,\bigl(e^{-t/\tau} - e^{-t/0.25\,\mathrm{ms}}\bigr), \quad \tau = 0.8\ \mathrm{ms} + 1.8\ \tfrac{\mathrm{ms}}{\mathrm{mm}}\, D
$$

Each drop lands somewhere on the ground around the listener, uniformly by area ($p(r) \propto r$, $r_0$ = 0.4 m to $r_1$ = 15 m), so most drops are far away, quiet and dull, and only a few land close enough to be heard as individual "pats" (after Farnell, *Designing Sound*). Kinetic energy grows as $D^3 v^2$, so the amplitude goes as $D^{1.5} v$, compressed by the 0.7 power. The envelope is a difference of exponentials: it swells in over about 0.25 ms instead of switching on, which is what made earlier grains click like gravel on glass.

- **Code:** `impactCentreHz()` and `RainTexture::spawnGrain()`. Each grain is noise shaped two ways and summed:
  - **Body** (0.8): the struck surface's soft "pat", a state-variable band-pass (Q 2) at $500\,\mathrm{Hz}\cdot(1\,\mathrm{mm}/D)^{0.4}$, jittered ×0.8 to ×1.25: lower for bigger drops.
  - **Tick** ($0.45\,\mathrm{clamp}(\lvert\mathbf v\rvert/6.5, 0.1, 2.5)^{0.8}$): the impact's own noise through two one-pole low-passes at $\min(1200\,\lvert\mathbf v\rvert^{0.7},\ 16\,\mathrm{kHz}/(1 + r/1.5\,\mathrm m))$: brighter for faster drops, darker the farther away.
  
  A grain lasts $9.2\,\tau + 4$ ms. `impactCentreHz()` ($700\,\lvert\mathbf v\rvert^{0.75}$ Hz) still sets each drop event's spectral centre for the fused path.
- **Sound:** the centre is about 1.2 kHz for 2 m/s drizzle, 2.9 kHz for a 2 mm drop in still air, and 5.6 kHz for rain driven at 16 m/s. Compared with the old band-passed clicks, at 8 mm/h in a 6 m/s wind the overlay's spectral centroid fell from 5.0 to 2.0 kHz, the share above 4 kHz from 64 % to 10 %, and the fraction of 1 ms frames louder than three times the RMS (clicks) from 2.7 % to 0.26 %.

#### Minnaert bubbles (beyond the spec)

$$
f_M \approx \frac{3.26\ \mathrm{m \cdot Hz}}{a}
$$

A drop landing in standing water can trap an air bubble, which rings at its Minnaert resonance. Here $a$ is the bubble radius in metres.

- **Code:** `atmos::minnaertFrequency()` and `RainTexture::spawnGrain()`. A drop landing within 5 m gets a bubble with probability `rain_surface` × 0.45 if it is larger than 1 mm, or `rain_surface` × 0.1 if smaller. The bubble swells in over 0.5 ms. The bubble radius is 0.25 to 0.6 × D, its decay is $\tau_b = 8\ \mathrm{ms}\sqrt{2000/f}$, and its pitch chirps upward by 15 to 35 % over $4\tau_b$. A bubble of radius 1 mm rings at 3.26 kHz.

#### Hiss bed

Under the overlay grains sits the distant-rain bed, thousands of far drops merged into one diffuse, decorrelated stereo wash. It carries most of the sound of rain, about 10 dB above the near drops. Its noise is tilted between pink and white (about −1.5 dB/octave: half a Kellet pink filter plus 0.15 white), passed through a state-variable low-pass (Q = 0.6) at $1500\,\bar v^{0.65}$ Hz, where $\bar v$ is the mean impact speed, and then a 120 Hz high-pass. Its gain is $0.025\sqrt{\lambda_g/200}\,\sqrt{\bar v/4}$. A lull therefore gives a quiet, dark hiss and a gust a wide, bright one. The rain is scaled by $3.15\,\ell^{1.5}$, where $\ell$ is `rain_level`. Noise is scaled by $\sqrt{f_s/48\,\mathrm{kHz}}$ so levels do not depend on the sample rate. The code is in `RainTexture::controlTick()` and `RainTexture::render()`.

#### Overlay: following the piano

The overlay layer listens to the piano as well as to the wind. The engine measures the dry piano bus every control tick (`PetrichorEngine::controlTick()`):

$$
e(t) = \frac{\mathrm{RMS}}{0.04}\ \text{(10 ms attack, 300 ms release)}, \qquad
f_\mathrm{piano} = \frac{f_s}{2\pi}\sqrt{\frac{E[\dot x^2]}{E[x^2]}}
$$

With $\phi$ = `rain_follow`, the follow factor is $F = (1 - \phi) + \phi\, \min(e, 1.5)$. Each overlay drop sounds with probability $\min(F, 1)$ and is scaled by $\sqrt{\max(F, 1)}$, the hiss by $\sqrt F$, and every grain's centre and the hiss cutoff lean geometrically toward $f_\mathrm{piano}$ by $0.5\,\phi\,\min(e, 1)$. At full follow the overlay is silent when the piano is, as the tests check. Overlay gain is $\cos(b\pi/2)$ of `rain_blend`.

#### Fuse: rain inside the notes

$$
\Delta_m \mathrel{+}= \pm k\, s_d\, \bigl\lvert H_\mathrm{BP}(f_m)\bigr\rvert, \qquad \Delta_m(t) \propto e^{-t/40\ \mathrm{ms}}, \qquad
k = 40\sqrt{\frac{\varphi\,\ell\,\min(\rho, 2)}{\lambda_g}}\ \mathrm{cents}\ (\le 20)
$$

With fuse amount $\varphi = \sin(b\pi/2)$ and texture amount $\ell$, the same drop stream acts on the piano itself, but only on its pitch: fused rain adds no sound and no energy.

- **Drop kicks** (`PetrichorEngine::landDrops()`, `PianoVoice::rainDrop()`): every ringing string feels every drop. A drop kicks the frequency of each mode $m$ by $\pm k\, s_d\, \lvert H_\mathrm{BP}(f_m)\rvert$ cents, where $H_\mathrm{BP}$ is the drop's impact band, a band-pass (Q 0.6) at 0.3 × the drop's centre frequency (about 1 kHz; a soft impactor on a wound string disturbs its warm partials most), and $s_d = \sqrt{\min(A_d / 0.12, 6.25)}$ the compressed drop strength. The kick relaxes with a 40 ms time constant (`PianoVoice::kRainKickSeconds`); the poles follow every control period and return exactly to the plain note once the last kick has died away. Each string draws its own sign; on standing water a drop entrains a bubble with the overlay's odds (`rain_surface` × 0.45 above 1 mm, × 0.1 below), and a bubble's Minnaert tone glides upward, so its kick goes sharp.
- **Depth** (`RainTexture::getFusedKickCents()`): $k$ follows the texture amount, not the number of drops: with $\lambda_g$ drops per second, the shimmer's RMS detune is about $k\sqrt{\lambda_g \tau/2} = 40\sqrt{\varphi\ell\min(\rho,2)\,\tau/2}$ cents in the band ($\tau$ = 40 ms). More rain means more, smaller kicks; heavier rain ($\rho$, the drop-density factor) shimmers a little deeper. Measured at the defaults (rain fused only, `rain_level` 0.35), partials 4 to 16 deviate 1.2 to 1.4 cents RMS from the dry note at A1 and A2 and 0.6 cents at A3, about half the 3-cent discrimination threshold of a 1 kHz tone (see "Design depths" under Thunder); over 14 keys from A0 to C7 at $V$ = 30, 80 and 120 the notes' 300 ms level moves by at most 0.4 dB.
- **What the controls mean, fused:** `rain_level` and `rain_rate` set how deep and how busy the shimmer is, `rain_surface` (puddles) how often it rises (bubbles) rather than wobbling both ways, `rain_coupling` lets the gusts drive it, and the blend sets the fuse amount $\varphi$.
- **Why it cannot run away:** a kick only rotates a mode's pole: the string's energy and the output level are untouched (a test checks a drop changes a voice's energy by less than 0.01 dB), and nothing reads the string's live state. Fused rain is silent when no string sounds. (An earlier version added drop impulses, a hiss excitation and a patter amplitude modulation; the note then swelled by 15 to 25 dB.)

### Wind

#### Spatial gust field (fBm), and how the code replaces it

$$
W(x, y, t) = \sum_{i=0}^{N} a^i\, \mathrm{Noise}\!\left(b^i x,\ b^i y,\ c^i t\right)
$$

**Not implemented as a spatial field.** An octave sum with persistence $a = b^{-H}$ is fractional Brownian motion with Hurst exponent $H$. Its spectrum falls as $f^{-(2H+1)}$, and Kolmogorov's −5/3 law corresponds to $H = 1/3$ ($a \approx 0.79$ for $b = 2$).

The code produces that spectrum directly by filtering noise, in time only (see the next section). Space is represented instead by independent, separately seeded realisations:

- one storm-wide gust signal, and
- one turbulence LFO per voice.

#### Kolmogorov turbulence

$$
E(k) = C\, \varepsilon^{2/3}\, k^{-5/3} \quad\Longrightarrow\quad \lvert H(f) \rvert^2 \propto f^{-5/3} \ \text{above the corner } f_c
$$

**Code:** `KolmogorovNoise` (`KolmogorovNoise.h/.cpp`). It filters white Gaussian noise through a "−5/3 fractional pole" filter:

- **Inertial range:** three first-order pole/zero sections, with poles at 1, √10 and 10 × $f_c$. Each zero sits at $(\sqrt{10})^{5/6} \approx 2.61$ × its pole, so the magnitude falls on average at 5/6 of 20 dB per decade.
- **Dissipation range:** a final plain pole at 12 $f_c$.
- **Design:** the filter is designed once with the bilinear transform and prewarping, at 128 internal steps per hertz of corner frequency. It is normalised to unit output variance.

To move the corner, the code time-warps the internal clock instead of redesigning the filter: each call advances the phase by $128\, f_c\, \Delta t$, and the output is interpolated from the last four internal samples with 4-point Hermite interpolation. When the wind speeds up, the whole spectrum slides up in frequency with its shape and variance unchanged.

The tests require a fitted slope within ±0.25 of −5/3 over $[1.5, 8]\, f_c$ (measured: −1.76), unit variance (measured: 1.00), and a flat spectrum below the corner.

#### Storm gusts (von Kármán)

$$
S_u(f) \propto \left[1 + 70.8 \left(\frac{f L_u}{\bar U}\right)^2\right]^{-5/6}, \qquad
f_\mathrm{corner} = \frac{\bar U}{\sqrt{70.8}\, L_u} = \frac{\bar U}{8.41\, L_u}, \qquad
U(t) = \bar U \bigl(1 + I\, G(t)\bigr)
$$

The storm's large-scale wind is a mean speed $\bar U$ plus von Kármán turbulence $G(t)$, which has unit variance. By Taylor's frozen-turbulence hypothesis, stronger wind or a shorter integral length scale $L_u$ gives faster gusts.

- **Code:** `atmos::vonKarmanCornerHz()` and `StormWind::tick()`. The code uses $I = 0.6 \times$ `turbulence`. The mean glides with a 0.35 s time constant and the turbulence with the engine's 20 ms parameter glide, and the gust factor $1 + I\,G$ is clamped to be at least 0. The corner uses $\max(\bar U, 1\ \mathrm{m/s})$, so even calm air still breathes.
- **Sound:** at the defaults (8 m/s, $L_u$ = 12 m) the corner is 0.079 Hz, which means gusts on roughly a 10-second scale. $U(t)$ and the gust factor drive everything else in the storm: rain rate, wire pitch and every voice's LFO.

#### Strouhal-linked note LFO

$$
f = \frac{St\, U}{L}, \qquad St = 0.2, \qquad L = \frac{c}{f_0},\ c = 343\ \mathrm{m/s}
\quad\Longrightarrow\quad f_\mathrm{LFO}(t) = \frac{St\, U(t)\, f_0}{c}
$$

Each note is treated as an obstacle as large as its own acoustic wavelength. Low keys are big obstacles that shed vortices slowly, and high keys are small ones that shed quickly. Because $U(t)$ is the instantaneous, gusting speed, the LFO itself speeds up in a gust.

- **Code:** `atmos::strouhalFrequency()` and `atmos::noteObstacleLength()`, used in `PianoVoice::controlTick()`. That function drives the voice's own `KolmogorovNoise` with its corner at $f_\mathrm{LFO}$, clamped to 0.02 to 16 Hz.
- **Sound:** at $U$ = 10 m/s the corner is 0.16 Hz at A0 ($L$ = 12.5 m), 1.5 Hz at C4, 12 Hz at C7, and 24 Hz at C8, which the clamp limits to 16 Hz. In the tests, the C7 LFO crosses zero more than 5× as often as the A1 LFO (measured: 764 vs 24 crossings in 8 s).

#### Fuse: notes bend like wind pitch

$$
U_\mathrm{key}(t) = \bar U\, g(t)\,\bigl(1 + I\, \ell(t)\bigr), \qquad
\frac{f'}{f} = \Bigl(\frac{U_\mathrm{key}}{\bar U}\Bigr)^{\delta}, \qquad
\delta = 0.06\cdot \mathrm{pitch}\cdot \varphi_w \cdot \min\!\bigl(\tfrac{\bar U}{8\ \mathrm{m/s}}, 2\bigr)
$$

An Aeolian tone's pitch is proportional to the wind speed ($f = St\,U/L$). Fused, each note follows the local wind at its key the same way, with the exponent $\delta$ taming the excursion: $\ell(t)$ is the key's Strouhal-rate LFO, $g$ the storm gust factor, pitch is `wind_pitch`, $\varphi_w = \sin(b\pi/2)$ of `wind_blend`, and stronger mean wind bends further. At the defaults this is roughly ±10 cents; at full settings in a gale it reaches the ±3 % (about ±51 cents) clamp.

- **Code:** `PianoVoice::controlTick()`. `PianoVoice::applyPitchRatio()` clamps the ratio to ±3 % and applies it by rotating the poles, so the whole stiff-string spectrum shifts while every decay rate stays the same. The storm's bends (wind, thunder's sag, rain's kicks) turn each cluster of modes within 4 Hz (a partial's unison strings and fitted components) by its centre's $\omega(\mathrm{ratio} - 1)$, so a partial's beating keeps its rate; the hammer's glide turns each mode by its own. The tests require overlay to leave the pitch exactly alone and fuse to bend it by more than 3 cents rms.
- **Onset:** the bend grows in over a voice's first strike as a smoothstep, $u^2(3 - 2u)$ with $u = \min(t / 250\,\mathrm{ms}, 1)$ (`PianoVoice::kWindPitchOnset`; a re-strike keeps it). Piano I's body plays the measured strike modes (class K) unbent; a string bent away from them during the attack loses their phase relation and moves the attack's level. Bent from the first sample this was 1.1 dB (A6); with an exponential onset ($1 - e^{-t/120\,\mathrm{ms}}$) it was still +1.9 dB in C6's first 300 ms in a gale (every storm control at its maximum, gust length 2 m); the smoothstep, flat at $t = 0$, keeps it at 0.7 dB.
- **Beyond the spec:** loud notes also start slightly sharp and settle, a tension-modulation glide of $1 + 0.0011\, v^2 e^{-t/70\,\mathrm{ms}}$ (up to +1.9 cents).

#### Fuse: wind timbre

$$
w_n = \frac{1 + E \big/ \sqrt{1 + Q^2 (r_n - 1/r_n)^2}}{1 + 0.3E}\cdot \Bigl(\frac{f_n}{f_1}\Bigr)^{\tau}, \qquad r_n = \frac{f_n}{f_\mathrm{bp}}, \qquad
f_\mathrm{bp} = 4 f_1 \cdot 2^{\,1.2\, s\, (0.55\,\ell + 0.45\, G)}, \qquad \tau = 1.5\cdot \mathrm{timbre}\cdot\varphi_w \ln\frac{U_\mathrm{key}}{\bar U}
$$

Gusts brighten the note (positive tilt $\tau$), lulls darken it, and a gentle resonance sweeps across the partials and swells with the gusts, blending the key's own LFO $\ell$ with the storm gust $G$.

- **Code:** `PianoVoice::controlTick()` and `PianoVoice::updateWeights()`. Q = 1.6; strength $s = \varphi_w \min(I U/4, 1.5)$; emphasis $E = 1.4 \cdot$ `wind_timbre` $\cdot \min(s, 1) \cdot (0.6 + 0.4 g)$; tilt clamped to ±0.6.
- **Character, not level:** the weighted output is then scaled by two gains, one on the mid (L + R) and one on the side (L − R) part of each mode's output, $g_\mathrm{M} = \sqrt{\sum_c P_c / \sum_c P_c w_c^2}$ and $g_\mathrm{S}$ alike from the side powers (clamped to $g_\mathrm{M} \times [0.5, 2]$), so the note's predicted mono and stereo power are what they would be unweighted ($L^2 + R^2 = 2(M^2 + S^2)$). One gain on the stereo power held L and R but not their sum: clusters differ in their mid/side balance, and the mono sum of A2 moved by 2.8 dB at the strongest settings while L and R stayed within 0.1 dB. $P_c$ is the open-loop predicted power of cluster $c$ (modes within 4 Hz, which add coherently: a partial's unison strings and fitted components can nearly cancel at the microphones), from the states the strikes leave (the hammer's state through the re-contact taps, plus the crack's exact deposit $\sum_p f_c[p]\,z^{-p}$), turned by each mode's pole every control period and by the damper; $w_c$ is the weight of the cluster's strongest mode. It never reads the live state. The old ±15 % amplitude swell is gone. Measured on the mono sum (`wind_blend` 1, the whole fused storm, 14 keys × 3 velocities): the note's 300 ms level stays within 0.9 dB of the storm-free note at the defaults and 1.1 dB at the strongest settings, while the spectral centroid moves by up to 30 % (C6) to several times (A1).
- **Approximation:** the band-pass is not a time-domain filter but a set of per-mode output weights in the modal sum: no latency and no filter state. A re-struck string keeps its current weighting, so re-strikes do not click.

#### Aeolian wires and wind roar (beyond the spec)

$$
f_\mathrm{wire} = \frac{St\, U(t)}{D_\mathrm{wire}}, \qquad D_\mathrm{wire} \in \{2.5,\ 4.0,\ 6.5\}\ \mathrm{mm}
$$

This is the **overlay** wind, in `WindAir.h`. Its level is `wind_air` × $\cos(b\pi/2)$ of `wind_blend`.

- **Wires:** three wires whistle at 800, 500 and 308 Hz at 10 m/s, and their pitch glides with the gusts. Each whistle is noise through a band-pass with Q = 28, normalised to unit variance. Vortex shedding only locks into a clean tone above a few m/s, so the whistles fade in linearly between 3 and 10 m/s.
- **Roar:** decorrelated low-passed noise at $90 + 22U$ Hz (left) and $95 + 23U$ Hz (right). Its gain follows the dynamic pressure, $\propto \min(U/20, 1.6)^2$.

### Storm follows the playing

Harder and faster playing raises the storm: the mean wind and the rain rate rise with a playing-activity measure $A \in [0, 1]$, on the Overlay and the Fuse side alike (`storm_follow`, $\varphi_s$). $A$ is open-loop: it counts note-ons (velocity and rate), never the sound, so a held chord does not keep the storm up. Per control tick ($dt$ = 32 / $f_s$):

$$
w = (V/127)^2, \qquad \rho \leftarrow \rho\, e^{-dt/1\,\mathrm s} + \sum_\text{note-ons} \frac{w}{1\ \mathrm s}, \qquad A \to 1 - e^{-\rho/2.3}
$$

$\rho$ is the velocity-weighted note rate (weighted notes per second); $A$ follows its target with a one-pole that rises with 0.5 s and falls with 3 s (weather, not a wobble), and $\rho$ and $A$ land exactly on 0 below $10^{-7}$. Then

$$
\bar U' = \min\big(\bar U(1 + \varphi_s A),\ \max(\bar U, 30\ \mathrm{m/s})\big), \qquad R_0' = \min\big(R_0(1 + 9\varphi_s A),\ \max(R_0, 150\ \mathrm{mm/h})\big)
$$

replace `wind_speed` and `rain_rate` where the engine reads them, so everything downstream follows: the roar and the wires, the gust tempo ($\propto \bar U$), the fused pitch depth and timbre, the rain's grain rate, bed, drop sizes and impact speed, and the fused kicks (more, smaller kicks: the shimmer's RMS grows only with $\sqrt{\min(\rho_d, 2)}$). The wind's own 0.35 s glide and the rain's 0.25 s glide smooth the rest. Products, not sums: a knob at 0 stays 0, and the raised values never pass what a user can set (30 m/s, 150 mm/h). At 0, or with no note played since `prepare()`, the engine is bit-identical to one without the law; CC120, CC123 and `reset()` keep $A$ (the weather is not a note), `prepare()` zeroes it.

Under $n$ notes/s at velocity $V$, $A \to 1 - e^{-n w/2.3}$. From wind 8 m/s and rain 8 mm/h:

| Playing | $A$ | follow 0.5: $\bar U'$ / $R_0'$ | follow 1: $\bar U'$ / $R_0'$ |
|---|---|---|---|
| one note at V40 (peak, 0.7 s) | 0.021 | 8.1 m/s / 8.8 mm/h | 8.2 / 9.5 |
| 4 notes/s at V80, after 1 s / 2 s / 6 s | 0.26 / 0.41 / 0.51 | 9.0 / 17.2, 9.6 / 22.6, 10.0 / 26.3 | 10.1 / 26.5, 11.3 / 37.2, 12.1 / 44.7 |
| the same, 4 s / 9 s after the last note | 0.20 / 0.04 | 8.8 / 15.2, 8.2 / 9.4 | 9.6 / 22.4, 8.3 / 10.8 |
| 12 notes/s at V110, after 1 s / 2 s / 4 s | 0.71 / 0.92 / 0.98 | 10.8 / 33.4, 11.7 / 41.2, 11.9 / 43.1 | 13.6 / 58.8, 15.4 / 74.4, 15.8 / 78.3 |
| the same, 4 s / 8 s after the last note | 0.51 / 0.14 | 10.1 / 26.4, 8.6 / 13.2 | 12.1 / 44.9, 9.2 / 18.3 |

At full follow and fortissimo the wind doubles (the roar, $\propto U^2$, rises 12 dB, and 16 m/s is where the fused pitch depth's $\min(\bar U/8, 2)$ saturates) and the rain reaches about 80 mm/h, violent rain. **Code:** `atmos::playingWeight()`, `playingActivityTarget()`, `stormFollowWind()`, `stormFollowRain()` and the constants `kFollow*` in `Atmosphere.h`; the deposit in `PetrichorEngine::noteOn()` (per note-on event, never per strike: a stolen voice's queued note and a re-strike count once), `PetrichorEngine::updateActivity()` once per tick in `controlTick()`; `PetrichorEngine::getPlayingActivity()` for the tests.

### Thunder

#### MIDI velocity as distance

$$
x = x_\mathrm{max}\, \frac{127 - V}{126}, \qquad d = \frac{127 - V}{126} \in [0, 1]
$$

$V$ = 127 is overhead (0 m) and $V$ = 1 is at `storm_distance` ($x_\mathrm{max}$, 600 m by default). **Code:** `atmos::velocityToDistance()`, called from `PianoVoice::strike()`.

#### The strike: crack and re-contacts in the hammer-string contact

$$
F(t) = \Bigl[\underbrace{F_\mathrm{felt}(t)}_{\text{gamma pulse}} + \underbrace{A\, e^{-t/\tau}\, n(t)}_{\text{crack}}\Bigr] * h(t), \qquad
h(t) = \sum_{k=0}^{K-1} g_k\, \mathrm{LP}_k\, \delta(t - t_k)
$$

Thunder is not a separate sound. The lightning impulse is the hammer, and everything the spec describes for the strike happens in the force the string receives (`PianoVoice::buildForce()`):

- **Crack:** $n(t)$ is unit-variance white noise and $\tau$ runs from 10 ms at A0 to 4 ms at C8. $A = 0.2\,(1 - 0.9c) \cdot$ `crack_level` $\cdot\, v^{2.5} / \sqrt{\tau f_s/2}$, so harder strikes crack disproportionately more and the crack stays well under the felt pulse's low-frequency content. It is heard only through the string: in the tests all of a fortissimo A4 strike's energy with the crack at full lies within 0.5 % of the voice's own mode frequencies (≥ 95 % required; the windows cover under 10 % of the spectrum). The modes, not a harmonic grid, are the reference: real stiff-string partials leave the grid (A4's 13th sits at 13.66 $f_1$).
- **Re-contacts (multipath):** the felt pulse returns from the near termination after one round trip, $t_\mathrm{rt} = \beta / f_1$, and re-contacts the hammer. They belong to the strike, so they follow `crack_level`: with depth $\mu = d \cdot 0.67 \cdot$ `crack_level`, $K = 1 + \mathrm{round}(4\mu)$ contacts are spaced by $(t_\mathrm{rt} + 2\ \mathrm{ms}\cdot\mu)\times U(0.6, 1.4)$ (the time-varying delay distribution, re-drawn every strike, capped at 20 ms), with gains falling by $0.4 + 0.25\mu$ per contact, normalised to unit sum, and each later contact darker (one-pole at $6 f_h/(1 + 0.9k)$). Later contacts fade fast, so a distant strike is a soft roll rather than a flam: the tests measure a 1.5 ms contact at $V$ = 127 and a 15.6 ms rolling contact at $V$ = 25 (6.4 ms without multipath).
- **Crack drive:** the crack is kept in a force signal of its own, which drives each mode by its shape on the string (the strike-position comb and radiation of the synthetic spectrum), normalised against the mezzo-forte felt pulse as before. The felt pulse itself drives the modes to their measured levels (see Piano I below).
- **Heard directly:** for I nothing extra: its hammer, action and soundboard transients are strike modes (class K) and body poles (class G) that this same force drives; for II, a synthetic soundboard knock, a decaying sinusoid at 70 to 160 Hz with τ from 35 to 17.5 ms and amplitude $0.3\,(1 - 0.6c)\,c \cdot$ `crack_level` $\cdot\, v$. It starts with the hammer's 0 to 1 ms jitter, like the strike itself.

#### Atmospheric absorption

$$
P(f, x) = P_0(f)\, e^{-\alpha(f)\, x}, \qquad \alpha(f) = \alpha_{1k} \left(\frac{f}{1\ \mathrm{kHz}}\right)^2, \qquad \alpha_{1k} = 4.6\times10^{-4}\ \mathrm{Np/m} \approx 4\ \mathrm{dB/km}
$$

Absorption is applied **exactly, partial by partial**: every mode's drive is weighted by $e^{-\alpha(f_n)\, x\, a}$, where $a$ is `air_absorption`. Because the whole strike (felt pulse, crack and multipath) drives the modes through those weights, a distant strike reaches the string darker, so the cutoff falls as distance grows.

- **Code:** `atmos::absorptionGain()` in `PianoVoice::strike()`.
- **Sound:** in the tests ($x_\mathrm{max}$ = 1500 m, `air_absorption` 0.4, `crack_level` 1), the spectral centroid of the first 43 ms of C4 falls from about 2.8 kHz at $V$ = 127 to 0.47 kHz at $V$ = 80 and 0.44 kHz at $V$ = 30.
- **The body and the strike modes:** Piano I's class G and K modes (the body's poles, the hammer, action and key-bottom transients) and the release tables are weighted the same way, each by $e^{-\alpha(f)\,x\,a}$ at its own frequency (`PianoBody`: `absorbingDistance`), so a distant strike is as dark in the body as in the strings. `atmos::absorptionCascadeCutoff()`, the time-domain equivalent (the cutoff of an $N$-pole cascade matched to the Gaussian, $f_c = 1\ \mathrm{kHz}\sqrt{N/(2\alpha_{1k}x)}$), is kept and tested but no longer used by Piano I.

#### Rumble: a modulation of the low strings

$$
\frac{f'}{f} = 2^{-20\,D\,m(t)/1200}, \qquad w_n = e^{\,0.45\,D\,m(t)\,\ln\left(\lvert H_r(f_n)\rvert / \lvert H_r(f_1)\rvert\right)}\ \text{(level-held)}, \qquad
D = \mathrm{rumble\_mix}\,(0.6 + 0.4d)\,w(k)
$$

After the strike, below middle C, thunder's rumble rolls through the note for a few seconds (`PianoVoice::startThunder()`, `controlTick()`). It adds nothing: no force, no tone, no level. During each swell the whole string sags in pitch and its tone darkens toward the rumble's own spectrum, as if the rumble's pressure pushed on the soundboard.

- **Why a pitch sag:** a string's frequency goes as the square root of its tension ($f \propto \sqrt{T}$, so $\Delta f/f = \Delta T/2T$), and a low-frequency pressure on the soundboard moves the bridge, which changes the speaking length's tension by $\Delta T = EA\,\Delta l/l$. A 1-cent sag needs $\Delta T/T$ = 1.2 × 10⁻³, a bridge movement of about 6 µm per metre of speaking length for a steel string at about 1 GPa working stress: within what a loud low-frequency pressure can move a soundboard. The model takes the sag as a downward bend (the board yields toward the strings).
- **Spectrum:** thunder's rumble $\lvert H_r\rvert$, a 20 Hz one-pole high-pass times a two-pole low-pass (Q 0.7) at $90 \cdot 2^{-d}$ Hz (`atmos::thunderRumbleMagnitude()`; 90 Hz overhead, 45 Hz far away). Each mode's weight is multiplied by $(\lvert H_r(f_n)\rvert / \lvert H_r(f_1)\rvert)^{0.45 D m}$: partial 1 is the pivot and the upper partials go down. The weights are then level-held like the wind's (mid and side gains against the open-loop predicted cluster powers; see "Fuse: wind timbre").
- **Swells:** $m(t) = \min(r(t), 1.2)$ with $r(t) = \sum_k a_k \frac{u}{\tau_k} e^{1 - u/\tau_k}$, $u = t - t_k$: 2 to 4 swells over $T = $ `rumble_decay` $\cdot\,(0.5 + 0.5d)$ (`PianoVoice::SwellTrain`; distant thunder rolls longer). It ends when every swell is 8 widths past its start, or fades out in 50 ms at the damper (note-off without the pedal); the pitch and the weights then return exactly to the plain note's. The swell times come from the rumble's own generator, seeded by the voice seed, the strike count and the key, so no other random sequence moves.
- **Depth:** with thunder's register $w(k) = \mathrm{clamp}((60-k)/39, 0, 1)^{1.5}$ (`PianoVoice::thunderKeyWeight()`, `rumbleDepth()`): 1 at A0, −4.8 dB at A1, −12.5 dB at A2, −33 dB at A3, 0 from middle C up. At full depth ($D\,m$ = 1) the sag is `kRumbleSagCents` = 20 cents and the darkening exponent `kRumbleDarken` = 0.45. Mix 0 and every key from middle C up are exactly off: renders are bit-identical whatever the two controls say.
- **Measured** (rendered notes demodulated partial by partial against the same note at mix 0): A1, $V$ = 80, mix 0.5: at the first swell's peak (0.38 s) the pitch sags 4.2 cents (partials 2 to 8; partial 1, weak in the recording, reads 5.1), and the partials above 8 $f_1$ fall 3.5 dB against partial 1; at mix 1, 8.4 cents and 7.3 dB. The note's 300 ms level moves by 0.13 dB (0.11 at mix 1); over A0 to A3 in steps of 6 semitones at $V$ = 30, 80 and 120 by at most 0.15 dB (mix 0.5) and 0.21 dB (mix 1, decay 12). The old rumble force, its tones and its 25 ms level prediction are gone, and with them their CPU.

#### Design depths: what the ear can tell

The fused storm is meant to be felt as character, never as level, so its depths sit around the ear's thresholds:

- **Level:** the just-noticeable difference in intensity is about 0.5 to 1.5 dB (Jesteadt, Wier & Green 1977). Every fused effect is held within 1 dB of the bare note in 300 ms frames at the defaults and 2 dB at the extremes; measured over 14 keys from A0 to C7 at $V$ = 30, 80 and 120 with the storm fused only: 0.47 dB at the defaults and 0.92 dB with every storm control at its maximum (0.89 dB with crack and absorption at their maxima too). The previous fused storm swelled the note by 37 to 61 dB in the same measure.
- **Pitch:** frequency discrimination near 1 kHz is about 0.2 % (3 cents), coarser for low and short tones (Moore 1973; Wier, Jesteadt & Green 1977); for complex tones it rests on the resolved low harmonics. The rumble's default sag (about 4 cents at A1) is just above it, a sag rather than a mistuned note; fused rain's 1.3 cents RMS is below it per drop and is heard as a shimmer.
- **Spectrum:** a single peak or notch of 1 to 2 dB is detectable; listeners are much less sensitive to a broad tilt. The rumble darkens the partials above 8 $f_1$ by about 3.5 dB against the fundamental at a swell's peak.
- **Physics:** see "Why a pitch sag" above: a cent of sag is a few micrometres of bridge movement per metre of string.

### The piano (beyond the spec)

#### Piano I: a real grand, resynthesised

Piano I is the Salamander Grand Piano V3 (a Yamaha C5 recorded by Alexander Holm, CC-BY 3.0): every third key (A0, C1, D♯1 … C8; 30 anchors) at 16 velocity layers, 480 recordings, plus the SFZ's release, pedal and string-resonance recordings. **No recorded audio reaches the instrument.** The pipeline in `Tools/hybrid/resynth/` fits each recording with damped sinusoids, and the engine plays only those fitted poles and complex amplitudes. This is analysis and resynthesis in the sense of Serra and Smith's spectral modelling, with the soundboard and the room folded in, as in commuted synthesis:

$$
x_{c}(t) = \mathrm{Re} \sum_i A_{c,i}\, e^{(-s_i + j\omega_i)(t - t_i)}, \qquad c \in \{L, R\}, \quad t \ge t_i
$$

Every term is a mode of the engine's modal bank, so the hammer's force (hardness, re-contacts, distance) and the storm act on all of it. The model has four classes, read from the blob by `PianoModel` (`Source/DSP/PianoModel.*`) and played by `PianoVoice` and `PianoBody`:

| Class | What it is | In the blob | Where it plays |
|-------|------------|-------------|----------------|
| **S** strings | the partials of the struck strings: frequency, decay and a complex amplitude per layer and channel; below A4 a partial has 1 to 11 components, mostly up to 6 (its unison beats and double decay); from A4 (key 69, `treble_key`) the strings are peak-picked and every line found near a partial joins it, so a partial has 2 to 75 components there (counted per partial index in the committed blob's STRG) | STRG: 6,456 modes over 30 anchors (65 to 320 per key) | the voice's own modes (`PianoVoice`, up to `kMaxModes` = 320) |
| **G** body | soundboard, case and room poles, plus the undamped treble strings: one set of 1024 poles shared by every key (27 third-octave bands), with amplitudes per key, layer (stored at layers 4, 8, 12, 16) and channel | GLOB | one engine-level bank (`PianoBody`): a strike adds its amplitudes to the poles' states, so the cost is paid once, not per voice |
| **K** strike | what S and G cannot explain in the first 300 ms: hammer, felt, action and key-bottom transients, each mode with its own start delay (0.25 ms steps) and amplitudes at all 16 layers | STRK: 2,624 modes | the transient pool (`PianoBody::kPoolSlots` = 1024) |
| **R** release | a key's release noise, the release string resonance, the pedal's sound and the damper rates (see below) | RELS, HARM, PEDL | the pool and the bank |

- **Analysis** (`Tools/hybrid/build_model.py`, stages in order; the full run is hours on 4 cores):
  - *strings* (`resynth/strings.py`): partial frequencies from long-window spectra (guided by the inharmonicity law below A4, peak-picked above), each partial extracted by band selection, ESPRIT poles on the stacked tracks of the layers and channels in an early and a late segment, variable-projection refinement with relative-error weights, bounds measured on the recording itself (a T60 cap, an amplitude bound, the room's hum lines), pruning to at most 320 modes per key.
  - *body* (`resynth/body.py`): the residual (recording minus strings) is pooled over all 30 anchors in sub-bands and fitted with ESPRIT, at most 1024 poles; the treble keys' undamped strings are seeded in; per-key amplitudes follow by weighted least squares per layer, channel and band, and a real gain per layer and band is fitted on the gate's own third-octave errors.
  - *strike* (`resynth/strike.py`): ESPRIT modes of what is left (recording minus S and G) in sub-bands from 30 Hz to 16 kHz, with their delays, weighted in the gate's third-octave bands.
  - *release* (`release.py`, `harm.py`, `pedal.py`): see the next two sections.
  - *level* (`level_cal.py`): below.
  - *crossfade and blob* (`xfade.py`, `blob.py write`): below.
- **The blob:** `Source/DSP/Data/piano_model.bin`, 3,173,565 bytes (3.03 MiB, under the 4 MB budget), embedded at build time by `Tools/BinToCpp.cpp` so the engine stays plain C++. Its sections (the format is documented in `Tools/hybrid/resynth/blob.py`): HEAD, KEYS, STRG 891 kB, GLOB 993 kB, STRK 362 kB, RELS 153 kB, PEDL 14 kB, HARM 611 kB, XFAD 146 kB, META (the credit). It holds parameters only, never a time series: `Tools/hybrid/audit_blob.py` fails on one, and on any release table above 2 % of its recording's size as 16-bit stereo.
- **In the voice:** at the default settings a voice reproduces the fitted model exactly: at the strike each mode's state is set to its fitted amplitude. What this strike does differently from the recorded one (hammer hardness, the re-contacts, the una corda pedal) arrives as the difference force through the mode's complex drive, so the free response is $A\,F_\mathrm{cur}(z)/F_\mathrm{meas}(z)$ and every mode's drive is weighted by $e^{-\alpha(f_n)x}$ for the strike's distance. The recording's own tuning (× `tuning`/440 Hz) and key balance are kept, with one global output gain.
- **Velocity:** the model plays a layer exactly at its own velocity (the SFZ's layer velocities: 14, 30, 36, 40, 45, 48, 54, 60, 68, 76, 84, 92, 100, 108, 116, 124); between two it crossfades the two layers' whole models (strings, body and strike modes) with a weight per third-octave band. The weight comes from the band's coherent energies over the first 0.5 s, measured as the sound is heard: a Hann window on both channels, every mode in the band by its frequency, the cross terms between the two layers' modes included. That gives the band's Gram $G_{aa}, G_{bb}, G_{ab}$, and the crossfaded band's power $P(w) = (1-w)^2G_{aa} + w^2G_{bb} + 2w(1-w)G_{ab}$. For the position $a$ between the layers, the Grams of the windows from the two layers' onsets are interpolated at $t = a^2/((1-a)^2+a^2)$, and $w_b$ is the point at fraction $a$ of the length of the path $(10\log_{10}P(w),\ \kappa w)$, $\kappa$ = 0.5 dB × the layers' velocity distance. So each band's level moves in about equal steps with velocity, and where it barely changes, or dips through a cancellation between the layers, the weight still moves at least evenly. The sound starts at the pivot $(1-t)\,o_a + t\,o_b$ between the layers' onsets, and the later layer is held until its own onset. The Grams (30 keys × 15 layer pairs × 2 windows × 27 bands) are computed offline by `Tools/hybrid/resynth/xfade.py` and stored in the XFAD section. Below the softest layer it follows the SFZ's velocity gain ($1 + 0.73((v/127)^2-1)$).
- **Unsampled keys:** a key between the sampled ones is the nearest one resampled by $r = 2^{d/12}$ about the sound's onset (frequency and decay × $r$), its strike modes with it (but those on a body pole's frequency), its body not (the soundboard does not change pitch with the key).
- **Level:** `Tools/hybrid/resynth/level_cal.py` calibrates every layer centre to its recording's level: per anchor and layer it measures the model as the velocity check does (first 0.5 s, mid, two 100 Hz high-passes, recording units) and scales that layer's amplitudes in the strings, the strike modes and the body's stored layers by recorded/measured, until each layer is within 0.05 dB. It does this for the anchors whose worst layer is off by more than 0.4 dB (A3, C5, F♯6, F♯7, C8; up to 3 dB at layer 1 of F♯7 and C8; the others' 0.05–0.4 dB residuals are left, because the gate measures a note's level over its whole length and calibrating them to the first 0.5 s would spread its per-layer offsets), and not past the velocity check's peak rule (F♯7's top layers stay 0.4 dB under their recorded level).
- **Controls:** `hammer_hardness` and the una corda re-voice the recording by the ratio of the felt spectra at the actual and the default hardness. `unison` scales the fitted beats (1.2 ct = as recorded: the components within 3 % of a partial's strongest move about its centre); `sustain` divides the fitted decay rates.
- **Regenerating:** the blob is built from a model directory, and the repository's copy needs none of this. With the Salamander Grand Piano V3 SFZ edition (the one with the rel, harm and pedal samples and `Data/str_res.txt`; the scripts look in `/home/user/sfzinstruments/salamandergrandpiano/Samples` unless `--samples` says otherwise; `<Salamander>/Samples` below), and Python 3 with numpy, scipy, soundfile and ffmpeg:

  ```sh
  M=build-analysis/model                      # build_model.py --out build-analysis writes $M
  for s in strings body strike joint; do python3 Tools/hybrid/build_model.py --stage $s --samples <Salamander>/Samples; done
  python3 Tools/hybrid/resynth/release.py --model-dir $M --samples <Salamander>/Samples
  python3 Tools/hybrid/resynth/pedal.py   --model-dir $M --samples <Salamander>/Samples
  python3 Tools/hybrid/resynth/harm.py    --model-dir $M --samples <Salamander>/Samples
  python3 Tools/hybrid/resynth/level_cal.py --model-dir $M --out build-analysis/model_lc --samples <Salamander>/Samples
  python3 Tools/hybrid/resynth/xfade.py   --model-dir build-analysis/model_lc
  python3 Tools/hybrid/resynth/blob.py write  --model-dir build-analysis/model_lc --out Source/DSP/Data/piano_model.bin
  python3 Tools/hybrid/resynth/blob.py verify --model-dir build-analysis/model_lc --blob Source/DSP/Data/piano_model.bin
  python3 Tools/hybrid/audit_blob.py
  ```

  (`Tools/hybrid/analyse_salamander.py` is no longer an analysis: it holds the helpers the others share, such as the layer ranges and the note names.) Fix the analysis and regenerate rather than editing values in the engine.

**The checks that guard it** (each needs the Salamander samples, numpy, scipy and soundfile, and a built `PetrichorRender`; the numbers are the current ones):

| Check | Script | What it requires | Now |
|-------|--------|------------------|-----|
| The gate | `compare_to_recordings.py <Samples> build-engine/PetrichorRender` | 8 keys × layers 4, 8, 12, 16: third-octave distance to the recording (targets: ≤ 2 dB for attack and early; the late window is judged by D1), the first 12 partials' envelopes ≤ 1.5 dB, the velocity curve's spread | attack 1.71 dB, early 1.90 dB, partials 0.57 dB, spread 0.2 dB (the late window, 5.89 dB, is dominated by the recordings' room noise, which D1 scores against) |
| D1 decay | `check_decay.py --engine` | held notes at 0.5, 1, 2 and 3 s against the recordings, scored against each take's room floor | 1845 of 1895 cells pass (see Known limits) |
| V1 velocity | `check_velocity.py --model-dir DIR` | every layer's level at its recording's, no drop between layers beyond the recordings' own, the peak rule | passes at every anchor |
| Band scan | `scan_band_regression.py <Samples> --baseline OLD/PetrichorRender --renderer build-engine/PetrichorRender` | no third-octave band worse than the baseline's | 0 of 16,386 bands worse |
| Release R1–R3 | `compare_release.py` | release noise, pedal and the whole release against the recordings, with the gate's metric | R1 2.75 dB, R2 2.93 dB, R3 2.87 dB (worst 4.36 dB); limits 3.0 and 4.5 |
| Off-anchor keys, late crossfade | `compare_offkeys.py <Samples> build-engine/PetrichorRender`, `check_crossfade_late.py --renderer build-engine/PetrichorRender` | transposed keys and the crossfade against the recordings | pass |
| Model and engine agree | `null_test.py` | the engine renders what the Python model renders | pass |
| Loudness | `PetrichorRender --calibrate 0 1`, `check_calibration.py` | mean −32 ± 0.5 dB; each of the 30 anchors at V = 80 within 0.5 dB of the recordings | mean −31.9 dB, worst anchor 0.14 dB |
| Piano II loudness | `Tools/check_loudness.py` (`pip install -r Tools/requirements-loudness.txt`) | II against Piano I's smoothed ISO 532-1 loudness + T: L1 smoothed ±1 phon at V = 80 (raw ≤ 2), L2 the same at V30/50/110/127, L3 morph (median at c = 0.5 within ±0.5, worst ≤ 8, rms ≤ 2.5), L4 90/110 dB ±2, L5 II's V127 peaks ≤ I's, L6 passages (T = midpoint of ISO 532-1 and BS.1770, or headroom-limited), L7 chord headroom | L1 0.47 (raw 1.55), L2 0.85 (raw 1.23), L3 median +0.10 / worst 5.72 / rms 1.72, L4 1.10, L5 0.480 vs 1.193, L6 headroom-limited (T −5.6), L7 pass |
| The blob | `blob.py verify`, `audit_blob.py` | every section equals the model directory it was built from; no time series; tables ≤ 2 % of their recordings | exact (0.005 dB, 0.003°); audit passes |

The instrument never plays a recording, and whether a listener can still tell it from the recordings is a listening question: `Tools/abtest/build_abtest.py` builds a blind A/B page (a recording against a render, two-alternative forced choice, with control trials), and its verdict belongs to a person (see [docs/manual-checklist.md](docs/manual-checklist.md)).

#### I ↔ II: grand to tine

`piano_character` $c$ morphs the voice (`PianoVoice::strike()`), captured when the key is struck. Piano I's modes are the fitted string modes; the morph pairs each partial's first component with II's prompt mode and its second with II's aftersound mode (frequencies and decays geometric, amplitudes linear), and the other components fade out as $c$ rises:

- **Frequency:** $f_n = f_n^{\mathrm{I}}\,(f_n^{\mathrm{II}}/f_n^{\mathrm{I}})^{c}$, from the fitted, stretched partials of the grand (I) to exact harmonics $n f_1$ of a tine heard through its pickup (II). Stretch tuning fades out with $c$.
- **Spectrum:** amplitudes blend linearly, $a_n = (1-c)\,a^{\mathrm{I}}_n + c\,a^{\mathrm{II}}_n$ (the paired second component as a complex amplitude), both at the same mezzo-forte reference, with II's level in its drive (see Level) so loudness holds through the morph (a lift $1 + \mu\,4c(1-c)$, $\mu$ = 0.144, on both shares keeps the unpaired parts from sagging mid-morph; exactly 1 at $c$ = 0 and 1). II's pickup spectrum is $\hat g^{\mathrm{II}}_n \propto b^{\,(n-1)e_k}/\sqrt n \,\cdot\, (1 + (n f_1/2\,\mathrm{kHz})^2)^{-1/2}\,H_\mathrm{cab}(n f_1)$ with $e_k = \min(1, 2^{(k-60)/12})$ (below C4 the bark counts in frequency, not in partial number, so a low tine growls like C4's; from C4 up exactly the per-partial law), the cabinet high-pass $H_\mathrm{cab}(f) = (f/100)^2/\sqrt{1+(f/100)^4}$ (second order, 100 Hz), partial phases $\varphi_n = 2\pi\,\mathrm{hash}(k, 700+n)$ ($\varphi_1 = 0$; a phase-aligned series is a pulse train), and bark $b = (0.16 + 0.5\,v^{1.5} + 0.12\,(1 - k_n))(1 - 0.45 k_n)$ (up to 0.8): near-sine when played softly, a growl of 2nd and 3rd harmonics when struck hard, thinning toward the treble so high notes stay round. Partial 7's prompt mode (II's) becomes the tine's own overtone, a short bell at $6.9 f_1$ ($T_{60}$ 0.35 s) at level $(0.10 + 0.22v)(1 - 0.75k_n)/\sqrt{1 + (6.9 f_1/3.5\,\mathrm{kHz})^2}$, so it fades out in the treble.
- **Decay:** $\sigma_n$ moves geometrically from the fitted rates to the tine's $\sigma_1^{\mathrm{II}}(1 + 0.9(n-1)e_k)$, $T_{60}^{\mathrm{II}} = 10\,\mathrm{s}\cdot 0.25^{k_n}$: the bark fades into a long, smooth near-sine. II's aftersound mode becomes a whisper of chorus (0.35 cents, level 0.18).
- **Hammer:** the felt corner (580 Hz at C4) moves to a soft neoprene tip (1.8 kHz at C4, rising only 0.15 octave per octave, order 2.4, weaker velocity dependence); the crack falls to 10 % and the soundboard knock to 40 % at II.
- **Onset:** II's output swells in through a one-pole gain with time constant $c\,(0.8 + 3.5 k_n)$ ms, so a tine never clicks on; re-striking a sounding key keeps the gain where it is. Measured at $V$ = 100: a 10 to 13 ms 10–90 % rise from C5 to G♯7.
- **Stereo:** Piano I's stereo is its fitted per-channel (L, R) amplitudes. Only II's share of the pair has a synthetic side signal, ±(0.22 + 0.33 $c$) between its prompt and aftersound modes (0.55 at II), which wanders as the two beat, like a spaced microphone pair.
- **Level:** II's level is in its drive (prompt, aftersound, bell, crack, knock), `PianoVoice::tineLevelDb (key, velocity)`: a table (one value per key at V = 80 plus a 30 × 4 velocity correction, generated into `Source/DSP/TineLevelTable.h`, never hand-edited) fitted by `Tools/fit_tine_level.py` so that II's ISO 532-1 loudness (N5 over the first second, 100 dB SPL at full scale, mono, bare notes) follows Piano I's smoothed curve (±6-key local-linear) plus one global offset $T$ = −5.6 phon. The law is smooth across keys like Piano I's (largest step between adjacent keys 0.95 dB, rms second difference 0.09 dB at V = 80): ISO 532-1 steps where a near-sine fundamental crosses a third-octave band edge, and a per-key fit would copy that staircase into the instrument as uneven neighbours. So gates L1 and L2 compare *smoothed* II with smoothed I + $T$ (±1 phon; worst 0.47 at V = 80 and 0.85 at V30/50/110/127) and bound the raw per-key residual at 2 phon (worst 1.55). $T$ is set from three played passages (bass, middle, treble; `Tools/loudness.py`) as the midpoint of ISO 532-1 and BS.1770, which would be −2.9 phon; the chord gate (C3 E3 G3 C4 E4 G4 at V110 and V127: II's peak and time above the master's knee no higher than I's) holds only up to −5.6, so the offset is *headroom-limited*. Passage gaps II − I: ISO 532-1 −5.75 / −4.75 / −5.75 phon and BS.1770 −1.55 / +2.19 / −0.49 LU (bass / middle / treble): II sits 5.4 phon under I in played passages by ISO 532-1 and level with it by BS.1770 (a tine's energy is in a few sustained partials, so a chord of tines has about twice the RMS of a chord of grands at equal Zwicker loudness). `--calibrate 1` (a crude meter that hides II's bass) reads −30.0 dB at A0, −30.9 at A1, −29.0 at A2, −25.3 at C4, −30.4 at C6 and −40.9 at C8 (it read −40.1, −35.5, −32.4, −31.6, −33.8 and −38.0 before L1; mean −31.3 dB, was −34.3). The user's ear has the last word: `python3 Tools/fit_tine_level.py --offset T --write`, rebuild, `python3 Tools/check_loudness.py` moves II's overall level (one number; the chord gate L7 reports the headroom).

#### Sympathetic resonance (I)

After the "virtual resonance modelling" of digital pianos: undamped strings ring along with whatever is played. `SympatheticResonance` is a bank of 24 tuned feedback combs (A1 to G♯3, whose harmonics cover everything above), each with a one-pole loss filter at 2.6 kHz, fed by the dry piano bus. With the pedal down the strings ring for about 3.5 s. With it up only the undamped strings are free, and Piano I's fitted body bank already holds them, so the combs are silent for I (the morph brings back a faint 0.5 s bloom, $0.25c$ of the pedal-down level). Level `resonance` × $(1-c)$: a tine piano has no free strings. When `tuning` moves, each comb's delay glides per sample to its new length (the tuning itself glides, see below), so a retune bends the free strings instead of clicking.


The spec treats the hammer strike as an ideal impulse $\delta(t)$ that triggers the weather. Petrichor renders an actual piano for that impulse to strike. The analytic string below is the fallback for Piano I (used only if the model cannot be loaded) and the base the tine morphs from.

#### Stiff string

$$
f_n = n\, f_0 \sqrt{1 + B n^2}, \qquad f_0 = \frac{f_1}{\sqrt{1 + B}}, \qquad f_1 = A_4 \cdot 2^{(k - 69)/12} \cdot 2^{s(k)/1200}
$$

$f_0$ is chosen so that partial 1 lands exactly on the tuned fundamental $f_1$.

- **Inharmonicity:** $B(k)$ (`PianoVoice::inharmonicity()`) is log-linear across the keyboard: 3×10⁻⁴ at A0, a minimum of 10⁻⁴ at A2, and 8×10⁻³ at C8.
- **Stretch tuning:** the Railsback stretch (`PianoVoice::stretchCents()`) is $s = 2.6\times10^{-4}\, d^3$ cents for $d = k - 69 < 0$ and $4.6\times10^{-4}\, d^3$ cents otherwise. That is −28.8 cents at A0 and +27.3 cents at C8.
- **Partial limit:** partials stop at $\min(0.45 f_s, 14\ \mathrm{kHz})$, with at most 96 partials.

The tests check A4 at 440 ± 0.5 Hz and the 12th partial of C2 against the measured ratio to within 0.6 Hz (Piano I's partials sit where the recorded C5's did: 785.4 Hz, against 779.8 Hz for an exact harmonic).

#### Loss and double decay

$$
\sigma_n = \sigma_1 + b_3 f_n^2, \qquad \sigma_1 = \frac{6.91}{T_{60}(k) \cdot \mathrm{sustain}}, \qquad b_3 = \frac{2.6\times10^{-7}}{\mathrm{sustain}}, \qquad T_{60}(k) = 14\ \mathrm{s} \cdot 0.045^{(k-21)/87}
$$

The fundamental's prompt T60 is 14 s at A0, 2.5 s at A4 and 0.63 s at C8 (`PianoVoice::promptT60()`).

Each partial is rendered by two complex one-pole resonators, $z = e^{-\sigma/f_s} e^{j\omega}$:

- **Prompt mode:** decay rate $\sigma_n$, tuned $+c/2$ cents.
- **Aftersound mode:** decay rate $0.22\,\sigma_n$, tuned $-c/2$ cents, at level 0.32, or 0.5 under the una corda pedal.

Together they reproduce the beating and the two-stage decay of real unison strings. The detune $c$ is `unison`, halved for A0 to G1, scaled per key by 0.6 to 1.4, and scaled per partial by 0.75 to 1.25.

#### Excitation

For the synthetic spectra (the tine, and I's fallback), each partial's shape is the product of three factors. The same shape says how the crack reaches each mode, for Piano I too:

- **Strike-position comb:** $0.03 + 0.97\,\lvert\sin(n\pi\beta)\rvert$, with $\beta = 0.122 - 0.05\,k_n^2$, about 1/8 of the string length.
- **Radiation:** a high-pass at 90 Hz and a gentle roll-off above 7 kHz.
- **Soundboard:** a factor of 0.8 to 1.2.

The random factors (soundboard, unison) come from a stateless hash of the key and partial number, so every instance of the plug-in is the same piano. Drive is normalised against the mezzo-forte hammer spectrum of the key, so loudness follows velocity, not key brightness.

#### Gamma-pulse hammer

$$
F(t) \propto t^{\kappa - 1} e^{-t/\theta} \quad\Longrightarrow\quad \lvert F(f) \rvert \propto \left[1 + (f/f_h)^2\right]^{-\kappa/2}, \qquad f_h = \frac{1}{2\pi\theta}
$$

The felt hammer is modelled as a smooth, causal force pulse whose spectrum has no nulls. With $v = V/127$, `PianoVoice::strike()` computes:

- **Hammer speed:** $u_h = 0.35 \cdot 17^{v}$, from 0.35 to 6 m/s.
- **Spectral corner:** $f_h = 580\ \mathrm{Hz} \cdot 2^{0.6(k-60)/12} \cdot 2^{1.6(h - 0.5)} \cdot (u_h / 2.08)^{0.6}$, where $h$ is `hammer_hardness`, reduced by 0.25 under the soft pedal.
- **Order:** $\kappa = 2.6 - 0.9v$ (2.4 at II).
- **Pulse area:** $v$, scaled by 0.75 under the soft pedal.

A harder strike compresses the felt for less time, so it sounds brighter. The pulse feeds every mode directly (`tickModesDriven()`).

**Hammer jitter:** each strike starts after a random delay of 0 to 1 ms. This stops the notes of a MIDI chord from landing on the same sample and summing into one coherent spike.

#### Release noise and the pedal (I)

When a key is released (its damper lands, or for the undamped keys at their note-off), Piano I plays that key's release noise: the action returning and the felt settling, from the Salamander's rel1–rel88 (0.456 s each, rel76 and rel81 0.40 and 0.41 s; `trigger=release`). It is not played back. `Tools/hybrid/resynth/release.py` fits each recording's third-octave band energies (the gate's own STFT, 2048 / 1024, and its 27 bands) with at most 120 atoms on the body bank's poles plus 16 local modes:

- **Atoms:** an atom adds its amplitude to a class G pole's state at its start (a 256-sample grid, up to 0.36 s). From 500 Hz up an atom may carry an extra decay $e$ of 25 or 60 /s, because the bank's mid-range poles ring for seconds and the noise there falls in a tenth of that. Such an atom is its own mode in the transient pool, at its pole's frequency with the pole's decay + $e$: an exact exponential (`PianoBody::release`, class R). An earlier version took the extra decay off the shared pole in steps every 128 samples; that is amplitude modulation at 375 Hz, with sidebands 30–39 dB under the atom's line.
- **Budget:** a key's table (16 bytes, 12 per atom, 18 per local mode) stays within 2 % of its recording's bytes as 16-bit stereo, the rule `Tools/hybrid/audit_blob.py` applies to every table so the model cannot hold recorded material: 120 atoms, 102 for key 96 and 105 for key 101 (shorter recordings). The blob stores each key's source length, and the audit fails any table above 2 %.
- **Local modes:** third-octave centres × 20, 40, 80 or 160 /s, their own poles in the transient pool.
- **Fit:** non-negative band energies by multiplicative updates on the weighted β-divergence (β = 0.5), every atom started with a sine phase (no click), pruned to the budget iteratively (each round keeps the half of the atoms that explain the larger share of the targets and refits; one-shot pruning kept atoms that only worked alongside the ones it dropped), then each atom's sign and gain polished greedily on the real sum's band levels (one pole started twice adds coherently, which the energy fit cannot see).
- **Timing:** the SFZ plays rel<n> from its first sample at the release, and the recordings open with 2–50 ms (median 24 ms) before the gate's trim point, from which the fit measures. Every start of a key's table is moved on by that lead-in, rounded to the 256-sample grid (`rel_lead_steps`), so the engine's noise lands where the sampler's does, within 128 samples. `compare_release.py` scores R1 from the lead-in on.
- **End:** a table ends where its recording does (the blob stores each length). From there its modes in the transient pool fade at 100 /s (−43 dB in 50 ms; `PianoBody::kEndRate`). Its atoms still on the shared bank are moved into the pool at their pole's decay + 100 /s (`PianoBody::endTable`). Before, the bank's mid-range poles rang on for seconds after the recording had stopped. A streamed table (a release past its control tick's first two, see [Control rate and host blocks](#control-rate-and-host-blocks)) ends on the control tick after its end, up to 31 samples late.
- **Level:** the SFZ's rule for the rel regions, $10^{-37/20}\,\frac{1-0.82(1-(v/127)^2)}{1-0.73(1-(v/127)^2)}\,10^{-2\,\mathrm{age}/20}$ (`volume`, `amp_veltrack` against the notes' own, which Piano I does not apply, and `rt_decay` per second of the note's age), × $(1-c)$ × Piano I's global gain, darkened by the strike's distance like the body. With the pedal down the noise waits for the pedal, like the damper. The noise belongs to the key, not to its voice: a key whose note has died away or whose voice was stolen still plays it when it is released (`PetrichorEngine::KeyRelease`, armed at each strike, the age taken from the engine's sample clock). Measured end to end (keys 21, 60, 96 and 105 at V 60 and 124, held 0.5 and 3 s, the noise alone in its first 200 ms, taken to the SFZ's units): within +0.14 to +0.77 dB of the SFZ's rel region at its volume, `amp_veltrack` and `rt_decay`.

The sustain pedal's own sound is modes too (`Tools/hybrid/resynth/pedal.py`): pedalD1/2 (the dampers lifting, then the mechanism and the strings it freed ringing for seconds) with 256 modes, pedalU1/2 (the dampers falling back) with as many as the 2 % rule allows for their 0.70 and 0.56 s (148 and 118 modes), chosen from the body's poles, the first three partials of every key's strings and a sixth-octave grid of noise modes. They play in the transient pool on CC64's edges at the SFZ's −20 dB (down) and −19 dB (up), × $(1-c)$ × the global gain; which of the two recordings of each kind plays is drawn from a seeded generator, so renders stay deterministic. When the pedal lifts, the pedal-down modes still ringing (the strings it freed) are damped at the rate of the key nearest each one (`PianoBody::liftPedal`). `Tools/hybrid/compare_release.py` scores both against the recordings with the gate's metric. The release noise is 2.75 dB from rel<n> (mean over 12 keys, worst 3.33 dB). The pedal is 2.93 dB from its recordings: pedalD1/2 3.14 / 2.99 dB, pedalU1/2 2.67 / 2.91 dB (256 up modes would give 1.95 / 1.87 dB, over the 2 % rule).

#### Release string resonance (I)

When a key's damper lands, the Salamander's sampler plays a second set of recordings beside rel<n>: harmL, harmS and harmV3 (`Data/str_res.txt`, "Release string resonances", `trigger=release`), one of each per 3-key zone from A0 to E6 (23 zones, keys 21–88). Each is what the strings do when that zone's key comes up. The dampers land (about 90 ms), and the key's partials fall some 20 dB in 0.3 s. Then the strings left free (the undamped treble ringing in sympathy, a residual of the bass partials) and the room ring on quietly until the file's fade, 1.9–2.9 s in. Piano I plays them as modes (`Tools/hybrid/resynth/harm.py`, blob section HARM):

- **Tables:** one per recording, 69 in all, in the release noise's form. Atoms sit on the body bank's poles, with starts on a 512-sample grid that reaches the whole file. An atom may carry an extra decay of 6, 20 or 60 /s, in which case it is played as its own pool mode. Each table also has 16 local modes, drawn from the zone's own string partials and third-octave centres. The tables are fitted from the file's first sample, on the gate's band energies, with the release noise's machinery; the starts are searched coarse to fine.
- **Budget:** each table (24 bytes, 12 per atom, 18 per local mode) stays within 2 % of its recording as 16-bit stereo. That allows 859–894 atoms for harmL, 574–638 for harmS and 642–662 for harmV3, 611 kB in all. HARM stores every recording's length, and `audit_blob.py` fails a table above 2 % or one without a length.
- **Joint polish:** a release plays two tables at once, the zone's L or S table and its V3 table. Both recordings hold the same strings, so they add by their relative phase: summed with one of them sign-flipped, the recordings come out 3.4–4.4 dB apart in the gate's terms. Tables fitted one by one would not sum like the recordings. Each L and S table is therefore polished in sum with its zone's V3 table, at the level ratios the SFZ's rule gives at note ages 0.25, 1 and 3 s: each mode keeps its sign and gain, or takes its sign flipped or its gain × 0.71 or × 1.41, whichever brings the summed band levels closer to the recordings'.
- **Level:** the SFZ's rule per group, $10^{\mathrm{vol}/20}\,\frac{1-t(1-(v/127)^2)}{1-0.73(1-(v/127)^2)}\,10^{-r\,\mathrm{age}/20}$:
  - harmL, from velocity 45: −4 dB; $t$ 0.94 (keys 21–37) or 0.90; $r$ 6, 7, 8 or 9 dB/s by register;
  - harmS, below 45: 0 dB; $t$ 0.95 (keys 21–43) or 0.90; $r$ 7;
  - harmV3, at every release: 0 dB; $t$ 0.96; $r$ 2.

  Each is × $(1-c)$ × the global gain and darkened by the strike's distance. The tables go through the release noise's per-key path (`PetrichorEngine::KeyRelease`), so a stolen or silent voice still plays them, and with the pedal down they wait for the pedal. Each ends with its recording. Keys from F6 (89) up have no harm recordings and play none.
- **The damper:** the held note now fades as the sampler fades its sample, at $9/T$ (see Dampers below). The SFZ's release is that fade plus the harm and rel recordings, so the note's damped remnant and the tables do not count the same energy twice. The damper also acts on the shared body bank. Each voice keeps a ledger of its share of the bank's states (what its strikes put there, carried forward exactly). When its damper lands, that share is moved into the transient pool at each pole's decay + the damper's rate: the largest first, up to 256 poles, until all but $10^{-4}$ of the damping's benefit is taken (`PianoBody::damp`). The other keys' shares and the release tables' atoms ring on. Past a control tick's first two releases the share moves up to 2 ms later, as the damper would have left it (see [Control rate and host blocks](#control-rate-and-host-blocks)).

`Tools/hybrid/compare_release.py` checks the whole release (R3) against the SFZ's protocol rendered from the recordings (`Tools/hybrid/sfz_release.py`: the note layer with its release fade, plus rel<n> and the harm recordings by rule). It covers every zone's centre key at V 40 (harmS) and V 100 (harmL), held 0.5 and 2 s, over 1.5 s from the release, with the gate's metric. The release is 2.87 dB from the SFZ's (mean over the 92 items, worst 4.36 dB; pass ≤ 3.0 and ≤ 4.5); by window, attack 2.71, early 2.73 and late 3.16 dB. Without the harm tables (the build before them) the same check gives 8.51 dB, worst 11.16. The worst item is C6 at V 40 held 2 s, whose attack window scores 6.2 dB: the engine's held note at 2 s is about 10 dB under the recorded one there, which is the note model's level, not the release's.

#### Dampers, stealing and level

- **Dampers:** a damper adds a decay rate to every string mode of its key when it lands (at note-off with the pedal up, or when the pedal lifts). Piano I's rate is the Salamander's own release protocol (`Tools/hybrid/resynth/release.py`, `protocol_damper`; `PianoModel::damperRate`). The sampler fades the held note's sample by $e^{-9/(T f_s)}$ per sample, with $T$ = 1.001 s below key 89 and 4 s for keys 89–94. That is 8.99 /s (78 dB/s on top of the string's own decay) up to E6 and 2.25 /s (19.5 dB/s) at F6. What the strings do after the damper lands is the release string resonance above, played from the harm recordings. The rates B11 measured from those recordings (each partial's first 20 dB of fall minus its own decay: 5.4–12.5 /s below 1 kHz, 2.5–9.3 /s above) would count that energy twice, so `release.py` keeps them as evidence only (`fit_damper`). The damper also takes the key's share off the shared body bank (see above). Piano II keeps a T60 of $0.6\ \mathrm{s} \cdot 0.2^{(k-21)/68}$ (0.6 s at A0, 0.12 s at F6); the I ↔ II morph blends the two rates by $c$. Keys from F♯6 (MIDI 90) up have no dampers, as the data shows: rel70 (key 90) rings at its own fundamental before its release noise begins, which no lower key's recording does; that fundamental's line in the tails of keys 90–94 stands 9–24 dB over its neighbours' (89 and below: within 5 dB); and the damped-release recordings stop at 88.
- **Voice stealing:** when all 64 voices are busy, the engine steals the voice with the least kinetic energy, $\sum \lvert y \rvert^2$, over all modes. Released and pedal-sustained voices go before held ones. The stolen voice fades out over 4 ms, and the new note starts on the first control tick after the fade. Its strike is computed during the fade, on a stand-in voice (a copy of the voice as the fade will leave it), and swapped in on that tick: the same samples as striking it there. Striking a key that is still sounding adds to the string's existing motion rather than restarting it.
- **Loudness calibration:** Piano I has no per-key trims. Its level is the measured model's absolute one (the Salamander recordings' own key balance, times one global output gain), so the keyboard is not flat: `PetrichorRender --calibrate 0` reads from about −25 dB (C4) down to about −46 dB (C8) at V = 80, and `--calibrate 0 1` (all 88 keys) has its mean at −32 ± 0.5 dB (−31.9 dB). `Tools/hybrid/check_calibration.py` checks it against the recordings: for each of the 30 anchors at V = 80 the engine's level (check_velocity.py's measure, in recording units) against the recordings' level interpolated at V = 80, every anchor within 0.5 dB (worst 0.14 dB after the per-layer calibration `resynth/level_cal.py` makes of the model)). Piano II's level is `PianoVoice::tineLevelDb()` (see the Level bullet of I ↔ II), checked by `python3 Tools/check_loudness.py` (gates L1 to L7 in its header).
- **Master stage:** a soft knee that is linear up to 0.8 (−1.9 dBFS) and compressed above with $0.8 + 0.2\tanh\!\bigl((\lvert x\rvert - 0.8)/0.2\bigr)$. The output never exceeds 0 dBFS.

#### Control rate and host blocks

- **Block-size invariance:** everything that is not computed per sample happens once per control tick, every 32 samples counted from `prepare()` (`PetrichorEngine::kControlBlock`), whatever block sizes the host uses and wherever it splits them for MIDI events. The rain's drops are drawn once per tick (`RainTexture::beginBlock()`), fused ones land on the strings at the tick and overlaid ones are spawned on their own sample; the piano and master gains advance once per tick; Piano I's modes are pulled back onto their exact poles at the tick's end (`PianoVoice::correctPoles()`, `PianoBody::correctPoles()`: a per-sample pull would round away). What acts on Piano I's transient pool between two ticks acts on its state on its own sample: a hammer contact that lands after its key's damper (its share of the bank moves into the pool at once) and a release table's exact end. The pool is rendered up to that sample first (`PianoBody::eventsTouchPool()`, the same samples bit for bit), so a full pool ranks its slots there, a recycled slot falls silent there, and an ending table's modes fade from there; the pool modes a tick's streamed releases stage are admitted before the tick renders (`body.flushStaged()` at the end of `controlTick()`). `PetrichorTests host` checks it: at 44.1, 48, 88.2, 96 and 192 kHz, a 2 s scene (Piano I chord, Piano II note, pedal, note-offs at odd offsets, weather at the defaults) rendered in host blocks of 1, 7, 31, 33, 513 and 4096 samples and a seeded random pattern nulls against the 32-sample render: bit-identical today (the limit is −90 dB). So do the full-pool scenes at 44.1 and 192 kHz, in blocks of 1, 7, 31, 33, 512, 513 and 4096 and a random pattern: two Piano I notes (keys 21, 22, V90) released 0 or 13 samples after their note-on (before their contacts land), 64 held voices and then 3 or 8 notes stealing voices and released at once, and a release table's exact end (before H1e: −55 to −72 dB).
- **Set-up across control ticks:** an event's set-up can cost far more than a block's rendering: a Piano I release plays its key's release noise and two resonance tables (hundreds of pool modes) and takes the voice's share off the body bank; a strike computes the strings' modes, the crack's deposit and the body's contacts. Many at once (the pedal lifting under 64 notes, CC123, a chord stealing voices) used to land in one block: up to 68 × a plain 32-sample block. The engine now spreads it, deterministically:
  - The first two releases of a control tick (`PetrichorEngine::kExactReleasesPerTick`) are set up at once, exactly. Each further release streams its tables: every pool mode is admitted on the tick before its start (its start sample and value unchanged), and the tables end on the tick after their end, summed with the others ending there (up to 31 samples late). Its strings' dampers land on their sample; its share of the body bank moves on one of the next ticks, at most 2 ms later (`PianoBody::kDamperDelaySeconds`, `dampLater()`), into the pool as the damper would have left it since its sample, summed per pole and rate with the tick's other late dampers (the largest up to 512 poles, until all but $10^{-4}$ of the benefit). Only that share's first ≤ 2 ms ring undamped. With the pool full (a release fills it), which modes keep a slot depends on when they arrive: against an unlimited pool, the streamed releases deviate by −35 to −53 dB, the exact path by −22 to −46 dB.
  - A note waiting for a stolen voice is struck during the fade on a stand-in, its body strike prepared (modes staged, contacts computed), spread evenly over the fade's ticks (earliest deadline first); its tick only swaps them in. Bit-identical. The schedule counts each strike's real contacts before striking it (the crossfade's parts × the hammer's re-contact taps, `PianoVoice::bodyStrikeShape()`), strikes a stand-in only when the body has room to prepare it (`PianoBody::canPrepare()`; the estimate needs no crossfade weights, `PianoModel::crossfadeCount()`, and is kept per pending note), shares the model's amplitudes among the contacts of one anchor and part velocity (a part's taps, an anchor's keys: `PianoBody::kAmpCache`, the last 4 pairs) and a whole contact's values among contacts with the same inputs (an anchor's keys struck at one velocity: `PianoBody::kContactCache`, the last 16), keeps each bank pole's $z^{-1}$ for the re-contacts' one-pole and the share's steps of 1–64 samples from `prepare()`, and copies a voice to its stand-in without the strike's own buffers (`PianoVoice::StrikeBuffer`, written by every strike before it reads them), and a stand-in struck at another stereo width is committed and retuned to the live width. `PetrichorTests standins` checks it: with 64 voices held, a steal whose width changes during the fade renders bit-identically with its strike made on the stand-in and made on its own tick, and only the latter does the strike's work on that tick.
  - Only steals and releases are spread. A chord on free voices strikes every note on its own event, so a large chord can pass the budget on its tick.
  - The release slots are 192 (64 releases × 3 tables; 96 used to evict half of them).
  - Bit-identical speed-ups: the release tables decoded once, every pool pole precomputed per sample rate, the crack's deposit in explicit vectors (AVX where the CPU has it, without FMA), the body contacts' log amplitudes in one pass.

  The engine counts its set-up work per control tick in units of about 1 µs on the reference machine (`getSetupPeak()`). `PetrichorTests` holds the busiest tick of each scene below within `kSetupBudget` (800, twice a plain 64-voice tick there), and `PetrichorTests cpu` checks the wall clock (pin it to an idle core, `taskset -c 3`): 64 sustained voices, then the pedal lifting, 16 notes stealing 16 voices (at V100, V80 and V40), or CC123 in one host block, at 44.1 kHz in blocks of 256 and 32, best of 5 per block: the slowest block within 3 × the scene's median. Here, at blocks of 32, the steals at V100 and V80 run at ×2.2–2.3 and ×2.6–2.7 (before H1e ×4.2 at V80), and V40 sits at the limit, ×2.96–3.10 (×4.4 before), so its wall clock is gated at blocks of 256 only (its set-up work at both). That is the floor of this design here: a V40 stand-in still costs about 75–80 µs to strike, 25 µs to stage and 70–76 µs for each of its two contacts (1024 bank poles, each an `exp` and a `sincos` per channel plus the re-contact's one-pole, all fixed by the exact values), and sixteen of them fill the 4 ms fade's six ticks evenly at 700–800 µs each over a median near 380 µs. A strike reads its velocity-independent values from tables that `PianoModel` builds once per process at the first `prepare()` (3.3 MB: the strings' amplitudes per layer, the strike modes' at each layer centre, the crossfade per anchor and integer velocity), each the exact value it computed before. A longer steal fade or a cheaper contact would be needed for margin at V40. It also prints, for information, steals past the design: 16 at V25 (with the default crack, 16 stealing notes at 29 velocities between V15 and V47 strike more re-contacts and peak at 1165 units; 8 notes stay within 590), 16 and 32 at V20 with crack 1 (6 contacts each), 32 at V100 (more than the 24 stand-ins).
- **Parameter glides:** the parameters that act continuously glide once per control tick toward the host's value with a 20 ms time constant (`PetrichorEngine::SmoothedParams`, `kSmoothSeconds`): `stereo_width`, `tuning` (the sympathetic combs' delays), `resonance`, `piano_character` (the combs' share), `rain_level`, `rain_blend`, `wind_blend`, `wind_timbre`, `turbulence`, `storm_follow`, `piano_level` and `master`. The two gains then follow their own one-pole (0.05 per tick at 48 kHz, about 13 ms at every rate), ramped linearly across each tick's samples. Wind speed (0.35 s), rain rate (0.25 s) and the air level (one tick) glide in their own models; the strike-time controls (hammer, sustain, unison, crack, absorption, distance, rumble) act at the next strike and the pedal sound at its event, from the host's value. Until the first sample after `prepare()` the glides sit on the host's values, so a setting made before playing renders as if it had never moved. `PetrichorTests host` jumps each of the 28 parameters from its minimum to its maximum and back, under a held chord with the pedal and weather and with the weather alone, at host blocks of 512 and 1: no jump clicks (each 1 ms frame of the first difference within 6 dB of the constant renders' envelope over ±8 ms and the weather's own level, no sample step over twice the largest of theirs within ±8 ms of it, at least the weather's own), at 1.0, 1.024, 1.2105, 1.504 and 1.7 s. A negative control runs with it at 13 times from 1.0 s to 1.9 s: the hard splice of the two constant renders at the jump, the click an unsmoothed jump would make, is flagged wherever its step is a real discontinuity (over 4× the renders' largest step within ±8 ms; 221 of the 228 splices with a real step flagged, the other 7 no larger than the weather's own largest step).

### Spec vs. implementation at a glance

| Spec | Implementation |
|------|----------------|
| Hammer = lightning impulse $\delta(t)$ | The hammer *is* the lightning: a gamma felt pulse plus the crack $A e^{-t/\tau} n(t)$, convolved with soft re-contacts, drives the string; only II's soundboard knock is heard directly (I's hammer and action transients are modes the same force drives) |
| Transient through a distance-dependent low-pass | Exact $e^{-\alpha(f_n) x}$ weighting of every partial's excitation |
| Multi-tap delay or convolution $h(t)$; decay and wet mix vs. velocity | In the contact: up to 5 soft re-contacts for distant strikes; then, below middle C, the rumble's modulation of the string (pitch sag and darkening during its swells, level held) for `rumble_decay` × (0.5 + 0.5d) s |
| fBm spatial gust field | Temporal −5/3 noise (fBm with H = 1/3), with independent realisations per voice and per tap instead of a spatial field |
| Kolmogorov −5/3 LFO | Pole/zero cascade, time-warped so the Strouhal corner moves without changing the spectrum's shape |
| Strouhal LFO from the note | $L = c/f_0$ (the note's wavelength); $U$ is the instantaneous gusting speed |
| Micro-pitch vibrato | Fuse: the note's pitch follows the local wind like an Aeolian tone, $(U_\mathrm{key}/\bar U)^\delta$; overlay leaves it alone |
| Resonant band-pass sweep | Per-mode weights in the modal sum, plus a gust brightness tilt, at a held level |
| Granular rain layer over the sustain | Overlay: grains + hiss that follow the wind and the piano. Fuse: each drop kicks the pitch of the partials in its band (a shimmer, no added sound) |
| Rain density from $N(D)$ | Drop flux $\int N v_T\, dD$ × 0.015 m² as a Poisson rate; flux-weighted diameters |
| Rain linked to wind LFO amplitude | $R = R_0 (1 + \min(\bar U/8, 1)(g - 1))^{3c}$, from the storm-wide gust factor |
| Brighter rain in gusts | Each drop's tick brightens with the vector impact speed ($1200\,\lvert\mathbf v\rvert^{0.7}$ Hz); the distant-rain bed's bandwidth follows the mean impact speed |
| (not in spec) | Piano I resynthesised from a real grand, a Rhodes-style tine (II), Minnaert bubbles, Aeolian wire whistles, wind roar, tension glide, energy-based voice stealing |

---

## MIDI mapping

All MIDI channels are treated alike. MIDI is handled in `PluginProcessor::handleMidi()` and forwarded to `PetrichorEngine`.

| Message | Engine call | Effect |
|---------|-------------|--------|
| Note-on **key** | `noteOn()` → `PianoVoice::strike()` | Pitch (A4 tuning plus Railsback stretch), $B$, T60, strike point, hammer corner, pan (bass left). Sets the Strouhal obstacle $L = c/f_0$ and therefore the wind LFO tempo. |
| Note-on **velocity** $V$ | `noteOn()` | Hammer speed $0.35 \cdot 17^{V/127}$ m/s (brightness and contact time) **and** distance $x = x_\mathrm{max}(127 - V)/126$, which sets the tone absorption and the hammer's re-contacts. |
| Note-off, or note-on with velocity 0 | `noteOff()` | Lowers the damper (Piano I: the sampler's release fade) and plays Piano I's release noise and release string resonance for the key. With the sustain pedal down all of them wait for the pedal's release. Keys from F♯6 (MIDI 90) up have no damper, but their release noise plays. |
| Repeated note-on of a sounding key | `noteOn()` | Re-strikes the same voice, adding to its motion. |
| **CC64** sustain (≥ 64 = down) | `setSustainPedal()` | Dampers stay up; on release, every voice whose key is no longer held is damped, and every such key struck since its last release plays its release noise (also when its voice has gone). Piano I plays the pedal's own sound on each edge (pedalD / pedalU). |
| **CC67** soft pedal (≥ 64 = down) | `setSoftPedal()` | Una corda, for notes struck while it is down: hardness −0.25, impulse ×0.75, and (I) 1.5 × the fitted string components that are not a partial's strongest (the aftersound). |
| **CC120** All Sound Off | `fadeSoundOff()` | The piano (voices, Piano I's body, the sympathetic strings) fades out over 3 ms (a raised cosine, per sample), then every voice, the body and the combs are cleared and both pedals released: silent within 5 ms, no click. The weather (wind and rain) is not a note and keeps sounding. A note-on during the fade ends it at once. `allSoundOff()` is the same without the fade (used by `reset()`). |
| **CC123** All Notes Off | `allNotesOff()` | Releases both pedals, drops queued notes and damps every voice. Undamped treble strings still ring out. |
| **CC121** Reset All Controllers | `setSustainPedal(false)`, `setSoftPedal(false)` | Releases the pedals. Keys still held keep sounding. |
| Keys 0–20 and 109–127 | `noteOn()` | Played at their true pitch: the models of keys 21–108 are transposed, and any mode that would land above 0.45 $f_s$ is left out (at 44.1 kHz and 192 kHz alike). |
| Pitch bend, mod wheel, aftertouch, other CCs | none | Ignored. |

---

## Parameters

All 28 parameters are defined in `Source/Plugin/Parameters.h`, which is the single source of truth. Each one is an automatable `AudioParameterFloat` with `ParameterID{id, hint}`, mapped by member pointer onto `EngineParams` in physical units. The 27 original parameters have version hint 1; a parameter added later takes the state version it arrived in as its hint (`storm_follow`: 2), so the Audio Unit lists it after the original ones (JUCE sorts AU parameters by version hint, then by a hash of the id; a new one at hint 1 would shift the others' indices in Logic and GarageBand). Where the "Skew centre" column has a value, that value sits at the knob's midpoint (`setSkewForCentre`). Unitless 0 to 1 controls are displayed as percentages.

| id | Name | Range | Default | Skew centre | What it does physically |
|----|------|-------|---------|-------------|-------------------------|
| `hammer_hardness` | Hammer Hardness | 0 – 1 | 0.5 | | Felt stiffness. Scales the hammer's spectral corner by $2^{1.6(h-0.5)}$ (±0.8 octave). |
| `sustain` | Sustain | 0.3 – 3 × | 1.0 | 1.0 | Multiplies every string T60 (divides the measured decay rates; for II, $\sigma_1$ and $b_3$). |
| `unison` | String Detune | 0 – 4 ct | 1.2 | | Unison beating: scales the measured beats of Piano I (1.2 = as recorded); II's chorus detune. |
| `stereo_width` | Stereo Width | 0 – 1 | 0.7 | | Keyboard pan spread, bass left and treble right, up to ±0.85. |
| `piano_character` | Piano I/II | 0 – 1 | 0 | | I (a real grand, resynthesised from the Salamander C5) ↔ II (Rhodes-style tine); morphs every partial. |
| `resonance` | String Resonance | 0 – 1 | 0.5 | | I: sympathetic string resonance, blooming with the sustain pedal. |
| `piano_level` | Piano Level | −24 – +6 dB | 0 | | Gain of the string bus. |
| `tuning` | Tuning A4 | 415 – 466 Hz | 440 | | Reference pitch, before stretch tuning. |
| `storm_distance` | Storm Distance | 50 – 4000 m | 600 | 800 | $x_\mathrm{max}$: the distance of a velocity-1 strike. Velocity 127 is always overhead. |
| `crack_level` | Crack | 0 – 1 | 0.3 | | The strike's edge: amplitude $A$ of the crack in the hammer's force (heard through the string), the hammer's re-contacts ($\mu = 0.67\,d \cdot$ value) and II's soundboard knock. |
| `air_absorption` | Air Absorption | 0 – 1 | 0.35 | | Fraction $a$ of the strike distance applied to every partial's excitation as $e^{-\alpha(f_n)xa}$. |
| `rumble_mix` | Rumble | 0 – 1 | 0.5 | | Depth of the rumble's modulation below middle C, $D$ = value × (0.6 + 0.4 d) × thunder's register: during each swell the pitch sags 20 D cents and the tone darkens toward the rumble spectrum (exponent 0.45 D), at a held level; 0 = off. About 4 cents and −3.5 dB above 8 $f_1$ at A1, V 80, by default. |
| `rumble_decay` | Rumble Decay | 0.5 – 12 s | 3.5 | 4.0 | Time scale $T$ of the rumble's 2–4 swells, × (0.5 + 0.5 d): distant strikes roll longer. The plug-in's tail is `max(66, 58 × Sustain)` s plus this value (see Building). |
| `wind_speed` | Wind Speed | 0 – 30 m/s | 8.0 | 8.0 | Mean wind $\bar U$, which glides with a 0.35 s time constant. Storm Follow raises it with the playing. |
| `turbulence` | Turbulence | 0 – 1 | 0.35 | | Turbulence intensity $I = \sigma_u/\bar U = 0.6 \times$ value. |
| `gust_length` | Gust Length | 2 – 100 m | 12 | 15 | Integral length scale $L_u$. The gust corner is $\bar U/(8.41 L_u)$, so longer means slower gusts. |
| `wind_blend` | Wind Overlay/Fuse | 0 – 1 | 0.7 | | Equal-power blend: overlay (audible wind layer) ↔ fuse (wind inside the notes). |
| `wind_pitch` | Wind Pitch | 0 – 1 | 0.35 | | Fuse: depth of the Aeolian pitch law, $\delta = 0.06 \cdot$ value $\cdot \varphi_w \cdot \min(\bar U/8, 2)$. |
| `wind_timbre` | Wind Timbre | 0 – 1 | 0.4 | | Fuse: gust brightness tilt and band-pass emphasis, at a held level (mid and side gains keep the predicted output power). |
| `wind_air` | Air Level | 0 – 1 | 0.3 | | Overlay: level of the audible wind, roar $\propto U^2$ and Aeolian wire whistles. |
| `rain_rate` | Rain Rate | 0 – 150 mm/h | 8.0 | 15 | $R_0$, the rainfall rate at the mean wind speed. Storm Follow raises it with the playing. |
| `rain_coupling` | Wind Coupling | 0 – 1 | 0.6 | | $c$ in $R = R_0(1 + \min(\bar U/8,1)(g-1))^{3c}$: how strongly rain follows the gusts. |
| `rain_level` | Rain Level | 0 – 1 | 0.35 | | Texture amount $\ell$ in both modes: overlay gain $3.15\,\ell^{1.5}$; fused, the shimmer's depth ($k \propto \sqrt{\ell}$, about 1.3 cents RMS at the default). At 0, no drops are generated. |
| `rain_surface` | Puddles | 0 – 1 | 0.3 | | Ground type, from 0 (leaves and soil) to 1 (standing water). Sets the probability and level of Minnaert bubbles (overlay); fused, the same odds turn a drop's kick sharp (a bubble's rising chirp). |
| `rain_blend` | Rain Overlay/Fuse | 0 – 1 | 0.5 | | Equal-power blend: overlay (rain layer beside the piano) ↔ fuse (rain inside the notes). |
| `rain_follow` | Piano Follow | 0 – 1 | 0.6 | | Overlay: how much the rain layer follows the piano's envelope and spectral centre. |
| `master` | Master | −24 – +6 dB | −2.0 | | Output gain ahead of the soft-knee limiter. |
| `storm_follow` | Storm Follow | 0 – 1 | 0.5 | | Wind and rain rise with the playing (note-on velocity and rate): mean wind × (1 + φA) ≤ 30 m/s, rain rate × (1 + 9φA) ≤ 150 mm/h; A builds over 1–2 s, calms over several. 0 = off. States saved before v2 load 0. Shown in the Rain panel; appended last so the earlier parameters keep their index. |

---

## Building

### Prerequisites

| | Requirement |
|---|---|
| All platforms | CMake ≥ 3.22, a C++17 compiler, Git (to fetch JUCE 8.0.9). For the plug-in UI only: Node.js 18+ with npm. |
| Linux (Debian/Ubuntu) | `pkg-config` and the JUCE development packages listed below |
| Windows | Visual Studio 2022 (MSVC) and the **WebView2 SDK**, i.e. the NuGet package `Microsoft.Web.WebView2` (see below) |
| macOS | Xcode or the Xcode Command Line Tools. AU is built only on macOS. |
| Regenerating Piano I's data (optional) | Python 3 with numpy, scipy and soundfile, ffmpeg, and the Salamander Grand Piano V3 SFZ edition (see "Piano I" above). The generated blob is in the repository, so a normal build does not need any of this. |

To install the Linux packages:

```sh
sudo apt install build-essential cmake git pkg-config \
  libasound2-dev libjack-jackd2-dev libcurl4-openssl-dev libfreetype-dev libfontconfig1-dev \
  libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev \
  libxrender-dev libwebkit2gtk-4.1-dev libgtk-3-dev
```

The project sets `JUCE_USE_CURL=0`, so `libcurl4-openssl-dev` is optional. On older distributions, `libwebkit2gtk-4.0-dev` also works.

**Windows and WebView2:** Windows builds always use WebView2, because the editor serves its page through the web view's resource provider, which only the WebView2 backend supports. The build statically links the WebView2 loader (`NEEDS_WEBVIEW2` and `JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1`), so CMake must be able to find the NuGet package. JUCE's `FindWebView2.cmake` suggests installing it from PowerShell:

```powershell
Register-PackageSource -provider NuGet -name nugetRepository -location https://www.nuget.org/api/v2
Install-Package Microsoft.Web.WebView2 -Scope CurrentUser -RequiredVersion 1.0.1901.177 -Source nugetRepository
```

If the package is installed somewhere else, point JUCE at it with `-DJUCE_WEBVIEW2_PACKAGE_LOCATION=<dir>`.

End users need the Edge WebView2 Runtime, which ships with Windows 11 and current Windows 10. On every OS, the editor uses the system web view: WebView2 on Windows, WKWebView on macOS and WebKitGTK on Linux.

### Engine only: tests and offline renderer

This build needs no JUCE, no npm and no network.

```sh
cmake -S . -B build-engine -DPETRICHOR_ENGINE_ONLY=ON
cmake --build build-engine --parallel
ctest --test-dir build-engine --output-on-failure   # or: ./build-engine/PetrichorTests

mkdir -p renders
./build-engine/PetrichorRender renders               # writes 8 demo WAVs (24-bit, 48 kHz, stereo)
./build-engine/PetrichorRender --calibrate           # per-key loudness table
python3 Tools/hybrid/compare_release.py              # Piano I's release noise, pedal and whole release (R1-R3) vs the recordings
python3 Tools/check_docs.py                          # the docs: no stale terms, params.js = Parameters.h, the credit, the parameter table
python3 Tools/hybrid/check_decay.py --engine         # Piano I's held notes vs the recordings at 0.5 / 1 / 2 / 3 s, scored against each take's room floor (D1)
python3 Tools/hybrid/check_crossfade_late.py --renderer build-engine/PetrichorRender   # the velocity crossfade does not swell later (0.5-3 s)
python3 Tools/hybrid/scan_band_regression.py <Samples> --baseline OLD/PetrichorRender --renderer build-engine/PetrichorRender   # no band worse vs the recordings
```

`PetrichorRender <dir>` writes into an existing directory (the default is `.`). Renders are deterministic, so a before/after comparison of the files is a valid regression check. Demos 01–07 play at the factory `storm_follow` 0.5 and 08 at 1; `PETRICHOR_STORM_FOLLOW=<0..1>` sets it in every demo, and `PETRICHOR_STORM_FOLLOW=0` renders them as before the storm followed the playing.

| File | What you hear |
|------|---------------|
| `01_velocity_is_distance.wav` | The same D-minor chord at V = 127, 100, 72, 44 and 18: from an overhead crack to a distant, darker strike rolling in the bass |
| `02_wind_overlay_to_fuse.wav` | Held chords in a gusty 14 m/s wind while `wind_blend` sweeps from overlay (the wind's roar and whistles, 0–8 s) to fuse (the notes themselves bend and brighten, from about 24 s) |
| `03_rain_overlay_to_fuse.wav` | A slow phrase while `rain_blend` sweeps from an overlay rain layer that follows the piano (0–8 s) to rain that only exists inside the notes (from about 24 s) |
| `04_storm_prelude.wav` | A short D-minor prelude as the storm builds (wind 4 → 16 m/s, rain 3 → 28 mm/h), with a fortissimo strike and distant rumbles in the coda |
| `05_dry_piano.wav` | The bare instrument: A0 to A7 at V = 90, then a C chord at V = 20 to 120 |
| `06_piano_I_to_II.wav` | The same phrase three times: the resynthesised grand (I), halfway, and the Rhodes-style tine (II), with a hard hit (bark) and a soft one (near-sine) |
| `07_thunder_strike.wav` | A0, E1 and an A1 chord three times: with the crack (and its re-contacts) off, at the default and at full |
| `08_storm_follows_playing.wav` | Storm Follow at 1 from wind 8 m/s and rain 8 mm/h: a calm phrase (2 notes/s, V50) leaves the weather near its settings, a D-minor run accelerating to 12 notes/s at V110 raises it to about 16 m/s and 78 mm/h, and in the silence after it the storm calms over several seconds |

`--calibrate [c] [step]` strikes every `step`-th key (default 3, the sampled keys; 1 for all) at piano character c (default 0) from A0 to C8 at V = 80, with all weather off. It prints the RMS level of the first 0.5 s, after a 100 Hz high-pass, and the mean over the keys it struck. Use it after any change that affects level: keep Piano I's mean over all 88 keys (`--calibrate 0 1`) at −32 ± 0.5 dB and run `Tools/hybrid/check_calibration.py` (Piano I's key balance is the recordings', not flat); Piano II's loudness is not read off this crude meter (it hides II's bass and sustain): `python3 Tools/check_loudness.py` renders it against Piano I's ISO 532-1 loudness (needs `pip install -r Tools/requirements-loudness.txt`: mosqito 1.2.1 and matplotlib; the tools exit with status 2 without them), and `Tools/fit_tine_level.py` refits its table.

The test suite (`Tests/EngineTests.cpp`, with the host tests in `Tests/HostTests.cpp`) has no framework dependency. `PetrichorTests <name>` runs only the tests whose name contains `<name>` (case-insensitive; `host` runs the host tests). It prints its own totals and must end with `0 failures` (3045 checks when this was written):

- the Marshall-Palmer $\Lambda$ and the flux-weighted sampling,
- $v_T$ and the vector sum,
- the Strouhal mapping,
- the $f^2$ absorption law and the cascade fit,
- the Kolmogorov slope and variance,
- A4 pitch and C2's measured, stretched partials,
- the velocity → distance → brightness chain,
- thunder's strike never sags the pitch by itself; below middle C its rumble sags it (at most 20 D × 1.2 cents, back to the plain note after the swells), darkens the upper partials against the lower, adds nothing under the note's first partial, holds the level (1 dB at mix 0.5, 2 dB at mix 1), stays finite at the extremes and changes nothing from middle C up (bit-identical renders),
- Piano I against the model: partial levels, the double decay, the model's body, strike modes, release, harm and crossfade sections being present and within their atom budgets (the blob's size budget is `audit_blob.py`'s),
- Piano I's velocity continuity at the default unison and stereo width (keys 21, 33, 60, 96, 104 and 105, every velocity, 0.5 s): each velocity step's level within max(1 dB, the step the two layer centres force + 0.5 dB) and each third-octave band's within max(1.5 dB, its forced step + 0.5 dB); a step down only where the layer centres themselves fall, and by no more than that fall + 0.1 dB; the SFZ's velocity gain below the softest layer (1 dB); at each layer's own velocity the layer's model, to 0.1 dB and a null,
- a treble LFO faster than the bass,
- gust-coupled rain density and brightness,
- thunder in the hammer-string contact (one contact when close, a longer rolling contact when distant; the crack heard only through the string's own modes),
- wind overlay leaving pitch alone and wind fuse bending it, growing in over the strike; the fused wind timbre moving the spectral centroid at a held level,
- the storm following the playing: the activity against a float64 simulation of its law (four cases, within 0.005), harder and faster playing raising it more, a V0 note-on depositing nothing, the calm after the playing, only `prepare()` resetting it, the reported wind and rain equal to the law's and capped at 30 m/s and 150 mm/h, the fused drops and wind following it, follow 1 bit-identical to 0 with the weather off, and K1 with dense playing (10 notes/s V100, then a held C4: within 1 dB at the defaults and 2 dB at the extremes),
- overlay rain following the piano; fused rain silent without notes, kicking the partials in a drop's band without adding energy, adding no hiss, holding the notes' level and staying finite at its extremes,
- piano I ↔ II: II rounder than I, harmonic, barking harder when struck harder; sympathetic strings ringing with the pedal,
- Piano I's release: the dampers (a damped key falls ≥ 20 dB within its fitted time, an undamped one loses < 1 dB in the 100 ms after its release), the release noise at the SFZ's level through the body, an exact sum of its atoms and modes up to its recording's end (keys 60 and 96 against a double-precision synthesis, < −55 dB), still played when the key's voice has gone idle (key 105 after 3 s), and the pedal's sound,
- Piano I's release string resonance: the 69 harm tables, each release of keys 21–88 playing its zone's harmL or harmS and harmV3 (none above), the two tables at the SFZ's level (a null against their own synthesis, < −55 dB), and the damper on the body bank (nothing changes before the release; 0.5 s after it the note is > 35 dB down, and > 3 dB further down than with the bank left ringing),
- stability with extreme settings at 96 kHz (finite output, peak ≤ 1),
- 64 sustained voices with all weather running faster than real time (`PetrichorTests` gates `< 10 s` for 10 s of audio, since a wall-clock limit is flaky on a shared machine; `taskset -c 3 PetrichorTests cpu` takes the best of 5 and requires ≤ 7.5 s, i.e. ≥ 1.3× real time; 6.0 s best of 5 here at 48 kHz, read before Storm Follow: the scene plays 29 hard notes a second, so at the default Storm Follow its wind rises from 8 to 12 m/s, the wind-timbre weights refresh more often and the scene costs about 5 % more than at Storm Follow 0, where the engine is as fast as before),
- the host's view: block sizes and split points that change nothing, parameter jumps that do not click, the storm's activity bit-identical across host blocks (1 to 4096, at 44.1, 48 and 96 kHz) and after a mid-run `prepare()`, and no block whose event set-up exceeds the budget (see [Control rate and host blocks](#control-rate-and-host-blocks)).

### In a browser (quick tests)

`Tools/web/build_web.py` builds a one-page browser version: the engine compiled to WebAssembly (clang's `wasm32-wasi` target), running in an AudioWorklet (or on the main thread where a browser refuses worklets), driven by the plug-in's own UI through a stand-in for the JUCE backend (`Tools/web/shell.js`). The parameter table is the plug-in's (`Parameters.h` with `PETRICHOR_SPECS_ONLY`), so nothing can drift. The page adds computer-keyboard playing (A S D F … from C4, W E T Y U O P the black keys, Z/X octave, C/V velocity, Space the sustain pedal) and Web MIDI where the browser allows it.

```sh
sudo apt install wasi-libc libc++-18-dev-wasm32 libc++abi-18-dev-wasm32 libclang-rt-18-dev-wasm32
(cd frontend && npm run build)
python3 Tools/web/build_web.py out/petrichor-web.html    # one 5.0 MB file, everything inlined (engine 3.5 MB of it)
python3 Tools/web/build_web.py --wasm-out out/petrichor.wasm   # the engine's .wasm alone (also next to an html, in one build)
```

The output is an HTML fragment for hosts that wrap pages in their own document; wrap it in `<!doctype html><html><body>…</body></html>` to open it from disk or a local server.

**Speed and checks in node** (no npm packages; node loads the same `.wasm` through the worklet's own wrapper, `Tools/web/worklet.js`):

- `node Tools/web/bench.mjs out/petrichor.wasm [rate] [seconds]` renders 16 sustained voices (pedal down, Sustain 3, keys 21–108 spread, the default weather) for 10 s at 44.1 kHz in 128-sample blocks, the AudioWorklet quantum, and prints the real-time factor (gate ≥ 2×; best of 3 after a warm-up); then 64 voices for information. Measured in node 22 on one pinned core: 16 voices about 8× real time, 64 voices about 2.1×.
- `node Tools/web/render_note.mjs out/petrichor.wasm --note <key> <velocity> <seconds> <out.wav> [character] [resonance] [width] [settled] [masterDb]` and `--events <events.txt> <seconds> <out.wav> [character]` render through the Wasm engine with `PetrichorRender --note` / `--events`' bare settings and arguments (48 kHz, `--rate` changes it), for listening tests.
- `python3 Tools/web/check_wasm.py [--wasm f] [--html f]` renders keys 21, 60, 84 and 108 (V 80, 3 s, Piano I) and two pedal passages both ways and requires the Wasm render to null against the native one at ≤ −60 dB (measured −110 to −130 dB), reports the engine blob (≤ 4 MB) and the page size, and renders a pedalled passage with the default weather in blocks of 128, 37 and 1, which must null at ≤ −90 dB against the 128 render (measured: identical).

WebAssembly has no flush-to-zero mode, so the web build zeroes a mode whose state has fallen under 1e-20 (−400 dB), once per control tick (`PianoVoice::controlTick`, `#if defined (__wasm__)`, so block sizes change nothing): without it the decayed modes of a sustained chord crawl through the subnormal range and the cost grew from 0.2 s to 1.4 s per second of audio within 20 s. Native renders are untouched.

### Full plug-in

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

What this build does:

- **JUCE 8.0.9** is fetched with `FetchContent` at configure time, which needs network access. To use a local checkout instead, which is faster and works offline, add `-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE`. The checkout should be at tag 8.0.9.
- **The UI** is rebuilt by CMake whenever the frontend sources or configuration change (`frontend/src/**`, `index.html`, `package.json`, `package-lock.json`, or the Vite, Tailwind and PostCSS configs). The rebuild runs `npm ci` (including devDependencies) followed by `npm run build`. If npm is not installed, CMake uses an existing `frontend/dist/index.html`, and fails if there is none.
- **Formats** are VST3, AU (macOS only) and Standalone. The artefacts go to `build/PetrichorPiano_artefacts/Release/{VST3,AU,Standalone}/`. `COPY_PLUGIN_AFTER_BUILD` is off, so copy `Petrichor Piano.vst3` (or `.component`) into your plug-in folder yourself.
- **Tests and renderer** are also built in this mode (`PETRICHOR_BUILD_TESTS=ON`). If they get in the way, pass `-DPETRICHOR_BUILD_TESTS=OFF`.

| CMake option | Default | Effect |
|--------------|---------|--------|
| `PETRICHOR_ENGINE_ONLY` | `OFF` | Build only the engine, tests and renderer, with no JUCE and no npm |
| `PETRICHOR_BUILD_TESTS` | `ON` | Build `PetrichorTests` and `PetrichorRender` |
| `PETRICHOR_PLUGIN_TESTS` | `OFF` | Also build `PetrichorPluginTests`, the console app that drives the processor and editor (needs JUCE) |
| `FETCHCONTENT_SOURCE_DIR_JUCE` | unset | Use a local JUCE checkout instead of fetching one |

The engine is always compiled with `-O3` on GCC and Clang, even in Debug, because the modal bank relies on auto-vectorisation.

**Plug-in tests.** `-DPETRICHOR_PLUGIN_TESTS=ON` adds `PetrichorPluginTests` (`Tests/PluginTests.cpp`), which runs the real `PetrichorAudioProcessor` and editor the way a host does and must report `0 failures`. On Linux it needs a display, so run it under Xvfb: `xvfb-run -a build/PetrichorPluginTests_artefacts/Release/PetrichorPluginTests [state|hygiene|midi|automation|lifecycle]`. Its sections: **state** (versioning, the v0, v1 and v2 fixtures `Tests/fixtures/state_v0.bin`, `state_v1.bin` and `state_v2.bin`, v0 and v1 loading `storm_follow` 0, a newer version, missing ids, NaN, out-of-range, empty, truncated and random data, the 28-parameter round trip), **hygiene** (latency, `reset()`, the measured tail, 0 samples, more samples than prepared, a mono bus, no allocation in `processBlock`), **midi** (MidiBuffers on all 16 channels, V0, CC64/67/120/121/123, same-sample note pairs, 1000 events in one block, host MIDI with pending on-screen notes, the UI note queue's order, reserve, stale notes and a writer thread, the editor releasing held keys), **automation** (each of the 28 parameters jumped min ↔ max by `setValueNotifyingHost` on the message thread while an audio thread renders blocks of 32 and of 4096: once between the two blocks that meet at 1.0 s, judged by the engine tests' click metric and its hard-splice negative control (`Tests/ClickMetric.h`), and once racing `processBlock`, which must equal bit for bit the jump at the start of the block that took the value; no allocation on the audio thread; then every slider relay driven from the page as `frontend/src/juce.js` does, with the host seeing gesture begin, changes and end, and host changes reaching the page) and **lifecycle** (20 cycles of opening the editor in a window, sizing it 1120 × 740, 900 × 600, 2000 × 1400 and beyond the limits, and closing it: RSS growth, WebKit processes left over). The allocation counter counts `new` in all its forms and, on glibc, `malloc`, `calloc`, `realloc` and the aligned allocators, on the armed thread only, and checks itself at the start of each section that uses it. `Tools/host/check_h2.sh` builds everything (pinned with `taskset -c 0,1`) and prints one PASS or FAIL line per item: 0 the build and warnings, 1–4 the Release sections, 5 the lifecycle in a Debug build (`build-debug`, JUCE's leak detector, a 2560 × 1600 Xvfb screen), 6 pluginval at strictness 10 (set `PETRICHOR_JUCE_DIR` to a local JUCE checkout, and `PETRICHOR_PLUGINVAL` to a pluginval binary; without it item 6 is SKIP). `Tools/host/run_pluginval.sh [pluginval] [plug-in.vst3]` runs pluginval headless and keeps its log in `out/pluginval/`; nothing is downloaded by the repo.

**Saved state.** The plug-in's state is the APVTS tree as XML in JUCE's binary wrapper: root `PETRICHOR` with `stateVersion="2"` and `pluginVersion`, and one `PARAM id value` per parameter (28). Version 2 added `storm_follow`; version 1 added the root's attributes. A state with no `stateVersion` (or one that is not a positive number) is v0 (builds before versioning: the same ids) and loads as is. A newer version loads the ids this build knows and ignores the rest. Every id is then set explicitly: a missing id, or one whose value is not a finite number (NaN, inf, text), goes to its starting value, and a number outside its range is clamped. The starting value is the default, except for a parameter added after the state's version (`params::kLegacyValues` in `Parameters.h`): v0 and v1 states load `storm_follow` as 0, so a song saved before it sounds as it did. The parameter ids carry a version hint: 1 for the original 27, and a later parameter takes the state version it arrived in (`storm_follow`: 2), so the Audio Unit keeps the original 27 at their indices in Logic and GarageBand. Empty, truncated, random or wrong-root data changes nothing.

**Latency and tail.** The plug-in reports a latency of 0 (the engine has no look-ahead). It reports a tail of $\max(66,\ 58\,s) + T_r$ seconds for Sustain $s$ and Rumble Decay $T_r$: measured, A0 at V127 with the pedal down and no weather takes 59.5 s (Sustain 0.3 to 0.5), 64 s (1), 115 s (2) and 170 s (3) to fall below −90 dBFS after its note-off. `reset()` may be called from any thread, so it only raises a flag; the next `processBlock` silences every voice, the body and the combs at once, before it handles MIDI (the weather goes on).

---

## Frontend ↔ backend contract

The editor (`Source/Plugin/PluginEditor.*`) is a single `juce::WebBrowserComponent` that hosts the React UI. The UI's internals are free to change, but it must keep to this contract.

**Page loading.** On macOS and Windows the editor serves the bundled `index.html` from memory through JUCE's resource provider. On Linux, JUCE 8.0.9 relays resource-provider responses to its WebKit helper process through a pipe as JSON and drops messages that arrive in pieces; the ~1.4 MB encoded page does, which crashes the helper. So on Linux the editor writes the page once to `$TMPDIR/PetrichorPiano/ui-<hash>.html` and loads it from disk (`PluginEditor::pageUrl()`). Native integration (relays, native functions, events) works the same either way.

- **Delivery:** Vite and `vite-plugin-singlefile` build the UI into **one self-contained `frontend/dist/index.html`**, with scripts, styles and fonts all inlined. `juce_add_binary_data(PetrichorFrontend)` embeds that file in the binary. The resource provider serves only `/` and `/index.html`; any other URL returns not found, and nothing is ever loaded from the network.
- **Parameters:** each parameter has a `juce::WebSliderRelay` named exactly by its parameter id, bound to the APVTS parameter with a `WebSliderParameterAttachment`. The relay names are listed in `window.__JUCE__.initialisationData.__juce__sliders`. Each relay talks on the event `"__juce__slider" + id`, using JUCE 8's slider protocol (the same one behind `getSliderState()` in JUCE's `index.js`):
  - **UI → plug-in:** `{eventType: "requestInitialUpdate"}`, `{eventType: "valueChanged", value: <scaled>}`, `{eventType: "sliderDragStarted"}` and `{eventType: "sliderDragEnded"}`.
  - **Plug-in → UI:** `{eventType: "valueChanged", value: <scaled>}`, and `{eventType: "propertiesChanged", start, end, skew, name, label, numSteps, interval, parameterIndex}`.

  The `skew` carries the `Parameters.h` skew centre, so the UI maps knob position exactly as the host does. `frontend/src/params.js` mirrors the ids, ranges, defaults and skew centres in `Parameters.h`. If they disagree, `Parameters.h` wins.
- **Native functions** (listed in `__juce__functions`):
  - `noteOn(key, velocity)`: key 0 to 127, velocity 1 to 127, in MIDI units.
  - `noteOff(key)`.

  They are invoked with `emitEvent("__juce__invoke", {name, params, resultId})` and complete with `"__juce__complete" {promiseId, result}`. Both functions write to the processor's `UiNoteQueue`, a single-reader `juce::AbstractFifo` of 1024 notes (the writers share a lock the audio thread never takes). The next `processBlock` reads it at sample 0, after the host's events at sample 0, and plays each note as a channel-1 note-on or note-off through the same handler as host MIDI; the host's `MidiBuffer` is never written, and reading allocates nothing. The last 128 slots take only note-offs, so every held key can always be released; a note-on that waited more than 500 ms (no `processBlock` meanwhile) is dropped when read, and so is its note-off (it would release a host note held on the same key); `prepareToPlay` discards what is queued, a discarded note-on's later note-off with it. `noteOff` releases only keys the on-screen keyboard pressed (a host's note is the host's to release), and closing the editor releases the keys it holds.
- **Event `"telemetry"`:** about 30 Hz, sent only while the editor is visible (`emitEventIfBrowserIsVisible`). The payload is an object with these fields:

| Field | Unit | Meaning |
|-------|------|---------|
| `windSpeed` | m/s | Instantaneous $U(t)$, including gusts and Storm Follow, so a single reading can pass 30 m/s (the cap applies to the mean wind) |
| `windGust` | — | $G(t)$, unit-variance turbulence |
| `gustFactor` | — | $1 + I\,G(t)$, at least 0 |
| `rainRate` | mm/h | Wind-coupled $R(t)$, including the rain–wind coupling and Storm Follow, so a single reading can pass 150 mm/h (the cap applies to the mean rate) |
| `lambda` | 1/mm | Marshall-Palmer slope $\Lambda$ |
| `grainRate` | 1/s | Drop arrival rate |
| `meanDropMM` | mm | Mean landing diameter ($0.1 + 1.25/\Lambda$) |
| `impactSpeed` | m/s | Mean impact speed $\lvert\mathbf v\rvert$ |
| `activeVoices` | count | Sounding voices (0 to 64) |
| `strikeCount` | count | Total note-ons so far; a change means a new strike |
| `lastStrikeDistance` | m | $x$ of the latest strike |
| `lastStrikeKey` | MIDI note | Key of the latest strike |
| `lastStrikeVelocity` | 1 – 127 | Velocity of the latest strike |
| `keyLevels` | array[88] | Smoothed level per key (index 0 = A0, MIDI 21), about 0 to 1, not clamped |

- **Window:** the editor opens at 1120 × 740 and can be resized from 900 × 600 to 2000 × 1400. The background behind the web view is `#0b1016`.

---

## Repository layout

```text
Petrichor/
├── CMakeLists.txt            engine library, tests, renderer, JUCE plug-in, frontend embedding
├── Source/
│   ├── DSP/                  JUCE-free C++17 engine (everything audible)
│   │   ├── Atmosphere.h        physical constants and every atmospheric formula
│   │   ├── DspCore.h           RNG, one-pole and TPT SVF filters, ramps, pan law, denormal guard
│   │   ├── KolmogorovNoise.*   time-warped −5/3 turbulence generator
│   │   ├── StormWind.h         storm-wide gusts U(t) = U (1 + I G)
│   │   ├── WindAir.h           audible wind: roar and Aeolian wire whistles
│   │   ├── PianoVoice.*        modal voice: hammer, lightning crack, wind and rain coupling
│   │   ├── PianoBody.*         Piano I's shared modes: the body bank (G), the strike and release pool (K, R), the damper's share
│   │   ├── PianoModel.*        Piano I's fitted model (strings, body, strike, release, pedal, crossfade), parsed from the blob
│   │   ├── Data/piano_model.bin  the model's parameters, no audio (embedded at build time)
│   │   ├── SympatheticResonance.h  free strings ringing along (I)
│   │   ├── RainTexture.*       wind-coupled Marshall-Palmer granular rain
│   │   └── PetrichorEngine.*   voices and stealing, control rate, mixing, telemetry
│   └── Plugin/               JUCE 8 wrapper
│       ├── Parameters.h        parameter table (single source of truth)
│       ├── PluginProcessor.*   MIDI, block splitting, state, telemetry snapshot
│       └── PluginEditor.*      web view host, relays, native functions, telemetry event
├── frontend/                 React + Vite + Tailwind UI → dist/index.html (git-ignored)
│   └── src/juce.js, params.js  bridge to the JUCE web backend; mirror of Parameters.h
├── Tests/EngineTests.cpp     physics and behaviour tests
├── Tests/HostTests.cpp       host tests: block sizes, parameter jumps
├── Tests/PluginTests.cpp     plug-in tests (processor and editor; PETRICHOR_PLUGIN_TESTS); fixtures in Tests/fixtures/
├── Tools/
│   ├── RenderDemo.cpp        PetrichorRender: demo renders, notes and events, loudness calibration
│   ├── WavWriter.h           24-bit stereo WAV writer
│   ├── BinToCpp.cpp          build-time helper: embeds the data blob as C++
│   ├── check_docs.py         the documentation checks (stale terms, params.js = Parameters.h, credit)
│   ├── host/                 check_h2.sh (plug-in host checks, PASS / FAIL per item), run_pluginval.sh
│   ├── web/                  the Wasm build, its AudioWorklet shell and its node checks
│   ├── abtest/               the blind A/B page (recordings against renders)
│   └── hybrid/               Piano I's checks against the recordings (gate, D1, V1, R1–R3, calibration, audit)
│       └── resynth/          the analysis that fits the recordings into the model blob (blob.py is the format)
├── docs/manual-checklist.md  what a person checks before a release
├── plans/, research/, task_state.md   design plans, research notes and the build log (history, not reference)
```

Build directories (`build/`, `build-*/`) and `node_modules/` are git-ignored.

---

## Known limits

Measured, not guessed (the sources are the checks in "Piano I" above):

- **D1 decay:** 1845 of 1895 cells pass. The largest known miss is F♯7's soft layers, which decay about 4 dB too slowly early on: layer 2 at 0.5 s reads +1.96 dB. Before the per-layer level calibration that layer started about 2.5 dB too quiet and read +1.30 dB at 0.5 s, so the level was hiding a decay-shape error.
- **Piano II loudness (L3, the morph):** the loudness of $c$ = 0.25 / 0.5 / 0.75 leaves the straight line between I and II by up to 5.7 phon at single keys (worst: A5 at V = 80, c = 0.5; rms 1.72 phon over 93 points, 26 beyond 1.5 phon, mostly from A5 up and at D♯7; the two ends are unaffected). Cause: between I and II a partial's two amplitudes add as complex numbers, so a single key cancels or reinforces by their relative phase. It predates the loudness work (A5 at V = 80, c = 0.5, RMS of the first second: −12.5 dB against the line on the previous build, −13.5 dB now), and the one mid-morph lift $\mu$ = 0.144 only centres the median (+0.10 phon). A phase-aligned morph is a separate job; L3 guards the median (±0.5), the worst (8 phon) and the rms (2.5 phon). Also: II is 5.4 phon under I in played passages by ISO 532-1 (headroom-limited, see the Level bullet), and its late loudness (1 to 2 s) differs from I's by a median of about −3 phon (a tine sustains, a grand's treble does not).
- **Mono width:** the velocity-continuity test runs at the default stereo width (0.7, the recorded width, which is the sound a player hears). At width 0 (mono) four band steps miss by 0.03 to 0.23 dB: C4 at 397 Hz, C7 at 50 Hz and G♯7 at 31 and 39 Hz.
- **Late window:** the gate's late-decay distance (5.89 dB) is dominated by the recordings' own room noise; the decay is judged by D1 against each take's room floor instead.
- **Same strike, same sound:** like the sampler it is fitted to, a given key and velocity sounds the same on every strike (the hammer's 0 to 1 ms jitter aside). Keys between the 30 sampled ones are the nearest sampled key transposed by up to a semitone, as the sampler's zones are.
- **Web build:** the WebAssembly engine's speed and nulls are measured in node's V8 only (16 voices about 8× real time, 64 voices about 2×), not in Chrome, Firefox or Safari.
- **Repeated notes under fused wind:** K1 (the level within 1 dB) is a single-strike guarantee. A key struck again while it still rings interferes with its own ring, so single 300 ms frames of a repeated-note passage move by 1.6 to 8.5 dB (rms 0.9 to 3.8) under the fused wind at Storm Follow 0 and 0.5 (keys 36, 48, 60, 72 and 84; an 8/s tremolo and 2/s repeats, against the calm render), and a calm piano retuned by 2 or 4 cents with no storm at all moves them just as much (0.9 to 11.8 dB, rms 0.4 to 4.2). It is the phase at which the new strike meets the ring, not a level change by the storm: the whole passage's level stays within +0.9 / −0.5 dB (one case +2.5 dB: the C4 tremolo at follow 0.5), and the retuned calm piano's within ±1.1 dB. The test holds the passage's energy to 4 dB (`testStormFollow`, "repeated notes do not swell").
- **Many steals at once:** 16 notes stealing voices in one host block, with 64 voices sounding, are spread over the 4 ms steal fade. At V80 and V100 the slowest block stays within 3 × the median at blocks of 32; at V40 it reaches about 3.0 ×. With the default crack (0.3), between V15 and V47 the busiest tick's set-up work reaches 1165 units against the 800 budget, while 8 stealing notes stay within it; with crack 1, 16 stealing notes reach up to 1565 units and 8 up to 830 (4 stay within it). See "Set-up across control ticks" under "Control rate and host blocks".
- **CC120 and a note-on:** a note-on during the 3 ms All Sound Off fade ends the fade at once (`allSoundOff()`), so the half-faded piano stops with a step rather than finishing its raised cosine. The new note itself starts clean.
- **Not run here:** the build container is Linux x86-64. AU and `auval`, the Windows build, arm64, real DAWs, HiDPI, real-time scheduling under load and the blind listening test are not verified; [docs/manual-checklist.md](docs/manual-checklist.md) lists what to check and how.

---

## Credits

Piano I is derived from the **Salamander Grand Piano V3** by **Alexander Holm** (Yamaha C5; retuned SFZ by Markus Fiedler, reconstructed by kinwie), licensed under the [Creative Commons Attribution 3.0 Unported licence](https://creativecommons.org/licenses/by/3.0/). `Source/DSP/Data/piano_model.bin` is an adaptation of it: the recordings are not included, and neither is any audio derived from them, only the parameters (poles and complex amplitudes) of a modal model fitted to them (see `Tools/hybrid/resynth/`). The blob's META section carries the credit.
