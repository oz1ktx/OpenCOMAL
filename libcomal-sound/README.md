# libcomal-sound

The COMAL statements `TONE` and `PLAY`. What they do for users is in `docs/PLAY_COMMAND.md`.

## Design

```
interpreter (executor.cpp)          Player (one per process)               audio thread
  PLAY tune$  -- playTune() ----->  ABC parser -> events ---+
  TONE f, ms  -- playTone() ----->  tone event -------------+-> queue -> render() -> FluidSynth driver
  wait        -- waitFor(ticket)    done when its last event has been rendered        (PipeWire / ALSA)
  STOP        -- stop()
```

- `comal_sound.h`: `comal::sound::Player`. `Player::instance()` creates the process-wide player on first use
  (this loads the SoundFont); `Player::existing()` returns it only if it exists, for Stop and new runs.
- `src/player.cpp`: everything else. Events (note, tone or rest) wait in one queue and are played in order.
  `render()` mixes the next frames: it starts and ends notes on the FluidSynth synth, lets FluidSynth render,
  and adds the samples of a `TONE`. FluidSynth's audio driver calls it (`new_fluid_audio_driver2`), so timing
  is exact to the sample and there is no playback thread of our own.
- Each `playTune()`/`playTone()` returns a ticket; `done(ticket)` once its last event has been rendered.
- Without an audio output (`COMAL_FLUID_AUDIO_DRIVER=none`, or no driver works) a clock thread calls `render()`
  in real time, so waiting still works. With `manual`, nothing calls it: tests do, and check the samples.
- `comal_abc.h`, `src/abc_parser.cpp`: the ABC subset, turned into notes with durations. Tempo and note
  length live in an `ABCState` that the player keeps between tunes.

Rules: `render()` runs on the audio thread and holds the player's mutex while mixing, so keep work under the
mutex short. Do not start detached threads that use the player.

## Tests

- `tests/test_player.cpp` (CTest `sound_player`): timing, order, `STOP`, tone frequency and amplitude, deletion.
- `tests/test_abc_parser.cpp` (CTest `abc_parser`).
- COMAL programs: `tests/programs/tone_*.lst`, `tests/programs-nonum/play_nowait_stop.lst`, run by
  `tests/run_tests.sh` with `COMAL_FLUID_AUDIO_DRIVER=none`. Longer tunes (`pinkpanther_play.lst`,
  `abc_data_play.lst`, `encounters.lst`) are skipped there; play them by hand.

## Building

Requires FluidSynth (`fluidsynth-devel` on Fedora, `libfluidsynth-dev` on Debian/Ubuntu) and, for tunes,
a SoundFont such as `fluid-soundfont-gm`.
