"""Prototype: high-resolution modal fit of Salamander notes (shared poles across layers/channels)."""
import sys, os, math, numpy as np, soundfile as sf
from scipy import signal
sys.path.insert(0, sys.argv[1])
from analyse_salamander import estimate_partials, note_key, LAYER_RANGES

SRC = sys.argv[2]
FS = 48000

def load(note, layer, seconds):
    x, fs = sf.read(f"{SRC}/{note}v{layer}.flac", dtype="float64", always_2d=True)
    sos = signal.butter(2, 16.0, "highpass", fs=fs, output="sos")
    x = signal.sosfiltfilt(sos, x, axis=0)
    a = np.abs(x).max(axis=1)
    onset = int(np.argmax(a > 0.01 * a.max()))
    x = x[max(0, onset - int(0.003 * fs)):]
    return x[: int(seconds * fs)]

def demod_tracks(x, freqs, bw):
    """Frequency-domain band extraction + decimation: complex envelope c(t) with x ~ 2 Re(c e^{i w t})."""
    N = len(x)
    X = np.fft.fft(x, axis=0)
    df = FS / N
    M = int(2 ** math.ceil(math.log2(max(16, 4 * bw * N / FS))))   # decimated length
    rate = M * FS / N
    out = []
    half = int(bw / df)
    taper = 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, half // 2 + 1))
    for f in freqs:
        c = int(round(f / df))
        lo, hi = c - half, c + half
        spec = np.zeros((M, x.shape[1]), complex)
        idx = np.arange(lo, hi + 1)
        w = np.ones(len(idx))
        k = len(taper)
        w[:k] = taper[::-1]; w[-k:] = taper
        seg = X[idx % N] * w[:, None]
        shift = (idx - c)
        spec[shift % M] = seg
        ct = np.fft.ifft(spec, axis=0) * (M / N)
        # remove the residual carrier offset (c*df vs f)
        t = np.arange(M) / rate
        ct *= np.exp(-1j * 2 * np.pi * (f - c * df) * t)[:, None]
        out.append(ct)
    return np.array(out), rate   # (partials, M, channels)

def esprit(tracks, K, L=None):
    """Shared poles of several complex tracks (list of 1-D arrays, same rate)."""
    blocks = []
    Lw = L or max(4, min(len(c) for c in tracks) // 3)
    for c in tracks:
        H = np.lib.stride_tricks.sliding_window_view(c, Lw).T  # Lw x (n-Lw+1)
        blocks.append(H)
    Y = np.hstack(blocks)
    U, s, _ = np.linalg.svd(Y, full_matrices=False)
    Us = U[:, :K]
    Phi = np.linalg.lstsq(Us[:-1], Us[1:], rcond=None)[0]
    poles = np.linalg.eigvals(Phi)
    return poles, s

def fit_amps(c, poles):
    n = np.arange(len(c))
    V = poles[None, :] ** n[:, None]
    A, *_ = np.linalg.lstsq(V, c, rcond=None)
    return A, V @ A

def analyse(note, layers, seconds):
    key = note_key(note)
    xs = {l: load(note, l, seconds) for l in layers}
    loud = xs[layers[-1]]
    f0, B, found = estimate_partials(0.5 * (loud[:, 0] + loud[:, 1]), 440 * 2 ** ((key - 69) / 12), key)
    freqs = []
    for n in range(1, 97):
        fp = found.get(n, n * f0 * math.sqrt(1 + B * n * n))
        if fp > 16000: break
        freqs.append(fp)
    bw = float(np.clip(0.4 * f0, 4.0, 50.0))
    tracks = {l: demod_tracks(xs[l], freqs, bw) for l in layers}
    rate = tracks[layers[0]][1]
    t_start = int(max(0.012, 2.0 / bw) * rate)  # skip the band-limited onset smear
    model = {}
    for n in range(len(freqs)):
        # noise floor per track: tail median
        segs = []
        for l in layers:
            c = tracks[l][0][n]
            mag = np.abs(c).max(axis=1)
            floor = np.median(mag[-max(8, len(mag)//8):]) + 1e-12
            ok = np.nonzero(mag > 4 * floor)[0]
            end = ok[-1] if len(ok) else t_start + 8
            if end - t_start < 12: continue
            for ch in range(2):
                segs.append((l, ch, c[t_start:end, ch]))
        if not segs:
            continue
        loud_segs = [s for (l, ch, s) in segs if l >= layers[len(layers)//2]] or [s for (_,_,s) in segs]
        best = None
        for K in (1, 2, 3, 4):
            try:
                poles, sv = esprit(loud_segs, K)
            except np.linalg.LinAlgError:
                continue
            poles = np.where(np.abs(poles) > 1.0, poles / np.abs(poles) * 0.99999, poles)
            err = 0.0; tot = 0.0
            for (l, ch, s) in segs:
                A, rec = fit_amps(s, poles)
                err += np.sum(np.abs(s - rec) ** 2); tot += np.sum(np.abs(s) ** 2)
            rel = err / tot
            if best is None or rel < best[1] * 0.7:   # a component must cut the error by 30 %
                best = (poles, rel, K)
        poles, rel, K = best
        amps = {}
        for (l, ch, s) in segs:
            A, _ = fit_amps(s, poles)
            amps[(l, ch)] = A * poles ** (-t_start)   # back to the onset
        model[n] = dict(f=freqs[n], poles=poles, amps=amps, rel=rel, K=K)
    return xs, model, rate, freqs, f0

def synth(model, rate, n_samples, layer, ch):
    t = np.arange(n_samples) / FS
    y = np.zeros(n_samples)
    for n, m in model.items():
        A = m["amps"].get((layer, ch))
        if A is None: continue
        for a, p in zip(A, m["poles"]):
            lam = np.log(p) * rate       # continuous-time exponent (-sigma + i 2 pi df)
            sigma = -lam.real
            if sigma < 0: sigma = 0.0
            w = 2 * np.pi * m["f"] + lam.imag
            y += 2 * np.real(a * np.exp((-sigma + 1j * w) * t))
    return y

def third_oct_distance(a, b, t0, t1):
    f, tt, Za = signal.stft(a, FS, nperseg=2048, noverlap=1024); _, _, Zb = signal.stft(b, FS, nperseg=2048, noverlap=1024)
    sel = (tt >= t0) & (tt < t1)
    edges = 31.25 * 2 ** (np.arange(0, 28) / 3)
    Pa = np.array([np.sum(np.abs(Za[(f >= edges[i]) & (f < edges[i+1])][:, sel]) ** 2, axis=0) for i in range(27)])
    Pb = np.array([np.sum(np.abs(Zb[(f >= edges[i]) & (f < edges[i+1])][:, sel]) ** 2, axis=0) for i in range(27)])
    A = 10 * np.log10(Pa + 1e-14); B_ = 10 * np.log10(Pb + 1e-14)
    mask = A > A.max(axis=0, keepdims=True) - 50
    return np.mean(np.abs(A - B_)[mask])

if __name__ == "__main__":
    for note, secs in [("C4", 6.0), ("A0", 8.0), ("C2", 8.0), ("A4", 5.0), ("C6", 3.0), ("C8", 2.0)]:
        layers = [4, 8, 12, 16]
        xs, model, rate, freqs, f0 = analyse(note, layers, secs)
        Ks = [m["K"] for m in model.values()]
        print(f"== {note}: {len(model)} partials, components per partial: " + " ".join(str(Ks.count(k)) + "x" + str(k) for k in (1, 2, 3, 4)) +
              f", median track error {10*np.log10(np.median([m['rel'] for m in model.values()])):.1f} dB")
        for l in (8, 16):
            x = xs[l]; y = np.stack([synth(model, rate, len(x), l, ch) for ch in (0, 1)], axis=1)
            res = x - y
            def db(a): return 10 * np.log10(np.sum(a ** 2) + 1e-20)
            seg = lambda a, t0, t1: a[int(t0 * FS): int(t1 * FS)]
            print(f"   v{l}: residual re signal: 0-50ms {db(seg(res,0,0.05))-db(seg(x,0,0.05)):6.1f} dB | 50-300ms {db(seg(res,0.05,0.3))-db(seg(x,0.05,0.3)):6.1f} dB | "
                  f"0.3-2s {db(seg(res,0.3,2))-db(seg(x,0.3,2)):6.1f} dB | 2s-end {db(seg(res,2,secs))-db(seg(x,2,secs)):6.1f} dB ; "
                  f"1/3-oct dist (partials only) attack {third_oct_distance(x[:,0], y[:,0], 0, 0.25):4.1f} / sustain {third_oct_distance(x[:,0], y[:,0], 0.25, secs - 0.2):4.1f} dB")
            np.save(f"{os.path.dirname(os.path.abspath(__file__))}/{note}v{l}_res.npy", res[: int(1.0 * FS)])
