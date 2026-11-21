<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Reduce hiss & static (owner request, Phase 5 work on `phase5a-shell`)

Owner request: "an option I can select when listening to a frequency that offers advanced controls to help reduce hiss
or static." This page records what was built, the rulings made while building it, the measured numbers, and what only an
ear can judge ([HW]).

## What the listener sees

- **Simple:** one choice in the Radio section, straight under the radio's own settings, labelled **Reduce hiss & static**:
  Off, Light, Medium, Strong, Custom. Off by default. Under it, the chosen option's one-line explanation (the existing
  enum-option help line). It is a combo box (five options are too many for the segmented control, which stops at three).
- **Advanced:** once a level other than Off is chosen, the group shows the detail controls: **Hiss reducer** (slider, %),
  **Static and crackle remover** (slider, %), **Treble cut** (switch) and **Treble cut pitch** (slider, Hz), **Remove
  whistles and steady tones** (switch; AM and the voice sideband modes only), and three live readouts: **Hiss turned down
  by** (dB), **Clicks removed** (per second), **Whistle removed at** (Hz). Each control has the four-part plain-language
  help text and a value hint ("light: keeps voices natural"). Controls that do not apply to the mode are hidden by the
  engine's `visibleWhen`, as every other mode-dependent control is.
- The Simple/Advanced toggle plays the part of the "Advanced noise controls" expander: the shell has no per-group
  expander, and the detail rows are already tier-gated (ruling N1).
- Modes: WFM, NFM, AM, DSB, USB, LSB. **Not CW and not RAW** (ruling N2): there a steady tone, or the raw signal, is the
  wanted thing and a noise learner would eat it.

## How it works (engine)

`engine/zeesdr/audio_nr/noise_reduction.h`, header only, no engine types, unit-tested on its own
(`engine/tests/test_noise_reduction.cpp`). Interleaved stereo float in, same out. Four stages, each switched by one control:

1. **Static blanker:** a run of at most 16 samples more than k times the recent average level (k from 12 at 1 % down to 5
   at 100 %; once inside a burst the bar halves) is replaced by a straight line between its neighbours. 23 samples of delay.
2. **Hiss reducer:** 1024-point STFT, sqrt-Hann windows, 75 % overlap. Per bin: a smoothed power feeds a minimum
   tracker (falls at once, rises at 0.8 to 2 dB a second), learned in the first quarter second and re-learned when the
   whole floor jumps up for 0.3 s; the gain is a decision-directed Wiener gain (Ephraim and Malah) with over-subtraction 1 to 2
   and a floor of 4 to 21 dB, smoothed over three bins and over time (opens fast, closes slower). One mask for both channels
   keeps the stereo image. Exact silence (a closed squelch) freezes the learning and passes the silence on.
   **This is the squelch hookup:** it is automatic, no setting (ruling N3).
3. **Auto-notch:** the same transform; a bin that stays more than 12 dB above the bins around it (and matters against the
   whole spectrum) for a third of a second is turned down, with its two neighbours each side. 1024 samples of delay with 2.
4. **Treble cut:** 4th-order Butterworth low-pass, 1 to 16 kHz.

Levels are macros over the advanced controls and depend on the mode family (`profile()`): Light, Medium, Strong write
their values into the controls and show them. Editing a control while a level is chosen switches the choice to Custom. Off
keeps the values (for the way back to Custom) but bypasses everything: **the audio-chain block is not in the chain while
Off, so Off is bit for bit the old sound and costs nothing** (also tested at library level with `enabled == false`).

Latency: 23 samples with the blanker, 1024 samples (21 ms at 48 kHz) with the hiss reducer or notch, the sum with both;
the library reports it (`latencySamples()`) and a test measures it against the real delay.

In the radio module the block sits last in the audio chain (after the de-emphasis). Settings (`noiseReduction`,
`hissReduction`, `staticBlanker`, `trebleCutEnabled`, `trebleCutHz`, `autoNotch`) are kept per mode in the radio config,
exactly like squelch and de-emphasis; a mode change starts the learning afresh.

## Presets

`zeesdr-preset/1` gets an optional `noiseReduction`: `off`, `light`, `medium` or `strong` (not `custom`; refused in an
`infoOnly` preset). `PresetApplier` sets it after the mode shows its own settings; a preset that names none puts it back to
Off (ruling N4, "applying a preset resets leftovers"), and the *old* mode is put back to Off first so nothing is left waiting
there. Shipped: airband Light, marine VHF Light, ham 2 m and 70 cm Light, PMR446 and FRS Light, shortwave broadcast Medium,
HF ham SSB Medium, FM broadcast Off (written out), the data presets none (so Off).

## Rulings

- **N1:** the Simple/Advanced toggle is the expander; no new group expander control.
- **N2:** not offered in CW or RAW.
- **N3:** squelch hookup is automatic: learning pauses on exact silence. A closed power squelch zeroes the IF, so the audio is
  exact silence, and the learned floor is kept for when it opens.
- **N4:** presets carry a default level; absent means Off.
- **N5:** Custom is a user choice and the state after editing a control; it is not a preset value. Picking Custom directly never starts from zeros: if every advanced control is at zero it starts from the Medium settings for the mode (otherwise it keeps the current values, e.g. the level you were on); all advanced controls show at once and every slider change applies live. Hint under the choice: "Move the sliders below to taste; it starts from the Medium settings".
- **N6:** the three sliders are Float settings (the shell draws a slider for a Float with a range; an Int would be a number box).
- **N7:** the descriptor text (labels, help, option names) lives in the engine like every other radio setting; the shell
  adds only value hints in the help pack. The engine's own sentences are 5b's job (the known "engine and descriptor sentences" limit).
- **N8:** a setting edited while the level is Off is accepted and kept (used by Custom later); it never switches the level.

## Numbers (Debug engine tests unless noted)

Speech-like test voice (140 Hz with vibrato, syllables with real pauses) plus white noise at about 6 dB per-sample SNR:

| Hiss reducer | SNR gain |
|---|---|
| 20 % (Light-like) | 3.9 dB |
| 50 % (Medium-like) | 6.3 dB |
| 80 % | 8.3 dB |

Other measurements: clean speech at 100 % keeps 99.4 % of its energy (-0.6 dB) with -19 dB error; a steady tone that starts
2 s after the noise keeps its level (0.0 dB); noise only at 50 % is 7 dB quieter; after 2 s of silence the reduction is back
at once; clicks (1 to 3 samples, 1.4 full scale) are removed to -41 dB residual with no change to click-free speech; a
1.5 kHz whistle falls 24 dB and the voice error stays -22 dB; plain voice through the notch changes by -137 dB (nothing);
hard-left stereo keeps a silent right channel; NaN, infinity and 1e30 never reach the output; no allocation in `process()`
(a counting `operator new`); no denormals after a long silence. Radio-level test (NFM bursts over noise, 60 % hiss
reducer plus 50 % blanker): hiss band 5.8 dB quieter, the 1 kHz tone unchanged.

CPU (an optimised /O2 build, 20 s of 48 kHz stereo, one core of this PC; the Debug build is about 20 times slower, 7.8 %):

| Stages | Share of one core |
|---|---|
| Static blanker only | 0.03 % |
| Treble cut only | 0.02 % |
| Hiss reducer only | 0.37 % |
| Auto-notch only | 0.30 % |
| Strong, WFM profile | 0.38 % |
| Strong, SSB profile | 0.41 % |
| Everything on | 0.41 % |

That is about 245 times faster than real time: the reducer adds nothing the radio will notice. Off adds no block at all.

## Known limits

- The hiss reducer learns whatever is steady at the start: a tone already playing when the radio starts is treated as
  noise until it stops once. Voices, music and normal stations are not affected.
- A held note longer than about 15 s can be thinned (the floor creeps up 1 to 2 dB a second towards it).
- The auto-notch can mistake a very long held note for a whistle.
- At Strong the voice can sound thin or watery; that is the nature of spectral gating.
- 21 ms of delay with the hiss reducer: not for two-way use, irrelevant for listening.

## Owner [HW] checks: what to listen for

Use a weak NFM or AM station, an FM broadcast station, and a shortwave or SSB signal if the antenna allows.
1. **Off is untouched:** switch Reduce hiss & static Off and On repeatedly on a clear station; Off must sound exactly like
   before and there must be no click when switching.
2. **Light on a noisy NFM or airband voice:** the hiss between words should drop and the words stay natural. If the voice
   sounds underwater or robotic at Light, tell me: the over-subtraction needs backing off.
3. **Medium and Strong:** more hiss gone; note where voices start to sound thin or "swirly" (musical noise).
4. **Gaps between words:** the noise should fall smoothly in a pause, with no fluttering "chirps".
5. **FM broadcast:** Light should keep music bright; listen for cymbals and the "s" sounds going dull, and for stereo
   widening or narrowing (it should not).
6. **Static and crackle remover:** near a switching power supply, a car or a thunderstorm, ticking should drop without
   clipped speech.
7. **Whistle remover (AM and SSB):** a steady whistle between two AM stations should fade in about half a second without
   hurting the voice; a sustained note in speech should not be eaten.
8. **Treble cut:** the slider should dull the hiss smoothly from 16 kHz down to 1 kHz.
9. **Presets:** pick Airband (Light), Shortwave (Medium), FM broadcast (Off) in turn; the choice shown under Reduce hiss &
   static follows; picking Pagers sets it back to Off.
10. **Squelch:** with the squelch on, the first word after it opens should not be muffled or swallowed.
11. **Narrator:** the choice reads "Reduce hiss & static", the chosen level, and its explanation; the detail rows are reachable
    by Tab in Advanced; at 200 % text size and in a high-contrast theme the group still reads and fits.
12. **CPU:** with it on Strong, the task manager should show no noticeable extra load on the app.
