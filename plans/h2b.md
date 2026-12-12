# H2b: the plug-in in a host (stage H2 items 4, 5, 6, plus the director's findings A and B on H2a)

Builder plan, round 1. Scope: plans/host-robustness.md H2 items 4 (automation), 5 (editor lifecycle), 6 (pluginval), and
the two findings from the review of H2a. The engine (`Source/DSP/`), the parameter ids, the model blobs and
`Tools/hybrid/` are untouched. Each item is a section of `Tests/PluginTests.cpp` and an item line in
`Tools/host/check_h2.sh`. Order of work: A (the counter, measured on the unchanged processor first), B (the UI note
FIFO), then 4, 5, 6.

## A. The allocation counter (finding A)
- glibc only (`__GLIBC__`, not under ASan): the test binary defines `malloc`, `calloc`, `realloc`, `reallocarray`,
  `memalign`, `aligned_alloc`, `posix_memalign`, `valloc`, `pvalloc` and forwards to `__libc_malloc`, `__libc_calloc`,
  `__libc_realloc`, `__libc_memalign` (all exported by glibc 2.39 at GLIBC_2.2.5). The executable's definitions
  interpose for every caller (JUCE inside the binary, libstdc++, GTK). `free` stays glibc's (same allocator).
- `operator new` in every form (plain, array, aligned, nothrow, aligned nothrow) counts once and calls the
  `__libc_*` functions directly, so a `new` is not counted twice through `malloc`.
- Counting is per thread: a `thread_local` armed flag and a `thread_local` count (constant-initialised, so the main
  executable's local-exec TLS needs no allocation). `AllocationScope` arms the calling thread only and reads its own
  count, so two armed threads cannot reset each other's counts.
- Self-check (section `hygiene`, run first, and also before every other section that counts): inside an
  `AllocationScope` a `std::vector` growth, a `juce::MidiBuffer::addEvent` that grows the buffer (HeapBlock realloc)
  and a plain `malloc` must each count > 0, and the same scope on another thread must not see them. Without it the
  zero-allocation checks prove nothing.
- Every existing zero-allocation check is re-run with it (hygiene: 0 samples, 8192 after 512, 40 blocks, mono,
  1000 resets; midi: 1000 events). New: a block with host MIDI in a buffer the host sized for its own events plus
  pending UI notes. Measured on the unchanged processor first (H2a's `keyboardState.processNextMidiBuffer` injects the
  UI notes into the host's buffer); the numbers go below.

## B. On-screen keyboard notes without the audio thread waiting or allocating (finding B)
- `UiNoteQueue` in the processor: a `juce::AbstractFifo` over a fixed `std::array<UiNote, 1024>` (key, velocity
  0 = note-off, a millisecond stamp). Producers: the editor's `uiNoteOn` / `uiNoteOff` (message thread; a producer-only
  `CriticalSection` serialises producers, the audio thread never takes it). Consumer: `processBlock`.
- Overflow can never drop a note-off: a note-on is accepted only while more than 128 slots are free; a note-off needs
  one. The editor sends a note-off only for a key it holds, and marks a key held only when its note-on was accepted,
  so at most 128 note-offs are ever owed and they always fit (free >= keys held holds by induction).
- `processBlock` drains the queue at sample 0, after the host's events at sample 0 (exactly where
  `MidiKeyboardState::processNextMidiBuffer` put a single UI event: `MidiBuffer::addEvent` inserts after events at the
  same time). Each UI note becomes `juce::MidiMessage::noteOn (1, key, velocity)` / `noteOff (1, key)` (inline storage,
  no allocation) through the same `handleMidi` as host MIDI: channel-1 semantics kept. The host's `MidiBuffer` is
  never written. No lock, no allocation on the audio thread.
- As `MidiKeyboardState` did (it dropped events older than 500 ms), a UI note-on that waited more than 500 ms (the
  host was not processing) is dropped at the drain; note-offs are always applied (harmless on a silent key), so a
  stalled host gives no burst of stale notes on resume and no stuck note.
- `prepareToPlay` (never concurrent with `processBlock`) drains and discards the queue as its consumer (H2a reset the
  keyboard state there); the producer side is untouched, so a concurrent push is safe.
- `keyboardState` is removed (nothing else read it). IPC contract unchanged: the native functions `noteOn` / `noteOff`,
  channel 1, the editor releasing held keys in its destructor. AGENTS.md section 4 and README updated.
- Tests changed where UI notes now enter at a different point: the H2a midi checks that called
  `keyboardState.noteOn/noteOff` call the processor's `uiNoteOn/uiNoteOff`; their expectation (a UI note equals a host
  note at sample 0) is kept. Several UI notes in one block now all land at sample 0 in their order (MidiKeyboardState
  spread them over the block by their arrival times in ms). New checks: UI and host notes at sample 0 in that order,
  several UI notes in one block, the 128-slot reserve (fill the queue with note-ons, every held key's note-off still
  fits), stale note-ons dropped and note-offs kept, prepare discards, a producer thread against the audio thread
  (finite, every note-off applied, 0 allocations), and a block with host MIDI plus pending UI notes: 0 allocations.

## 4. Automation smoothness (section `automation`)
- The click metric of H1 (`clickFrames`, `maxStep`, `judgeClicks`, the hard-splice negative control) moves verbatim
  from Tests/HostTests.cpp into a header, Tests/ClickMetric.h, used by HostTests.cpp and PluginTests.cpp
  (`PetrichorTests host` must print the same numbers as before).
- Host-like loop, no editor: for each of the 27 parameters, blocks 32 and 4096, min -> max and max -> min: a real
  audio thread runs `processBlock` over the H1 context (held Piano I chord, pedal, weather at defaults, 1.5 s at
  48 kHz) while the message thread (the test's main thread, pumping its dispatch loop) waits for ~0.97 s of audio and
  calls `setValueNotifyingHost`. The audio thread records the raw value before and after each block; the block that
  took the jump is confirmed by an offline render with the jump at that block (bit-identical; if the set fell inside a
  block, the next block is the other candidate). Pass: H1's criterion on both channels against the constant renders
  A and B (window [jump - 2 ms, jump + 100 ms], +-8 ms envelope, the weather-alone level), every real hard splice
  A | B flagged, and 0 allocations on the audio thread over the whole loop.
- Relays, under Xvfb with the editor open in a DocumentWindow (and an audio thread running at 512): wait for the page
  and `window.__JUCE__.backend`; for each parameter `evaluateJavascript` emits on `"__juce__slider" + id`
  sliderDragStarted, valueChanged (a mid value, then max), sliderDragEnded, as frontend/src/juce.js does, then a second
  gesture back to the default. Pass: the parameter follows (plain value within 1e-4 of the range), an
  AudioProcessorListener counts gesture begin = end = 2 per parameter with begin before the value change before end,
  and the plug-in -> UI direction: a host-side change arrives in the page as a `valueChanged` event.
- The editor in tests is created with JUCE's exec path for its WebKit helper (the Standalone format's): while the
  editor is constructed, `JUCEApplicationBase::createInstance` is set, so `fork` is followed by `execv` of the test
  binary with `--juce-gtkwebkitfork-child`, which `main()` hands to `juce_gtkWebkitMain`. Without it a console app
  forks a multithreaded process and runs GTK without exec (JUCE asserts there), which no shipped format does.

## 5. Editor lifecycle (section `lifecycle`; Debug build, `xvfb-run -a -s "-screen 0 2560x1600x24"`)
- 20 cycles: create the editor, show it in a DocumentWindow, `setBoundsConstrained` 1120 x 740, 900 x 600,
  2000 x 1400 (exact), 800 x 500 (-> 900 x 600) and 2100 x 1500 (-> 2000 x 1400), pump 1 s at each, check the page
  loaded, close (window and editor deleted), wait for the helper to exit.
- Pass: no "Leaked objects" line in the run's output (JUCE's leak detector, Debug); VmRSS after cycle 20 minus after
  cycle 2 <= 30 MB; no WebKitWebProcess left after closing (the test tags its environment, so helpers it started are
  found among all processes even after reparenting; `check_h2.sh` also runs `pgrep WebKitWebProcess` after the run);
  exit 0 (no crash). The Debug build lives in `build-debug` (tests target only).

## 6. pluginval
- `Tools/host/run_pluginval.sh` at strictness 10 (unchanged), now an item line in `check_h2.sh` (PASS on exit 0 and
  "SUCCESS" in the log) when `PETRICHOR_PLUGINVAL` is set, run at the end of the stage. Failures are fixed in the
  processor or editor; the strictness is never lowered.

## check_h2.sh
Items 0-3 as before; 4 automation, 5 lifecycle (Debug build, own screen, leak grep, pgrep), 6 pluginval. Builds and
runs under `taskset -c 0,1` with at most 2 jobs (core 3 is another builder's).

## Results (filled in after the build)

### Finding A: what the strengthened counter found before the fix
Run on the H2a processor (MidiKeyboardState merge) with the new counter (`out/h2b/before-*.log`):
- Self-check (hygiene, midi): vector growth 8, `MidiBuffer::addEvent` growth 9, `malloc` 1, another thread's
  allocations while this thread is armed 0. Every earlier zero-allocation check still passed (hygiene 44 checks,
  0 failures; midi: 1000 events in one block, 0).
- The new check, host MIDI plus 16 pending UI notes per block, 40 blocks: **180 allocations on the audio thread**
  (midi 92 checks, 1 failure). `MidiKeyboardState::processNextMidiBuffer` adds the keyboard's events to the host's
  `MidiBuffer`, whose storage (`Array<uint8>` → `HeapBlock`) grows with `std::malloc` / `std::realloc`: invisible to a
  counter of `operator new` alone, which is why H2a's checks could not see it. It also took the keyboard state's
  `CriticalSection`, which the message thread holds while the UI presses a key.

### Finding B: after the fix
- `UiNoteQueue` (PluginProcessor.h): `juce::AbstractFifo` of 1024 notes, one reader (the audio thread), writers
  serialised by a lock the reader never takes; 128 slots reserved for note-offs; note-ons older than 500 ms dropped
  when read (note-offs never); `prepareToPlay` discards. Read at sample 0, after the host's sample-0 events, as
  channel-1 notes through `handleMidi`. The host's `MidiBuffer` is no longer written.
- Same check after the fix: **0 allocations** (40 blocks with host MIDI and 16 pending UI notes each).
- midi section comparisons: the bit-identical host-MIDI comparisons are unchanged. The H2a keyboard block is
  replaced: one UI note equals a host note at sample 0 (bit-identical; as before), and several UI notes in one block
  now all land at sample 0 in queue order (MidiKeyboardState spread them over the block by their arrival in ms).
  The H2a test's `keyboardState.noteOff` on the b side (an artefact of the old path) is gone.
- Behaviour changes, stated in README / AGENTS.md §4:
  - a UI `noteOff` releases only keys the on-screen keyboard pressed (H2a: `MidiKeyboardState::noteOff` only fired
    for keys it saw as on, which included host notes on channel 1, so a UI note-off could release a host's note);
  - a block with no output channels now advances the engine and handles its MIDI and the UI's notes (H2a returned
    early, so a note-off in such a block was lost);
  - the IPC contract is unchanged: `noteOn` / `noteOff` native functions, channel 1, the editor releasing held keys
    on destruction.

### Item 4: automation (as built; it differs from the plan above in how the jump is placed)
- Host loop, two modes per parameter x block (32, 4096) x direction (108 cases, 216 threaded runs, no editor). The
  audio thread runs `processBlock` over the H1 context (held Piano I chord, pedal, weather at defaults) on buffers
  wrapping its own memory; the message thread (the test's main thread, pumping its loop) calls
  `setValueNotifyingHost`. The blocks: a first block of 1.0 s mod `block` samples (none at 32, 2944 at 4096), then
  whole blocks, 1.512 s in all, so that a block boundary falls at 1.0 s for both sizes.
  - Synchronous: the audio thread, having finished the block that ends at 1.0 s, waits for its next callback until
    the call is made (a host's audio thread between callbacks). Pass: the block at 1.0 s takes the value, the render
    equals the offline render with the jump there bit for bit, H1's criterion on both channels against the constant
    renders A and B, every real hard splice A | B flagged. Result: 108 jumps, 0 click, 0 mismatch; worst frame
    -3.6 dB under its line (rain_surface, block 32, max -> min), worst step 0.58 of its line (wind_pitch, block 32,
    min -> max), the same numbers as H1; negative control 18 real, 18 flagged (46 of 108 flagged in all).
  - Free-running: the call is made at 0.97 s, racing the audio thread (107 of 108 calls fell inside a
    `processBlock`). Pass: the render equals bit for bit the offline render with the jump at the start of the block
    that took the value (or the next, if the call fell inside a block): the value is read once per block, whole.
    Result: 108 of 108 equal; jumps between 0.970 and 1.085 s.
  - 0 allocations on the audio thread over all 216 runs.
- Why two modes (found while building):
  1. A first version judged the free-running jumps directly. With the jump wherever the threads put it, the rain's
     heavy tail made the judgement a lottery: in 1 run of 5 a raindrop near the listener after a rain_rate jump
     (block 32, max -> min, jump at 0.97867 s: a frame of 0.0186 at +22 ms against a line of 2 x 0.0067) exceeded
     the line. Reproduced offline: only that jump block fails (the 10 neighbouring ones pass at about -5 dB), and with
     the rain silent (rain_level 0) the same jump passes at -6.0 dB: a drop of that realisation, not a click. H1
     judges at a fixed time; the synchronous mode does the same, and the race keeps the checks that do not depend on
     chance (bit-identity, allocations).
  2. The weather floor follows H1 exactly: the weather-alone renders' largest frame and step over 0.66 s around the
     jump, [jump - 0.5 s, jump + 0.16 s). My first version used [0.5 s, end of render), 1.04 s; a rare large drop late
     in that span raised the step floor of rain_rate to 0.051 (0.0095 over H1's span), and two real splices went
     unflagged. H1's span gives a floor that can only be lower.
  3. The jump at exactly 1.0 s for block 4096 too. With the jump at the first boundary after 1.0 s (1.024 s), the
     wind_speed splice at block 4096, max -> min, was "real" (step 0.066 = 4.5 x the largest step within +-8 ms) but
     under the criterion's step line, 2 x the largest step of A or B within the 102 ms window (0.040: a gust of the
     maximum wind 20-100 ms later). That is a limit of H1's negative control away from the time H1 validated it at,
     not of the plug-in; it is recorded here, and the control and criterion are unchanged.
  4. JUCE's `AudioBuffer::setSize` reallocates when a block grows back to the buffer's constructed size (its channel
     list is rounded to 16 bytes there and to the pointer alignment in the constructor): 1 allocation per run at
     block 4096 in the test's own loop. The loop now wraps its memory per block, as hosts do.
- Relays (editor in a window under Xvfb, page ready in 0.2 s): the page emits `__juce__slider<id>` events as
  `frontend/src/juce.js` does (drag started, value mid, value max, drag ended; then a second gesture to the
  default). 27 / 27 parameters follow; 27 / 27 show the host `b v+ e` twice (AudioProcessorListener); 27 / 27
  host-side changes arrive in the page as `valueChanged`. An audio thread runs throughout: 0 allocations, finite.

### Item 5: lifecycle
- Debug (`build-debug`, `xvfb-run -a -s "-screen 0 2560x1600x24"`): 20 cycles; page loaded 20 / 20; sizes 100 / 100
  (800 x 500 -> 900 x 600, 2100 x 1500 -> 2000 x 1400 through the editor's constrainer); 1 WebKitWebProcess found
  while open in every cycle (the positive control of the leftover check), 0 left after closing; RSS 84.5 MB after
  cycle 2 and after cycle 20 (growth 0.0 MB, 0.1 MB in the final check_h2.sh run; Release 0.1 MB); 0 "Leaked objects" lines; 0 JUCE assertions; exit 0.
  The leak grep has a positive control: `PetrichorPluginTests leakcontrol` leaks one processor on purpose and the same
  Debug binary reports it (check_h2.sh item 5 requires both).
- Found on the way (test harness, not the plug-in):
  - JUCE 8.0.9 on an X server without a window manager: if JUCE opens the display before any GTK client has run,
    it looks up `_NET_WM_WINDOW_TYPE` as missing, and `XWindowSystem::removeWindowDecorations` later writes a window
    property with atom 0 (BadAtom, the process exits). The test had opened the display first (a display query); it
    now leaves that to the editor, which opens it after its WebKit helper started GTK, as a plug-in in a host does
    (its JUCE is its own). Worth an upstream JUCE report; no effect with a window manager.
  - Deleting an editor from `createEditorIfNeeded` needs `editorBeingDeleted` first, as every wrapper does
    (`juce_AudioProcessorEditor.cpp:54` asserted once per cycle); `makeEditor` now returns a pointer that does that,
    and the lifecycle checks the processor holds no editor after each close.
  - `pgrep WebKitWebProcess` can never match: `/proc/<pid>/comm` is 15 characters (`WebKitWebProces`; pgrep warns).
    check_h2.sh uses `pgrep -f`, comparing the processes before and after the run; the test finds its own helpers by
    an environment tag (`PETRICHOR_TEST_TAG`), which survives reparenting.
- The WebKit helper is started as the Standalone starts it (fork and exec of this binary with
  `--juce-gtkwebkitfork-child`, handled first thing in main): `createInstance` is set only while
  `createEditorIfNeeded` runs. A console app would otherwise fork a multithreaded process and run GTK without exec.

### Item 3 (midi): one test fixed after a Debug run
- The writer-thread check counted strikes 100 ms after the writer finished; the Debug reader, still striking the
  448 notes of the burst, had played 349. Now the test waits (up to 10 s) until every accepted note-on is played,
  after a burst half (fills the queue: 448 accepted) and a paced half. Release and Debug: 0 failures.

### Engine
- `PetrichorTests`: 3033 checks, 0 failures. `PetrichorTests host` after moving the click metric to
  `Tests/ClickMetric.h`: output identical to HEAD's binary except two CPU-timing lines (216 jumps, 0 click, worst
  frame -3.6 dB, 18 real splices, 18 flagged).

### Summary
- `Tools/host/check_h2.sh` (PETRICHOR_JUCE_DIR and PETRICHOR_PLUGINVAL set; builds and runs pinned to cores 0,1, at
  most 2 jobs): PASS for items 0-6. Item 0: 0 warnings in Source/ and Tests/ (Release; the Debug build and the
  engine build also 0).
- PetrichorPluginTests per section (checks, failures): state 41 / 0, hygiene 45 / 0, midi 119 / 0, automation
  524 / 0 (Release, and Debug with 0 assertions), lifecycle 8 / 0 (Debug and Release).
- PetrichorTests: 3033 / 0. pluginval 1.0.4, strictness 10: SUCCESS, exit 0 (25 test groups).
- `frontend/dist` is one `index.html`.

### Open / for the user
- JUCE 8.0.9 BadAtom on an X server without a window manager (above): upstream report suggested; the plug-in is not
  exposed in a host (its JUCE opens the display after its WebKit helper), and the test no longer triggers it.
- H1's negative control is defined at 1.0 s; at other jump times a real splice can sit under the criterion's
  window-wide step line (wind_speed, 1.024 s). The engine's H1 test is unchanged; tightening the control (for
  example a step line local to the jump) would be an H1 decision.
- The allocation counter's `malloc` family is counted on glibc only (Linux); elsewhere `operator new` in all its forms
  is counted, and the self-check's `malloc` and `MidiBuffer` cases are skipped (they would read 0).
- Once, in an early automation run, `xvfb-run` reported "problem while cleaning up temporary directory" (exit 5)
  after the tests had finished; not seen in any later run (more than 15). Noted in case it recurs.
