# u1 lightning: ambient and distant

Approach: in frontend/src/storm/scene.js replace per-key strike() with a seeded random scheduler (one bolt every ~6-20 s,
faster in strong wind via telemetry windSpeed). Bolts are small, dim, start at the cloud base near the horizon and end on
the ground line, with a small local glow where they land. Remove sky flash, flash-lit mist/rain/puddles, wet-ground
reflection, rumble glow, wavefront rings. Reduced motion: no bolts.
In StormVisualiser.jsx: drop strike->scene call, turn StrikeCard into a quiet "Last note" readout (note, velocity,
distance; no bolt icon, no thunder time), remove the wavefront legend line.
Check: npm run build; Playwright screenshots at 1120x740 (load, ~20 s/forced bolt via temporary debug hook, after key press).
