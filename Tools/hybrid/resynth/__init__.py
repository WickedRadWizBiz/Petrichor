"""
Piano I resynthesis analysis (plans/piano-i-resynthesis.md, section 2): fits every sound of the Salamander Grand
Piano V3 recordings as exponentially damped sinusoids (poles + complex amplitudes per layer and channel).

Modules:
    io       loading, the 16 Hz zero-phase high-pass, the gate's onset rule, per-key segments
    esprit   ESPRIT / ESTER on stacked complex tracks (poles shared across layers and channels)
    strings  class S: partial frequencies, band extraction, two-segment pole fit, weighted amplitudes,
             variable-projection refinement, pruning
    model    the in-memory model (all classes), save/load under build-analysis/, velocity interpolation,
             transposition and the numpy reference synthesis

Usage: see Tools/hybrid/build_model.py (analysis) and Tools/hybrid/render_model.py (renderer).
Needs numpy, scipy and soundfile.
"""
