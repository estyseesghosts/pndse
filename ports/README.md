# Field move trainer integration

The shared renderer needs two pieces of information from each game.
The billboard draw identifies the last visible player colour. The cut-in
and landing sprite constructors mark the trainer's OAM entries. The
shared engine reserves signed offset -128 for these entries. Existing
battle offsets use -32, 0 and 32.

When importing this engine revision, copy the contents of the matching
port's `patches/` directory into its patch queue. Kohjoh already carries
the NitroSystem metadata callbacks. Sinjoh needs both patches. Rebuild
the game, NitroSystem and engine together, then retrain link order as
described in the engine README. The patches were checked against the
staged sources after Kohjoh 2020 and Sinjoh 0024 / NitroSystem 0011.

Test Fly departure, arrival and an HM cut-in at night at 1×, legacy and
2×. Compare the last walking frame with the trainer's first cut-in frame.
The mount, effect cells and HUD should keep their original appearance.
The trainer uses the last sampled billboard colour until a new billboard
draw, so arrival after a lighting change needs a separate check. Before
the first available sample the fallback is white.
