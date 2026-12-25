# SPOILER
**Reverse reverb + pre-chop for vocals - designed by Evric Hunter - VST3**

Two modules that announce a word before it lands:

- **REVERSE** captures a word, runs it through a *real* reverse reverb and gives you a wet-only WAV that builds up and
  ends exactly on the attack.
- **PRE-CHOP** finds where a word starts and repeats its first instants *before* the word: `P-P-P-P -> WORD`.
  Drag the chops out as a WAV, or let it play them live on the track. The original vocal does not move.

## Install in FL Studio (Windows x64)
1. Download the artifact **SPOILER-2.1.0-Windows-x64-VST3** from the *Actions* tab (latest green run) and unzip it.
2. Copy the folder **`SPOILER.vst3`** to `C:\Program Files\Common Files\VST3` (admin rights required).
3. FL Studio -> *Options -> Manage plugins -> Find installed plugins*.
4. Add **SPOILER** to a mixer insert slot (it appears under *Fx*).

**Updating from GHOST VERB** (the previous name): delete the old `GHOST VERB.vst3` folder first, then rescan. Both files carry the
same plugin identity, so they must not be installed together.

Projects made with version 1 open as they were: same plugin identity, same parameters, zero latency until PRE-CHOP is used.

## PRE-CHOP
**Drag & drop (no latency):** play the vocal once through the insert. The last word heard appears in the timeline; dial in
the pattern, press **PREVIEW**, then drag **DRAG CHOPS TO YOUR TRACK** into the playlist and place the **end** of the clip on
the attack of the word. The file is exactly PRE-ROLL long. **EXPORT WAV** saves it anywhere.

**Live:** switch on **LIVE** and every detected word gets its chops on the track itself. Use one or the other: with LIVE on
and the WAV in the playlist you would hear the chops twice.

| Control | What it does |
|---|---|
| THRESHOLD | How loud a word must be. Also the line you can drag over the level display |
| SENSITIVITY | Low: only new phrases after a pause. High: syllables inside a phrase too |
| CHOP LENGTH | How much of the start of the word is repeated (never longer than one RATE step) |
| REPETITIONS | 1 to 16 |
| RATE | Distance between chops: 1/4 to 1/64 with dotted and triplet values, or free ms with SYNC off |
| PRE-ROLL | When the chops start, counted in RATE steps before the word. AUTO = REPETITIONS, so they run straight into the word. More steps leave a gap before it, fewer steps play fewer chops |
| MIX | Chop level. 100 % = as loud as the vocal |
| LOOKAHEAD | Longest pre-roll available. Raised automatically when you dial in a longer pattern |

### How it can play something before it happens
The plugin delays the signal by the lookahead and **reports that delay to the DAW as latency** (lookahead + 70 ms of
analysis). The DAW compensates it, so the vocal stays exactly on its original position while the plugin already knows what
comes next. What this means in practice:

- Needs a DAW with plugin delay compensation. **Not for monitoring a live microphone**: you would hear yourself late.
- Latency is only taken while the module is in use. Switching it with automation keeps the latency, so nothing shifts in
  the middle of the song; switching it off *in the editor* gives it back.
- Turning it on, or changing LOOKAHEAD, during playback makes the DAW re-align its tracks. Press play again after doing it.
- The longest pre-roll is 4 s. Chops that do not fit are drawn in red and not played.
- When two words are closer than the pre-roll, the second one gets only the chops that fit between them.

## REVERSE
1. Press **CAPTURE** and play the vocal. **STOP** ends it (or the limit does: 20 s, right-click CAPTURE to change it).
2. Put **ATTACK** where the word starts and **END** after it. **LISTEN** auditions the selection.
3. Choose **LENGTH** (1/4, 1/2 or 1 bar at the project tempo), **SIZE**, **TONE**, **LOW CUT**, **WIDTH** and **OUTPUT**.
4. **GENERATE**, then **PREVIEW**. The swell is drawn where it belongs, ending on ATTACK.
5. Drag **DRAG WAV** into the playlist and place the **end** of the clip on the attack, or use **EXPORT WAV** (24-bit).

**CHOPS IN WAV** also writes the PRE-CHOP repetitions into the file, right before the attack. No latency involved.

Dragged files are stored in `Documents/SPOILER` and are never deleted by the plugin, because the playlist clip points
at them. (Version 1 dragged a temporary file that disappeared with the plugin.)
Capture and generated audio are not saved in the project; the control values are.

## Everything else
- **PROCESSED / ORIGINAL**: compares with the untouched vocal, always in time. The host bypass does the same.
- Every value can be typed: click the number. Double-click a knob to reset it.
- Presets: 17 included, your own go to `%APPDATA%\Spoiler\Presets`.
- Drag the corner to resize; the size is saved with the project.

## Build
Requirements: CMake >= 3.22, Visual Studio 2022 (Windows) - JUCE 8.0.6 is downloaded automatically.
```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target GhostVerb_VST3
cmake --build build --config Release --target GhostVerbTests GhostVerbCaptureStress
ctest --test-dir build -C Release --output-on-failure --parallel 4
```
The VST3 is created in `build\GhostVerb_artefacts\Release\VST3\SPOILER.vst3`.
GitHub Actions (`.github/workflows/build.yml`) does this on every push to `main` and uploads the VST3 as an artifact.
`GHOSTVERB_SNAPSHOT_DIR=<dir>` makes the editor tests save screenshots.

## Layout
| File | Role |
|---|---|
| `PluginProcessor` | audio thread entry, parameters, host tempo, latency, session state |
| `PreChopEngine` | onset detector, ring buffer / lookahead, chop playback (real-time safe) |
| `PreChopPattern` | timing of a sequence, shared by the engine, the offline render and the timeline |
| `LiveFeed` | lock-free audio thread -> editor data |
| `AudioCaptureEngine`, `ReverseReverbEngine`, `AudioRenderer`, `PreviewPlayer` | capture, FDN reverb + reverse chain, render thread + WAV, audition |
| `Presets` | factory and user presets |
| `PluginEditor`, `UI/` | native JUCE drawing; animations run on the display refresh, never on the audio thread |

Parameter IDs (`Params.h`), the plugin code and the manufacturer code identify saved sessions: never change them.

## License
AGPLv3 (JUCE 8 is used under its AGPLv3 option). See `LICENSE` and `THIRD_PARTY_NOTICES.md`.
