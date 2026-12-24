# TV home and local streaming: plan

**Spec:** `docs/superpowers/specs/2026-12-24-tv-home-local-streaming-design.md`. Executed natively, test first.

## Constraints

Java 11, no new dependencies, text at least 24 sp, targets at least 48 dp, upstream hooks only through `replace_once`.

## Review focus

- Play pressed while another game runs: offer the library, never quit it.
- PC answers during the wait but is unpaired: go to pairing.
- Reconnect after the game was closed on the PC: stop and say so.
- Leaving the screen during a wait or countdown: nothing starts later.
- Missing measurements: shown as unknown, never as zero.

## Tasks

- [ ] 1. Logic with tests in `tests/java/LogicTest.java`: `QualityPreset`, `PlayPlan`, `HomeHero`, `Reconnect`, `StreamStats`, `NetworkPlace`, `TuneAdvice`.
- [ ] 2. `TvLauncherActivity`: hero, recents, compact PCs, wake and play.
- [ ] 3. `TvStreamUi`: reconnect, readout, menu levels. Hooks in `prepare.py`, checked by `tests/test_prepare.py`.
- [ ] 4. Tune dialog and game mode in settings. Speed test call in the pinned `NvHTTP`.
- [ ] 5. Emulator probes and screenshots, hosted build green.
- [ ] 6. Desktop home screen, in its own plan section once the TV build is green.
