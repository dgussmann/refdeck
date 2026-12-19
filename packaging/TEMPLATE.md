# RefDeck template for Ableton Live

A lean dubstep / club template where every track already feeds RefDeck: 18 tracks in 5 buses, 2 returns and a master chain.

| Bus | Tracks | Bus chain (after Utility + Pro-Q 4) |
|---|---|---|
| DRUMS | Kick, Snare, Clap, Hats, Percussion | Drum Buss (drive 10 %, no boom), Glue (2:1, 10 ms, auto release, clip off), Saturator analog clip 1 dB |
| SUB | Sub, 808 | Utility mono, Compressor 4:1 keyed by Kick (ducking) |
| MID BASS | Mid Bass 1-3, Bass FX | Utility bass mono < 150 Hz, Multiband Dynamics 25 %, Compressor 4:1 keyed by Kick, Saturator clip 1 dB |
| MUSIC | Pad, Lead, Pluck, Vocal | Glue 2:1 |
| FX | Riser, Impact, Atmos | Glue 2:1 |

Every track: Utility first (gain into the next stage), Pro-Q 4 with its type's preset, the stock chain, RefDeck Send last.
Buses carry a RefDeck Send switched off: a bus and its own tracks always look "doubled" to the Phasing page, so turn a bus send on only to compare whole buses.
Returns: Utility, Reverb / Delay (100 % wet), Pro-Q 4 (low cut 400 / 350 Hz, high cut 8 / 7 kHz). Master: Utility, Pro-Q 4 (mid low cut 20 Hz, side low shelf -6 dB at 75 Hz), Glue 2:1 clip off, Saturator analog clip 1 dB, Limiter true peak -0.3 dBTP (club; use -1 for streaming), RefDeck.

## Files
- `ProQ4-Presets/` - the 22 Pro-Q 4 presets (copy to `~/Documents/FabFilter/Presets/Pro-Q 4/RefDeck Template/`).
- `template-spec.json` - the whole layout; `RefDeckSetup/TemplateBuilder.py` builds it inside Live (write `{"action":"build","phase":"tracks","spec":...}` to `build-command.json` next to the script, group the buses, then run phase `groups`).
