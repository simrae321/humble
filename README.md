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

## The parts
- `core/hum.c`, `core/hum.h`: all of the above in plain C, with no ESP-IDF in it. The same code runs
  on the PC and on the P4.
- `tools/humble.c`: the core on a WAV file, on the PC. Use it to try real humming before the hardware.
- `test/hum_test.c`: the core on made-up humming with the faults of real humming (off-key, vibrato,
  slides, early and late starts, breath noise).

## Try it on your own humming
Record yourself humming to a WAV file (a phone or a PC is fine; any rate, mono or stereo), ideally to
a click at a known tempo. Then:

    cd tools
    cc -O2 -Wall -I../core humble.c ../core/hum.c -lm -o humble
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

## The plan
1. **The core and the PC tool** (this). Tune it on real humming.
2. **The device:** the USB microphone (USB audio class input on the 7B's USB-A port, 48 kHz brought
   down to 16 kHz), a count-in and click, Record, and the notes shown as you hum.
3. **The result:** a piano roll to play back and fix a note, the key and grid settings, and the
   MIDI file saved to the SD card.
4. **Out to a synth:** a built-in sound to hear it, then MIDI out (DIN/TRS or over Wi-Fi).
