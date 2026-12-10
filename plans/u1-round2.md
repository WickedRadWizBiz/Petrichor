# u1 lightning, round 2 (checklist)

Scope: frontend only. Builder: Sonnet 5.5 medium (same as round 1). No engine or Parameters.h changes.
Baseline (checked 2026-12-10): the random scheduler and distant bolts already exist (scene.js:183-252). No per-key strike() remains. Keep drawHorizonGlows (scene.js:521) as the one faint glow; it is drawn over the ridge, not behind it.

Ordered steps
1. Keyboard.jsx:85 delete `const delay = d / SPEED_OF_SOUND;`. Keyboard.jsx:86 drop the ` · thunder after ... s` part; keep `${noteName} · V · strike ${formatDistance(d)}`.
2. Keyboard.jsx:6 remove the `SPEED_OF_SOUND,` import.
3. frontend/src/params.js:221 remove `export const SPEED_OF_SOUND = 343;` (only other hit; grep first).
4. scene.js:6 import only `clamp`; LOWEST_KEY/HIGHEST_KEY are unused in this file.
5. scene.js:21 comment "rain, lightning and rings" becomes "rain, splashes and lightning".
6. scene.js:150 and 173 comments: puddles are baked once at 6% alpha (scene.js:174-177); no lightning glint.
7. scene.js:200 remove the `topY` field from the pushed bolt object (topY stays a local for makeBolt at 199).
8. scene.js:247 change `1 + 1.5 * windy` to `1 + 0.2 * windy`: bolts stay 5-20 s apart at any wind (6 s floor / 1.2). Update the comment at 243 to match.
9. scene.js:484 `* 1` removed.
10. scene.js:492-493 remove unused `const { W, H } = this;` and `const hy = this.horizonY;` in drawGround (splash rings are rain, keep them).
11. scene.js:520 comment "behind the ridge" becomes "over the distant ridge".
12. StormVisualiser.jsx:12-13 delete `rumbleDecay` and `rumbleMix` from readParams.
13. StormVisualiser.jsx:178 delete `let strikeN = 0;`; 194 delete `maxDistance`; 196 `setStrike({ ...info, n: ++strikeN })` becomes `setStrike(info)`.
14. StormVisualiser.jsx:272 aria-label becomes "Storm visualiser: rain, gusts and occasional distant lightning."
15. Leave alone: Keyboard.jsx:138 and index.css:180 (struck-key highlight, not lightning).

Checks
- `cd /home/user/Petrichor/frontend && npm run build` (run `npm ci --include=dev` first if node_modules is missing). Must succeed and rebuild dist/index.html.
- `grep -rn -E "SPEED_OF_SOUND|thunder after|rumbleDecay|rumbleMix|strikeN|maxDistance|topY|behind the ridge|glint|wavefront|audio engine" /home/user/Petrichor/frontend/src` must return nothing. Also grep README.md for "thunder after"; if it quotes the readout, update it.
- Playwright (Chromium) at 1120x740, file:///home/user/Petrichor/frontend/dist/index.html, mock backend. No hooks, no rng overrides.
  a. Screenshot at load, and after a mouse click on a key: readout text has "strike", no "thunder".
  b. Screenshots every 1 s for 40 s; save a frame with a real random bolt as /tmp/claude-0/s/240610958331/scratchpad/u1/2-bolt.png, replacing the forced straight-line shot.
  c. Same run with prefers-reduced-motion: reduce: no bolt frames.
  d. Read each saved PNG: bolt is small, near the horizon, reaches the ground line; the horizon glow does not wash the sky.
- Report back: build result, grep result, the chosen frame path, and any step skipped with reason.
