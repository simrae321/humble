# Humble: converting humming to MIDI

Hum a tune into a USB microphone and get the notes: quantised to semitones and to a beat grid, as a
MIDI file or played on a synth. For the ESP32-P4 (Waveshare ESP32-P4-WIFI6-Touch-LCD-7B).

## How it works
1. **The pitch:** every 10 ms, the pitch (YIN) and the level of the sound. Humming is 70 Hz to 1100 Hz.
2. **The notes:** a new note starts after a break, when the pitch moves to a new place and stays
   there, or when the level dips and comes back (the same note again, as in "da da da"). Slides
   between notes count as the start of the next note, not as notes of their own.
3. **The tuning:** most people hum a little sharp or flat throughout, so that offset is measured and
   taken off before each note is rounded to the nearest semitone.
4. **The key (if wanted):** given, or found from the notes. Only a note hummed between two semitones
   is moved into the scale; a note hummed clearly stays as it is.
5. **The rhythm:** with the tempo and where beat 1 was (the device will play a count-in), starts and
   lengths move onto a grid (1/16 by default), by a strength from 0 (as hummed) to 1 (on the grid).
6. **The MIDI file:** format 0, 480 ticks a beat, velocity from how loud each note was.

## The device (so far)
The Waveshare ESP32-P4-WIFI6-Touch-LCD-7B, with sound from its own speaker connector (and an I2S DAC
on the header, if one is fitted, as on Sienna 16).
- **The piano roll** shows the humming (a thin line) and the notes found (bars), with the beats and
  bars behind. Tap it to hear a note.
- **Demo tune** (a made-up hummed tune, there at start-up) or **Recordings**: WAV files in the
  `humble` folder on the microSD card (FAT32), any rate, mono or stereo, up to 3 minutes.
- **Play notes, Play humming, Play both** (to compare), **Stop**.
- **Middle C:** hold it to hear middle C as a plain, steady tone, to find your pitch before humming.
- **Fixing notes:** tap a note on the roll to choose it (it sounds, and is outlined in gold); the row
  under the roll then moves its **Pitch** down or up a semitone, **Moves** it a grid step earlier or
  later, makes it **Shorter** or **Longer** by a step, or deletes it. **Add**, then a tap on the roll,
  puts in a missed note there (on the grid step under the finger, a beat long). **Undo** goes back
  through the changes (30 of them). With the grid off, notes move and stretch by a 16th of a beat.
  Tempo, Grid and Key find the notes again from the humming, so after an edit they ask for a second
  tap first.
- **Save:** the notes shown, with any fixes, as a standard MIDI file (format 0, 480 ticks a beat, the
  tempo, each note's loudness as its velocity) beside the take in the `humble` folder, with the same
  name: `Take 003.wav` gives `Take 003.mid`, the demo `Demo tune.mid`. Saving again replaces it.
- **Sound:** Sienna 16's built-in FM sounds (Tine Piano, Round Bass, Glass Bell, Brass Sect,
  Drawbars, Soft Strings, Wood Mallet). **Volume.**
- **Tempo, Grid** (off, 1/8, 1/16) and **Key** (off, or found from the notes): the notes are found
  again as soon as one changes. For a recording, beat 1 is where the first note starts.
- **Record:** with a USB microphone (USB Audio Class 1, as the Marantz MPM-1000U) in the USB-A port,
  Record plays a bar's count-in on a click at the tempo shown, then records until Stop (the click goes on
  through the take unless **Click** is off; headphones keep it out of the microphone). Beat 1 is the bar
  after the count-in. The humming shows on the roll as it comes; at Stop the notes are found, and the
  take is saved to the card as `Take NNN.wav` (16 kHz) in the `humble` folder. Up to 2 minutes.
  The WAV keeps the take's tempo, beat 1, grid and key (in a small chunk of its own, which other
  programs pass over), so opening it again from Recordings lines it up as it was recorded; the PC tool
  uses them too. Other WAVs take beat 1 from their first note.
- The bottom line shows the microphone (its name, rate and bits) and a level meter. Every format the
  microphone offers is printed to the log when it's plugged in.

From Sienna 16: the screen's set-up (`board.c`), the card (`sd.c`), the sound output (`audio_out.c`),
the screen's building blocks (`ui_kit.c`), LVGL's memory in PSRAM (`lv_mem_psram.c`), and the FM
engine with its built-in sounds (`fm.c`, `patches.c`). `player.c` plays the notes, the humming and the click. From Sienna 16 too: `usb_core.c` (the USB
host). `mic.c` runs Espressif's `usb_host_uac` driver; `mic_core.c` brings any rate and format to 16 kHz
mono and keeps the take.

### Building
ESP-IDF 5.5.5, as Sienna 16:

    idf.py set-target esp32p4
    idf.py build flash monitor

## The parts
- `core/hum.c`, `core/hum.h`: all of the above in plain C, with no ESP-IDF in it. The same code runs
  on the PC and on the P4. `core/wav.c` reads WAV files; `core/demo.c` makes the demo tune.
- `main/`: the firmware.
- `tools/humble.c`: the core on a WAV file, on the PC. Use it to try real humming before the hardware.
- `test/hum_test.c`: the core on made-up humming with the faults of real humming (off-key, vibrato,
  slides, early and late starts, breath noise).

## Try it on your own humming
Record yourself humming to a WAV file (a phone or a PC is fine; any rate, mono or stereo), ideally to
a click at a known tempo. Then:

    cd tools
    cc -O2 -Wall -I../core humble.c ../core/hum.c ../core/wav.c -lm -o humble
    ./humble take1.wav -bpm 100 -beat1 0.6

- `-bpm` the click's tempo; `-beat1` where beat 1 is in the recording (seconds). Without `-beat1`,
  the first note is beat 1. Without `-bpm`, the notes keep their own timing.
- `-key auto`, `-key C`, `-key Am`: a key, or found from the notes.
- `-grid 4` (sixteenths; 2 for eighths), `-strength 0.8` (a little of the human timing kept).
- `-o out.mid`; by default the WAV's name with `.mid`.
- `-frames take1.csv`: each 10 ms frame (time, pitch, level, clarity), to see why a take went wrong.

## Tests

    cd test
    cc -O2 -Wall -I../core hum_test.c ../core/hum.c -lm -o hum_test && ./hum_test
    ./hum_test 7          # another run of the random parts (any number)
    cc -O2 -Wall -I../core -I../main player_test.c ../main/player.c ../main/fm.c ../main/patches.c \
       ../core/hum.c ../core/demo.c ../core/wav.c -lm -o player_test && ./player_test
    cc -O2 -Wall -I../core -I../main mic_test.c ../main/mic_core.c ../core/hum.c -lm -o mic_test && ./mic_test
    cc -O2 -Wall -I../core -I../main edit_test.c ../main/notes_edit.c ../core/hum.c -lm -o edit_test && ./edit_test

## The plan
1. **The core and the PC tool** (done). Tune it on real humming.
2. **The built-in sound** (done): the device shows and plays the demo tune and recordings on the card.
3. **The microphone** (done): the USB microphone, a count-in and click, Record, the humming shown as it
   comes, and each take saved.
4. **The result:** fixing notes on the roll (done), and the MIDI file saved to the SD card (this).
5. **Out to a synth:** MIDI out (DIN/TRS or over Wi-Fi).
