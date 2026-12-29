# Wave Lanes by ECHOSCAPE

![LANES](previews/WaveLanes_LANES.png)

**Downloads:** [Gen1, 32-bit](releases/Wave-Lanes-1.4.0-MPC-Gen1-arm32.zip) (MPC X, Live, Live II, One, Key 61 and 37, Force) · [Gen2, 64-bit](releases/Wave-Lanes-1.4.0-MPC-Gen2-arm64.zip) (MPC Live III, XL, One Gen 2, Key 37 Gen 2).
Website: [thumpermusic.us](https://www.thumpermusic.us)

| | |
|---|---|
| ![PADS](previews/WaveLanes_PADS.png) | ![MATRIX](previews/WaveLanes_MATRIX.png) |
| ![PERFORM](previews/WaveLanes_PERFORM.png) | ![SLOTS](previews/WaveLanes_SLOTS.png) |
| ![LFO/ENV](previews/WaveLanes_LFO_ENV.png) | ![VECTOR](previews/WaveLanes_VECTOR.png) |
| ![MAIN](previews/WaveLanes_MAIN.png) | ![TIME/WV](previews/WaveLanes_TIME_WV.png) |
| ![PITCH/SH](previews/WaveLanes_PITCH_SH.png) | ![MOD/LEN](previews/WaveLanes_MOD_LEN.png) |
| ![WS BANK](previews/WaveLanes_WS_BANK.png) | ![RANDOM](previews/WaveLanes_RANDOM.png) |

A **wave-sequencing and vector synth** for MPC standalone hardware (MPC OS 3.10.1+, External Plugin Support on). It's inspired by the Korg Wavestate's lane sequencing and the Wavestation's vector synthesis, and it can **play Wavestation programs and wave sequences** from .syx, .wsram and .fxb banks.

It's built for rhythmic sequences. Hold a note or chord and the sound steps through waves, pitches and shapes in time with the MPC.

## New in 1.4: pad corners and patch cables

**PADS (F6)**, for the MPCe pads of the MPC Live III and XL. Off by default; the PADS button on the LANES page or the switch on the PADS page turns it on and off.

- **Each corner of every pad plays one of the four layers**, clockwise like the vector joystick: A top left, B top right, C low right, D low left. Every pad has its own corner, so a chord can mix layers.
- **Hit** keeps the corner you strike for the whole note. **Slide** blends the layers as your finger moves; the middle of the pad is the normal vector mix.
- The corner's layer comes in as loud as the mix it replaces, whatever its own Level, so corners change the sound and not the volume.
- **Drag a letter** on the page to put another layer in that corner. **Amount** sets how completely a corner takes over. The page lights the corner you hit and shows the wave in each one.
- The pad position arrives as MPE, so **MPE must be on for the track** as well.
- Works with 2 and 4 oscillator Wavestation programs too. A program with one oscillator has nothing to choose.

**MATRIX (F5) is now six patch cables.** Pick a source on the left and a target on the right, then drag the cable: pink pushes up, cyan pulls down, thicker means more. The same slots are still there as knobs (SLOTS and LFO/ENV, press F5 again).

**MPE**: with MPE on and the pads off, each note has its own pitch bend, press (Cutoff by default) and slide (Vector Y by default), set on the MPE page.

RANDOM moved to F4. The sound of every built-in program is unchanged, and projects saved with 1.3 open as they were.

## New in 1.3: mod matrix

Automated modulation, under **F5**:

- **6 mod slots**, each a **Source**, a **Dest** and a bipolar **Amount** (−100…+100 %).
- **Sources:** LFO 1, LFO 2, Mod Env, Velocity, Mod Wheel, Aftertouch, Mod Lane (the step lane), Note Random (a new value per note), Key Track.
- **Destinations:** Pitch (±12 semitones), Vibrato (±1 semitone), Cutoff (±4 octaves), Resonance, Vector X, Vector Y (moves the A–D joystick), Level, Pan, Detune, LFO 1 Depth, LFO 2 Depth. Point Mod Wheel at an LFO's depth for classic wheel vibrato; an LFO whose depth is a destination starts at zero.
- **2 LFOs**, tempo-synced from 1/32 to 8 bars (triplets and dotted 1/8 too). Shapes: Sine, Triangle, Saw Up, Saw Down, Square, S&H, Smooth Rnd and **Arp Steps** (four even steps, for chiptune climbs). **Sync** Song locks the LFO to the bar for every voice; Key restarts it on each note.
- **Mod Env**: Attack, Decay, Sustain, retriggered on every note.
- Works in lane mode and in Wavestation patch mode.
- **Synthwave art on every page**: the generated pages now share the LANES screen's look: neon cards colour-coded by lane, chrome knobs with a glowing value ring (centre-out for bipolar settings), the WAVE LANES logo, and a sunset screen filling any unused rows.
- 5 new presets: Mod Wheel Chip Vibrato, Matrix Wobble, Vector Drift Pad, Env Sweep Pluck, Bonus Stage Climb (levelled to about −19 dB RMS).
- The matrix runs at control rate (every 32 samples per voice), so it adds very little CPU.
- Older projects and presets load unchanged: the new settings were added at the end, with every slot Off.

## New in 1.2

- **LANES screen (F1)**, laid out like a Wavestate's lane view:
  - All five lanes appear as rows of step cells you drag up and down: timing blocks, little waveforms, pitch bars, decay curves and mod bars.
  - Each lane shows a **live playhead**, its length (cells past it are hatched), a LEN dial and a RND dial.
  - A big **neon scope** shows the wave that is playing, over a synthwave sunset.
  - **Four layer scopes (A–D)** show each layer's wave, with meters for how much of each the vector mix lets through.
  - There's also a 7-segment **BPM** readout and the main knobs.
- **Synthwave look** across every page, from ECHOSCAPE's asset sheet (the logo comes from it, the rest is drawn in code).
- **12 new presets**, most of them video-game / chiptune arps (see the table).
- **Split banks now play properly.** When a bank comes as three files (`Name patch.syx`, `Name seq.syx`, `Name perf.syx`), picking the patch file makes its programs play the wave sequences from the seq file. Before, those programs fell back to single waves.
- **Sounds-browser tile and Track Edit icon** (SDK 1.2).
- **Wavestation wave pack:** 442 single cycles matched to the Wavestation's ROM waves by family, so imported patches sound much closer (see Limits below).
- Built with **MPC Plugin SDK 1.2**. The fixed captions on the hand-made pages now bind to a real parameter, because the MPC draws nothing for a label with an invalid handle.

## How it works

Every note plays a wave sequence made of **five lanes**:

| Lane | Each step sets |
|---|---|
| Time | Step length: 1/32, 1/16T, 1/16, 1/16., 1/8T, 1/8, 1/8., 1/4, 1/2, 1 Bar |
| Wave | One of 48 built-in waves (names shown on screen) |
| Pitch | ±24 semitones |
| Shape | Per-step decay: 0 = sustained, 100 = very short chop |
| Mod | Filter movement (scaled by Mod Amount) |

Each lane has its own **Length** (1–8 steps) and **Random** amount. A 7-step wave lane against an 8-step pitch lane and a 5-step shape lane takes a long time to repeat. That's where the evolving, never-quite-the-same patterns come from.

**4 layers (A–D)** play the sequence at once. Each layer has a wave offset, octave and level, and they're mixed by **Vector X/Y**, which works like the Wavestation joystick. The optional **Vector LFO** circles the mix in time with the tempo.

**Lane Sync**
- *Key*: every note starts its own sequence from step 1.
- *Song*: all notes share one sequence, locked to the MPC's transport. Chords stay in step.

## The 48 waves

Saw, Square, Pulse 25/12, Triangle, Sine, Sine+Oct, Organ, Brite Saw, Hollow · Vox Ah/Eh/Ee/Oh/Oo, Choir (formant waves) · FM Bell/EP/Bass/Glass/Metal/Pluck/Brass/Wood · Digi 4–32, Grit (PPG-style digital) · Fold 1–3, Chip Tri, Bit Saw, Sync 2/3/5 · Glass Pad, String, Flute, Warm, Airy, Kalimba, Marimba, Noise Cyc.

All 48 are generated by the plugin itself, with no samples. Each is stored at 10 band-limited levels so high notes stay clean.

## Presets

| Preset | For |
|---|---|
| Hyperpop Glitch | Octave-jumping 1/32 chops, bright saws + chip, drive |
| Hyperpop Vox Chop | Formant "vocal" waves stepping through a melody |
| Slushwave Haze | Long crossfades, drifting vector, big reverb and delay |
| Slushwave Drift | Slow gliding lead, Song sync |
| PlugnB Bells | FM bells + kalimba, pentatonic, swung, triplet fills |
| PlugnB Airy Keys | FM EP + airy layer, maj9 movement |
| Future RnB Wobble | Filter-wobbling EP, 8th triplets, swing, glide |
| Future RnB Pluck | Triplet plucks, wide |
| Kpop Arp | Square/pulse/chip major arp |
| Kpop Synth Stab | Syncopated saw/sync stabs |
| Chip Arp Major | 1/32 square/pulse major arpeggio over two octaves, Song sync (hold a chord) |
| Chip Arp Minor | 8-bit minor arp, bit saw + pulse, octave turnaround |
| Handheld Bass Seq | Pulse octave bass line, handheld-console style |
| Dungeon Arp | Minor triplet arp, pulse + triangle, long echoes |
| Level Up | Rising 1/32 run with an opening filter |
| Pixel Bells | Chip triangle + FM glass, pentatonic with a little chance |
| Hyperpop Chip Rush | Bit saw + square, octave jumps, drive |
| Slushwave Tape Arp | Warm triplet arp, glide, long delay and reverb |
| PlugnB Pluck Seq | Kalimba + marimba, swung 16ths |
| Kpop Chord Pulse | Sync saws gated in a 16th rhythm |
| Vox Gate 16ths | Formant waves gated in 16ths |
| Digi Bounce | PPG-style digital waves, dotted rhythm |
| Wavestation Seq | Plays sequence 1 of the selected WS Bank in the lanes |
| Wavestation Patch | Plays program 1 of the selected WS Bank |
| Init Lanes | Starting point |

The 1.2 presets are levelled to about −18 dB RMS on a held triad, the same as the original set.

## Pages

| Key | Page | Controls |
|---|---|---|
| F1 | LANES | The five lanes with live playheads, lengths and random dials · big wave scope · A–D layer scopes and mix meters · BPM · SONG SYNC / VEC ENV · Cutoff, Resonance, Mod Amount, Xfade, Swing |
| F1 › | PERFORM | Screen with WS Bank · WS Patch · Syx Seq · oscillator info, VEC ENV / KNOB ENV / SONG SYNC / FIT 1/16 switches, readouts, A-B-C-D vector joystick |
| F2 | WS BANK | WS Bank · WS Patch · Syx Seq · Syx Speed · Syx Clock · Vec Env · Patch Env · Xfade · Vector X/Y · Cutoff · Resonance · Attack · Release · Reverb Mix · Output |
| F2 › | MAIN | Cutoff · Resonance · Mod Amount · Output · Attack · Release · Glide · Drive · Xfade · Swing · Lane Sync · Syx Seq · Delay Mix · Delay Time · Reverb Mix · Syx Speed |
| F3 | VECTOR, TIME/WV | Vector X/Y · Vector LFO · Vec Depth · A–D Wave/Octave/Level; time and wave steps |
| F4 | PITCH/SH, MOD/LEN, RANDOM | Pitch, shape and mod steps, lane lengths, Detune; random amounts |
| F5 | MATRIX | The six slots as patch cables · LFO 1 Shape/Rate · LFO 2 Shape/Rate |
| F5 › | SLOTS | Slots 1–4 (Source · Dest · Amount) · LFO 1 Shape/Rate · LFO 2 Shape/Rate |
| F5 ›› | LFO/ENV | Slots 5–6 · LFO 1/2 Sync · Mod Env Attack/Decay/Sustain |
| F6 | PADS | MPCe Pads on/off · Hit / Slide · Amount · the layer in each corner · A–D Wave and Octave |
| F6 › | MPE | The standard MPE settings |

LANES Q-Links: 1–5 Cutoff, Resonance, Mod Amount, Xfade, Swing · 6 Glide · 7–8 joystick X/Y · 9–13 the five lane lengths · 14 Wave Random · 15 Pitch Random · 16 Output.
MATRIX Q-Links, left to right: source and amount of cables 1–3, source and amount of cables 4–6; bottom row the LFO shapes and rates.
PADS Q-Links: 1–4 MPCe Pads, Style, Amount, Output · 5–8 the four corners · 9–12 A–D Wave · 13–16 A–D Octave.
PERFORM Q-Links: 1 WS Bank, 2 WS Patch, 3 Syx Seq, 4 Xfade, 5–6 joystick X/Y, 7 Vector LFO, 8 Vec Depth, 9–12 Cutoff/Resonance/Attack/Release, 13 Syx Speed, 14 Reverb, 15 Delay, 16 Output.

The LANES screen follows the newest note you're holding (or the shared sequence, with Song sync). In WS Patch mode the lanes are idle, and the scopes show what each Wavestation oscillator plays: a stand-in built-in wave, or "WS wave" for one of your own single-cycle WAVs.

The vector joystick is a diamond, like the Wavestation's: **A left, B top, C right, D bottom**.

## Wavestation banks

1. Put Wavestation files in `Content/SysEx/` in the plugin folder, `<drive>/Wave Lanes/SysEx/` or `<drive>/Wavestation/`. Any names and sub-folders work. Read:
   - `.syx` from the Wavestation, EX, A/D and SR: program banks, wave-sequence banks, performance banks, All Data dumps and single programs
   - `.wsram`: Korg Legacy Collection RAM banks
   - `.fxb`: Wavestation VST banks
2. Restart the MPC. **WS Bank** steps through the files.
3. **WS Patch** plays a program:
   - Each of its 1, 2 or 4 oscillators plays its own wave sequence, or a single wave, with its own tuning, timing, crossfades, levels and loops.
   - The program's **vector envelope** moves the mix and the joystick adds to it. VEC ENV turns the envelope off.
   - It uses the program's amp envelope (4 stages) and cutoff. **Patch Env = Knobs** uses the panel Attack/Release/Cutoff instead.
   - The lanes are idle in this mode. **WS Patch = Off** goes back to them.
4. **Syx Seq** (with WS Patch Off) puts one wave sequence into the Time and Wave lanes. The Pitch, Shape and Mod lanes still apply on top.
5. **Timing:** **Syx Clock = MIDI Clock** treats step durations as MIDI clocks (24 per beat), which is how Wavestation sequences sync to tempo. **Fit 1/16** makes the most common step a 16th note. **Syx Speed** scales either one. **Xfade** at 50% gives the original crossfades.

The **OSC** line on PERFORM shows what each oscillator plays, e.g. `Quad A:Seq B:Seq C:W161 D:W40`.

**Limits**
- **Korg's ROM waves aren't included** (banks only store wave *numbers*; the sounds were in the Wavestation's ROM). Instead:
  - **The Wavestation wave pack** (`Content/Wavestation/`, 442 single cycles): for every ROM wave that works as a single cycle, a cycle of the same family from the Adventure Kid Waveforms (AKWF-FREE, CC0). EPs get EP cycles, organs organ cycles, "AH" Vox a vowel cycle, VS waves digital cycles, Pulse14 a pulse, and so on. `WAVE LIST.txt` lists every wave number, its Wavestation name and the file used.
  - **Drums, noises and vocal consonants** (42 waves) can't be one repeated cycle, so they play the closest built-in wave.
  - Every built-in stand-in is now chosen by the wave's family too, instead of a fixed spread.
  - **To change a wave**, replace its file (`161.wav`) with any single cycle of your own, here or in `<drive>/Wave Lanes/Wavestation/`. The WS Info line now shows the Wavestation wave names (`C:Soft EP`).
  - So patches keep the original rhythm, movement and mix, and get much closer to the original character, but they're still not Korg's samples.
- **ROM wave sequences** (bank ROM) aren't stored in user files. Those oscillators play a stand-in single wave and show `ROMseq`.
- **Not imported yet:** performances (multi-patch splits and layers), the filter envelope, effects and key/velocity mod routings.
- **WS Patch and Syx Seq point at positions in the bank.** The selected bank is saved with the project by file name.

## Install

1. Build with MPC Plugin SDK 1.2: `python tools/build.py "plugins/Wave Lanes" --target native`, then `python "plugins/Wave Lanes/skin/build_skins.py" --sdk .`, then `python tools/build.py "plugins/Wave Lanes"`. The first build downloads the compiler. (`skin/art/dump_waves.cpp` regenerates `waves.f32`, the scope pictures' source, if the built-in waves change.)
2. Copy `build/ECHOSCAPE - VST - Wave Lanes/` into `VST2 Plugins/` on a USB drive or SD card.
3. Restart the MPC.

## Status

- **1.4:** the 64-bit build was tried on an MPC Live III; the 32-bit build has not been run on hardware. In simulation, host_sim passes at block sizes 37/128/512, `tests/test_pads.cpp` passes, and `tests/render_hash.cpp` gives bit-identical sound to 1.3 for every built-in program with the pads off. `./release.sh` builds everything and runs the strict check, `tools/make_zips.py` makes the zips.

- The native build passes host_sim 19/19 at block sizes 37/128/512, at 44.1/48 kHz, and with the transport running. This covers all 83 parameters' state save and restore, and checks for NaN, denormals and clipping. It also passes with two .syx banks loaded.
- **1.1 (Wavestation update), native build:**
  - All 389 files in the reference archive load.
  - Every one of their **10,640 programs** played a held chord: no NaN, nothing clipping, average −21 dB RMS. 61 were near-silent over 3 s, mostly slow swells.
  - All **9,728 wave sequences** played in Syx Seq mode, also with no NaN.
  - host_sim passes 19/19 on 9 random seeds with banks loaded, including a byte-identical state round-trip.
  - **Why the old SysEx import didn't work:**
    - it only opened files named `bank1.syx`…`bank4.syx`;
    - it only read wave-sequence dumps, not program banks, All Data dumps, `.wsram` or `.fxb`;
    - it rejected any message with a checksum error.
    - On the same archive it found sequences in 111 of 389 files. The new reader finds data in all of them.
- CPU is about 0.4% of a desktop core on average, and about 1.5% with 8 voices × 4 layers holding a pad. Expect several times that on an MPC.
- 8 voices. The oldest voice is stolen when you play more notes.

## Licence

MIT. The 48 built-in waves are generated by the plugin. The Wavestation wave pack uses the Adventure Kid Waveforms by Kristoffer Ekstrand (AKWF-FREE, CC0 1.0, github.com/KristofferKarlAxelEkstrand/AKWF-FREE). Wavestation wave names are listed for reference only. The Wavestation format knowledge comes from Korg's published developer documentation (as described by public open-source parsers). No Korg code or samples are included.
