# Vinyl DJ for Plinky 12

A custom panel for the Plinky 12. A virtual record fills the pad grid, drives the clock out at a set BPM, and plays back a rolling buffer of the audio input so you can slow, stop, scratch and push it like a turntable.

**Lightly hardware-tested.** Expect rough edges; issues welcome.

## Use
1. Open the panel from the community library in the [Plinky web IDE](https://plinky12.com/ide.html?library=community&panel=daveparr/vinyl_dj), press TEST to try it in the emulator, then FLASH.
2. Patch the clock out to your gear and the gear's audio back into Plinky's audio in.

| Gesture | Result |
|---|---|
| Hold a finger on the record | Record slows with pressure; the clock slows with it and stops below 30 BPM |
| Swipe anticlockwise | Plays the buffer backwards; clock and recording stay stopped |
| Swipe clockwise | Plays through the buffer faster. Once it catches live input the clock speeds up with the swipe (up to 4x or 300 BPM) |
| Let go | Record spins back up to normal speed over about 0.3 s and the clock returns to the set BPM once the playhead is at live |

The clock only runs, and the buffer only records, while the playhead is at live input. While it is behind live (playing buffered audio) both are stopped, and they restart once the playhead reaches live at normal speed or you press LIVE. Stopping is immediate, but the restart waits for the next clock-out pulse edge and recording starts on it, so the buffer and the pulses begin together. The audio in is not passed through; you hear only the buffer.

Bottom-left pads: BPM down and up (hold to repeat, 40 to 240). Bottom-right pads, right to left: LIVE (play, jumps the playhead back to live input), STOP (toggles the motor), CLEAR (wipes the buffer), TAP (tap tempo). Top row: how far behind live the playhead is. After letting go the record plays at exactly normal speed and the playhead reaches the frozen write head, or press LIVE to jump. The BPM pads blink on every beat and the purple rate pad on every clock-out pulse; the rate shows under the BPM as xN.

The buffer is up to 4 MiB of PSRAM (32.8 s of stereo at 32 kHz). Without PSRAM it runs as a clock only.

## Not done
BPM is not saved with the song. Reverse does not run the clock backwards. The clock stop and restart use `stop_transport()` and `start_transport()`; whether restart continues from the same position needs checking on the device. Clock-out pulse voltage is whatever the system outputs.
