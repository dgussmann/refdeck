# RefDeck

A reference-track A/B plugin (VST3 / AU, Apple Silicon) for comparing your mix against commercial references
in Ableton: instant switching, loudness matching, overlaid analysis and listening filters.

**Download:** [latest build](https://github.com/dgussmann/refdeck/releases/tag/latest), then unzip and run `Install.command`.
Put RefDeck **last on your Master track** (after your limiter).

Original design and name; not affiliated with Plugin Alliance or ADPTR Audio.

## What it does

| Area | Features |
|---|---|
| **A/B** | **A** = your mix (the plugin's input), **B** = the selected reference. 15 ms crossfade, no clicks. Tab / A / B keys, Up/Down to step through references. Big A\|B button on the Playback page. Separate A and B level faders. Optional "revert to A when the window closes". |
| **Playback page** | Large left/right waveform of the reference, file details (format, sample rate, bit depth, channels, size, LUFS, true peak, LRA), elapsed / length, I/S/M loudness bars for A and B. |
| **Monitor modes** | Stereo, Mono, Left, Right, Sides (L-R only), plus Swap L/R. Applies to A and B, glides without clicks, always available under the meters. |
| **References** | Unlimited tracks. Drag and drop files or folders, **+ Files**, **+ Folder**. Drag to reorder, sort by name or loudness. WAV, AIFF, FLAC, MP3, M4A/AAC, OGG. Loaded into RAM and resampled to the session rate. |
| **Playback modes** | **Sync** follows Ableton's timeline. Its start position can be typed as bar / beat / 16th / ms (Playback page), set to the playhead (*Sync here* / *Set*) or reset to bar 1. **Latch** plays with Ableton and resumes where it left off. **Cue** restarts from the cue point on every play or switch to B. **Manual** uses RefDeck's own Play button. |
| **Cue & loop** | Click the waveform to set the cue. Alt-click jumps without moving the cue. Shift-drag draws a loop (seamless, crossfaded). Scroll to zoom. Cue and loop are remembered per track. |
| **Loudness matching** | Pick a mode, press **Match**: *to A* (your mix), *to B* (the selected reference), *to target* (-14 LUFS by default; platform presets in Settings), *to quietest*. The **Match all** switch decides the scope: ON matches your mix and every reference, OFF matches only the selected reference (others keep their gains). **Clear** resets all gains. |
| **Stereo Image** | Frequency runs bottom to top. The bright line shows where each frequency sits between left and right, the shape shows how wide it spreads, and a faint outer shape holds the widest recent spread. An overall balance meter sits underneath. Range (horizontal zoom 100-25%), Average, Hold and frequency zoom (Lo / Hi). Hover for exact balance and width; click and drag to listen to a band. |
| **Correlation** | *Meters*: correlation across frequency with an average line, a held min/max range (blue/orange above 0, red below 0 for out-of-phase moments) and a full-band correlation meter on the right. *History*: full-band correlation over time (fit all, or a 10 s - 10 min window). Range on/off, Average, Hold and frequency zoom (Lo / Hi). |
| **Analysis** | Spectrum, Stereo (side share per band), Correlation (per band), Dynamics (peak-to-average per band), Loudness. Graph styles: Plot, Octave, 1/3 octave, Critical bands, Multi-band, chosen per page. Layouts: Single, Dual, Layered. Display range, hold time, FFT tilt. Crosshair frequency readout. |
| **Loudness meters** | Momentary, short-term, integrated LUFS, loudness range (LRA, EBU Tech 3342), true peak (4x oversampled), RMS, PLR, PSR, 60 s short-term history. |
| **Listening filters** | Band, Low-pass or High-pass. Click and drag on any graph to hear just that range (release to stop, or press **Hold** to keep it). Scroll to change the band width (1-10 octaves). Named bands on the Playback page: Sub (20-60 Hz), Bass (60-250), Low Mid (250-800), Mid (800-3k), High (3k-20k), Spot (2 octaves), and Low / High edges you can type (e.g. `250` or `3.2k`). 36 or 48 dB/oct. 6-slot filter bank (click to recall, Cmd-click to store), saved as presets (in folders) under `~/Library/Application Support/RefDeck/Filter Presets`. |
| **Other** | Every main control is a host parameter (automation / MIDI map in Ableton), including monitor mode, filter type and the match-all switch. Window sizes S/M/L/XL plus free resize, and a compact view. |

## Notes

- References use RAM: about 2.6 MB per stereo minute per track at 48 kHz (a 4-minute song uses about 90 MB).
- Matching uses your mix's **integrated** loudness since the last *Reset meters*. Reset, play the section you care about, then press Match.
- Bars/beats for the sync start assume a constant tempo (Ableton's current BPM).
- The plugin adds no latency. If you hear an offset in Sync mode, adjust *Settings > Sync offset*.

## Building

Push to `main` and GitHub Actions builds, tests and publishes the `latest` release. Local build:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release -DRD_BUILD_TESTS=ON
cmake --build build --config Release -j 8
./build/RefDeckTests
```
