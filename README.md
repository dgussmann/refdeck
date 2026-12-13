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
| **Monitor modes** | Stereo, Mono, Left, Right, Sides (L-R only), plus Swap L/R and L/R solo in place (each channel from its own speaker). Applies to A and B, glides without clicks, always available under the meters. |
| **Track gain** | Each reference has a gain box in the list (drag up/down, Shift = fine, double-click resets) and a slider on the Playback page, +-24 dB. Match sets it for you; trim by ear afterwards. |
| **References** | Unlimited tracks. Drag and drop files or folders, **+ Files**, **+ Folder**. Drag to reorder, sort by name or loudness. Click a track to hear it (B); click the selected track again to flip A/B; Shift-click selects without switching. Right-click: playback mode for that track, replace or locate the file, reset gain, clear its settings. Drop a file onto a track to replace it (keeping or resetting its cues, loop, gain and mode). WAV, AIFF, FLAC, MP3, M4A/AAC, OGG, resampled to the session rate. References **stream from disk** by default (a resampled cache under `~/Library/Caches/RefDeck`, removed automatically), so even long or many references use little memory; *Settings > Reference storage* switches to RAM, and right-click > Storage overrides it per track. Files up to 4 hours streamed, 30 minutes in RAM. |
| **Reference sets** | **Sets** menu: save the list (with cues, loops, gains and modes) as a set and load it in any project; sets live in folders under `~/Library/Application Support/RefDeck/Reference Sets`. Import a folder, a default set (optionally loaded in every new instance), and **Create archive** to copy a set plus its audio into one folder you can move or share. Sets find their audio again through relative paths when moved. Missing files open a dialog to locate them one by one, search a folder (and sub-folders), or remove them. |
| **Playback modes** | Each track keeps its own mode (the mode box shows the selected track's; right-click a track to apply it to all). **Sync** follows Ableton's timeline. Its start position can be typed as bar / beat / 16th / ms (Playback page), set to the playhead (*Sync here* / *Set*) or reset to bar 1. **Global** (on by default) shares one start between tracks; switch it off for a track whose arrangement starts elsewhere and it keeps its own start. **Latch** plays with Ableton and resumes where it left off. **Cue** restarts from the cue point on every play or switch to B. **Manual** uses RefDeck's own Play and Rewind buttons. |
| **Cue & loop** | Four cues per track (buttons 1-4 under Loop and on the Playback page): click an empty cue to set it at the playhead, click a set cue to jump there; right-click to set or delete. Drag the numbered markers on the waveform; clicking the waveform moves the active cue. Alt-click jumps without moving a cue. Shift-drag draws a loop (seamless, crossfaded); drag its green bar to move it and its edges to resize. **Loop** with no loop drawn starts a 4-bar loop at the playhead. Loop tools (Playback page and right-click on the waveform): halve, double, move back / forward by the loop's length, reset. Scroll to zoom. Cues and loop are remembered per track. |
| **Loudness matching** | Pick a mode, press **Match**: *to A* (your mix), *to B* (the selected reference), *to target* (-14 LUFS by default; platform presets in Settings), *to quietest*. The **Match all** switch decides the scope: ON matches your mix and every reference, OFF matches only the selected reference (others keep their gains). **Clear** resets all gains. |
| **Stereo Image** | Frequency runs bottom to top. The bright line shows where each frequency sits between left and right, the shape shows how wide it spreads, and a faint outer shape holds the widest recent spread. An overall balance meter sits underneath. Range (horizontal zoom 100-25%), Average, Hold and frequency zoom (Lo / Hi). Hover for exact balance and width; click and drag to listen to a band. |
| **Correlation** | *Meters*: correlation across frequency with an average line, a held min/max range (blue/orange above 0, red below 0 for out-of-phase moments) and a full-band correlation meter on the right. *History*: full-band correlation over time (fit all, or a 10 s - 10 min window). Range on/off, Average, Hold and frequency zoom (Lo / Hi). |
| **Spectrum** | Lines menu: Peak (fast), Hold (held peaks, Hold time) and Average (Avg time, or Infinite for a whole-song average since the last reset). Zoom menu: frequency range, follow the listening filter, top of the dB scale (up to +36) and dB range. FFT tilt. |
| **Dynamics** | PSR view: PSR for A and B as big numbers with a description, % of time at or above the target (5-14; 12 mix-down, 8 loud master, 6 club), and PSR over time with the target line. *Filtered* measures just the listening filter's band. *Per band* view: peak-to-average per frequency band. |
| **Analysis** | Spectrum, Stereo, Stereo Image, Correlation, Dynamics, Loudness. Graph styles: Plot, Octave, 1/3 octave, Critical bands, Multi-band (crossovers editable in Settings > Analysis). FFT 4096 / 8192 / 16384 (Settings > Analysis). Single / Dual / Layered remembered per page; in Layered the stream you hear is bolder. Freeze pauses the graphs; Latch pauses them while Ableton is stopped. Crosshair shows Hz and the MIDI note. |
| **Output meter** | OUT shows peak (light) and RMS (solid) per channel, with held highest Peak and RMS underneath (click to reset). Double-click the meters to zoom the scale to -18 dB. |
| **Loudness meters** | Momentary, short-term, integrated LUFS, loudness range (LRA, EBU Tech 3342), true peak (4x oversampled), RMS, PLR, PSR. Target menu on the Loudness page; anything above the target shows red on every meter. History of I, S and/or M over 10 s - 10 min or the whole session, with auto-scale. |
| **Listening filters** | Band, Low-pass or High-pass, 12 / 24 / 36 / 48 dB/oct. Click a graph to hear a 2-octave band there and drag to sweep (release to stop, or press **Hold** to keep it); scroll changes the width (1-10 octaves); right-click turns the filter on/off; Alt-click resets it. With the filter on, drag either edge of the band on the graph (left/right, or up/down on Stereo Image) to resize it; Shift-click below the band for a low-pass at its low edge, above it for a high-pass at its high edge. Named bands remember edited edges (type new Low/High while one is on; right-click a band to restore or save defaults). Named bands on the Playback page: Sub (20-60 Hz), Bass (60-250), Low Mid (250-800), Mid (800-3k), High (3k-20k), Spot (2 octaves), and Low / High edges you can type (e.g. `250` or `3.2k`). 36 or 48 dB/oct. 6-slot filter bank (click to recall, Cmd-click to store), saved as presets (in folders) under `~/Library/Application Support/RefDeck/Filter Presets`. |
| **Automation** | Host parameters (automate or MIDI-map in Ableton): A/B, track select, A and B levels, playback mode, play, loudness match (selected) and match all triggers, match-all switch, select cue (1-4), track gain (selected), filter on / centre / width / slope / type / preset (Sub-High, Spot), filter zoom lock, monitor mode, swap, solo in place, select page, meter zoom, compact view, window size. |
| **Other** | Window sizes S/M/L/XL plus free resize, and a compact view with cue buttons and A/B level faders. Option to reset the analysis when you switch reference (Settings). *Settings > Defaults for new instances*: save the current settings (page, playback and match modes, target, filter type/slope/width, meter zoom, window size, analysis options and layouts) as the starting point for every new RefDeck, or reset to factory. Saved sessions keep their own settings. |

## Notes

- Streamed references take about 23 MB of disk space per stereo minute at 48 kHz while loaded; in RAM they use the same amount of memory.
- Matching uses your mix's **integrated** loudness since the last *Reset meters*. Reset, play the section you care about, then press Match.
- Bars/beats for the sync start assume a constant tempo (Ableton's current BPM).
- The plugin adds no latency. If you hear an offset in Sync mode, use *Settings > Align window*: load a bounce of your mix as a reference, listen to A - B (null) and press **Find offset**, or step the offset by 1 / 10 / 100 samples until the Difference meter is as low as possible.
- *Settings > Graphics latency* (10-150 ms) delays what you hear so it lines up with the graphs and meters; the delay is reported to Ableton.

## Building

Push to `main` and GitHub Actions builds, tests and publishes the `latest` release. Local build:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release -DRD_BUILD_TESTS=ON
cmake --build build --config Release -j 8
./build/RefDeckTests
```
