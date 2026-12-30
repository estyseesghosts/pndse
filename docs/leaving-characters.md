# Leaving characters

Field scripts walk a character off the DS screen and then remove it. On 1x the
player sees 72 pixels more on each side and 24 more above and below, so the
character vanishes in plain sight. Legacy field shows 32 pixels more on each
side, with the same problem.

The engine can keep that character for a moment instead. It hides the actor
from the game until the player can no longer see it, then lets it be removed.
At 2x, and anywhere outside the field, nothing is ever kept.

## The rule

A script asks before it removes a character. The engine returns 1 to keep it
only when all four hold: the view is 1x or wide legacy field, some of the box
is inside the visible area, none of it is inside the DS area, and a free slot
exists among the eight. If any part is on the DS screen, remove it at once.

One call per frame drives a kept character. Once the box leaves the visible
area, the engine says remove and frees the slot. Before a step is over, it
says wait. Otherwise it picks a direction that leads further out. It keeps the
current direction when that still leads out and is not blocked. At a corner it
takes the nearest outward way that is not blocked. It never turns back toward
the DS area. Twelve steps or six hundred calls is the hard limit, and a change
to 2x or away from the field ends it on the next call.

## The five calls

1. `NitroPort_StageLeave(actor, box, direction)` runs where a script removes a
   character. A return of 1 means keep it and cancel the script's removal. The
   same actor twice returns 1 without taking a second slot; a ninth actor
   returns 0.
2. `NitroPort_StageNext(actor, box, ready, blocked, direction)` runs every
   frame for each kept character. `ready` is 1 when the last step has ended.
   `blocked` has bit `1 << direction` set for each way it cannot go. On
   `NITRO_PORT_STAGE_WALK`, move the character one 16-pixel step in
   `*direction` and pass its new box next frame. On `NITRO_PORT_STAGE_REMOVE`,
   delete the character for real. On `NITRO_PORT_STAGE_WAIT`, do nothing yet.
3. `NitroPort_StageIsLeaving(actor)` tells the game whether to hide the actor.
4. `NitroPort_StageForget(actor)` drops one entry when the game removes the
   actor itself, for example while unloading a map.
5. `NitroPort_StageClear()` drops every entry when the field ends or a map
   loads.

`NitroPort_StageEnter(box)` is a separate helper. It returns 1 when a script
places a character where the player sees it outside the DS area, and logs at
most 32 lines in a run. `StageLeave` logs kept characters under the same cap.
Neither allocates memory.

## What the port must hide

A kept character is still in the actor list, so the port must check
`NitroPort_StageIsLeaving` wherever gameplay looks actors up. Scripts looking
up an actor by id or name must not find it. Collisions must not block the
player on it. Saving must not write it into save data. Talking must not start
a conversation with it. The character should still draw in the wider strip
the player can see, until `StageNext` says remove.

## Testing

`tests/native/stage_test.c` builds the real module against
`src/runtime/kj_field_view.c`. It is registered in
`tests/native/run_host.py` and runs as part of `python3 tools/xtask check`.
It covers 2x, all four sides, 16-pixel walks, blocked corners, the step and
call limits, a full table of eight, duplicates, forget, clear, view changes,
legacy mode, null pointers, and the log cap.
