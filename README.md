# DMU Streaming Master

![DMU Streaming Master](docs/screenshots/cover.png)

**Support us:** the plugin is free. If you like it, listen to our music and follow Digital Music Ukraine: [Spotify](https://open.spotify.com/artist/4slVmVR0ef8d6pACL3XMCn) | [Apple Music](https://music.apple.com/ua/artist/digital-music-ukraine/1896295183) | [YouTube](https://www.youtube.com/channel/UCzefhtkGj8Y2st0m5jUeDbw)

One-screen mastering effect for standalone Akai MPC, by **Digital Music Ukraine**. Pick a platform and a style, measure the loudest part of the track once, and get a streaming-ready master: right loudness, controlled peaks, tone matched to the style.

[Інструкція українською](docs/INSTRUKTSIIA.uk.md)

## Install

1. You need **MPC OS 3.10.1 or later**. In Preferences > Enhancements switch on **Enable Enhancements** and **External Plugin Support**.
2. Download [DMU-Streaming-Master-0.1.2-mpc.zip](https://github.com/vladimirkorbut-creator/dmu-streaming-master/raw/main/download/DMU-Streaming-Master-0.1.2-mpc.zip) and copy the folder `Digital Music Ukraine - VST - DMU Streaming Master` into `VST2 Plugins` on the drive your MPC uses.
3. Restart the MPC.

## Screens

| MASTER | PRESETS |
|---|---|
| ![Page MASTER](docs/screenshots/master.png) | ![Page PRESETS](docs/screenshots/presets.png) |
| **Platform list** | **Style list** |
| ![Platform list](docs/screenshots/platform-list.png) | ![Style list](docs/screenshots/style-list.png) |

The lists are screenshots from an MPC Live II. MASTER and PRESETS are photos of its screen, cleaned up and with small labels redrawn.

## Quick start

1. Put the plugin **last** on the master. EQ, compressor and other effects go before it; only meters go after it.
2. Tap **Platform** and **Style** and pick from the lists. A tap outside a list closes it.
3. Set **Track**: Vocal or Instrum.
4. Turn **Measure** on, play the loudest part (chorus or drop) for 10-15 seconds, press Stop. The status shows Ready.
5. Adjust by ear and export. The processing applies to the whole track.

Measure always listens to the original sound at the plugin's input, so masters never stack up, and it does not move your knobs. After changing the style or platform there is no need to measure again. Measure again for another track or a changed mix. For the most exact loudness, measure the whole track from start to end: with only the chorus measured, our test tracks came out up to 1.5 LU quieter than the target.

**Compare**: Master is the finished sound, Original is the untouched track at the same loudness. Set it to Master before exporting.

## Platforms

Spotify, SoundCloud and YouTube -14 LUFS, Apple Music -16 LUFS, DMU Loud -10 LUFS, Club -8.5 LUFS.

## Styles

| Group | Styles |
|---|---|
| DMU | Liquid DnB, Dark Trap, Fusion Hop, Dub / Ska, Pop |
| Electronic | Drum n Bass, Dubstep, Electronic, Techno, Bass House |
| Hip-Hop | Trap, Modern Hip Hop, Trip Hop |
| Songs | Modern Pop, R&B, Rock, Vocal Ballad |
| Universal | Warm, Punchy, Wide, Clean |

The DMU styles are matched to five finished DMU masters. The genre styles start from their average and add the genre's own tone, density, warmth and width. The Universal styles keep the song's own tone and only make a small fixed change; Clean is almost only loudness.

## Controls

- **Amount**: how much processing overall. **Density**, **Warmth**, **Width**: compression, saturation, stereo width.
- **Loudness**: louder or quieter than the platform's target. **Low**, **Air**: the bottom and the top.
- **Vocal** (only when Track is Vocal): moves the voice range forward or back.
- **Tone Match** (page PRESETS): matches the tone of the track to the style. Switch it off if you like the balance of your mix and only want loudness and density.
- **Output** (page PRESETS): makes the finished sound quieter. Normally 0 dB.
- **Q-Links**: tap any knob of a group and the four Q-Links control that group. The Q-Link button steps through SELECT, CHARACTER and TONE.
- **RESET KNOBS** (page PRESETS): all knobs back to the values of the chosen style.

Every combination of platform, style and track type remembers your changes.

## Presets

**SAVE PRESET** on the page MASTER stores your settings in the first free slot, named after the style and platform. On the page PRESETS tap one of the 8 slots, then **LOAD**, **SAVE** (tap twice to replace) or **DELETE** (tap twice). The slots are shared by all projects and live in `.DMU Streaming Master presets.bin` in `VST2 Plugins`.

For a preset with your own name use the MPC's disk icon at the top of the screen. To open it, tap the folder icon and **double-tap the file**: only then does the MPC enable its LOAD button.

## Meters

LUFS Total (since Play), True Peak, Limiting, LUFS Short (last 3 s), Source LUFS and Target. The triangle marks the platform's target or ceiling.

## State of this version

- Developed and tried on an MPC Live II (Gen 1) with MPC OS 3.11.0. Builds for Gen 1 (ARM32) and Gen 2 (ARM64) are included; other models have not been tried yet.
- It works on a finished stereo mix and cannot isolate the voice. No dithering, no linear-phase EQ.
- CPU load has not been measured on an MPC.
- Third-party plugins are not supported by Akai / inMusic. Save your work often.

## Build

Put this folder into `plugins/` of Akai's MPC Plugin SDK and run `python3 tools/build.py "plugins/dmu-streaming-master"`. The finished skin is in `skins/`. `skin.py` redraws it and is only needed to change the look.

## Changes

- **0.1.2** (2026-12-29): simpler presets: 8 slots, DELETE, automatic names. Messages disappear by themselves.
- **0.1.1** (2026-12-29): first public release.

## Digital Music Ukraine

[YouTube](https://www.youtube.com/channel/UCzefhtkGj8Y2st0m5jUeDbw) | [Spotify](https://open.spotify.com/artist/4slVmVR0ef8d6pACL3XMCn) | [Apple Music](https://music.apple.com/ua/artist/digital-music-ukraine/1896295183)

MIT licence, see [LICENSE](LICENSE). Not made or endorsed by Akai Professional or inMusic.
