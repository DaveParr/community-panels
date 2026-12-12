# Vinyl DJ for Plinky 12

A custom panel for the Plinky 12. A virtual record fills the pad grid, drives the clock out at a set BPM, and plays back a rolling buffer of the audio input so you can slow, stop, scratch and push it like a turntable.

**Lightly hardware-tested.** Expect rough edges; issues welcome.

## Use
1. Open the panel from the community library in the [Plinky web IDE](https://plinky12.com/ide.html?library=community&panel=daveparr/vinyl_dj), press TEST to try it in the emulator, then FLASH.
2. Patch the clock out to your gear and the gear's audio back into Plinky's audio in.

| Gesture | Result |
|---|---|
| Hold a finger on the record | Record slows with pressure; the clock slows with it and stops below 30 BPM |
| Swipe anticlockwise | Plays the buffer backwards; clock stays stopped |
| Swipe clockwise | Plays through the buffer faster. Once it catches live input the clock speeds up with the swipe (up to 4x or 300 BPM) |
| Let go | Record spins back up to speed over about 0.3 s and the clock returns to the set BPM |

The clock only runs while the playhead is at live input. While it is behind live (playing buffered audio) the clock is stopped, and it restarts once the playhead catches up or you press LIVE.

Bottom-left pads: BPM down and up (hold to repeat, 40 to 240). Bottom-right pad: LIVE, jumps the playhead back to live input. Top row: how far behind live the playhead is. After letting go the playhead drifts back to live at 1.5x speed (pitched up while it catches up), or press LIVE to jump. The pad display shows the clock-out PPQN (P24 etc.) next to the BPM.

The buffer is up to 4 MiB of PSRAM (32.8 s of stereo at 32 kHz). Without PSRAM it runs as a clock only.

## Not done
BPM is not saved with the song. Reverse does not run the clock backwards. The clock stop and restart use `stop_transport()` and `start_transport()`; whether restart continues from the same position needs checking on the device.
