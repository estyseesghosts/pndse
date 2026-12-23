# Cheats

Cheats live on the SD card, in `cheats` inside the port's folder:
`sdmc:/3ds/kohjoh/cheats/` or `sdmc:/3ds/sinjoh/cheats/`. Without a
`cheats.txt` there, nothing loads and the game is the original.

## Turning cheats on

1.  Copy `cheats.txt` and the `.lua` files you want into that folder.
2.  Change `off` to `on` for each cheat you want.
3.  Start the game. The file is read once, at the start.

Lines like `level_cap.limit = 50` are a cheat's settings. The top of each
`.lua` file says which ones it has.

A few cheats are built into the game and need no file: `fast_text`,
`fast_hp_bars`, `no_low_hp_beep`, `always_run`, `walk_through_walls`,
`hm_without_move`, `fast_heal`, `set_mode` and `type_hints`.

If a cheat does nothing, look in the port's `logs` folder. A script that fails
is turned off, and the log says why.

Cheats never run in link battles, the Battle Frontier or recorded battles. They
do change your save the way playing does: a Pokemon caught with `sure_catch`
stays caught.

## Writing your own

A cheat is a small [Lua](https://www.lua.org/manual/5.5/) file that listens to
events. `NAME.lua` is turned on by `NAME = on`.

```lua
-- Bug Pokemon you meet are always shiny. Settings: bugs.level = 20
on.wild_made(function(e)
  if e.species == species.CATERPIE and e.level >= (option.level or 1) then
    e.shiny = true
  end
end)
```

`e` holds the event's values. Change one and the game uses your answer. If two
cheats listen to the same event, the later line in `cheats.txt` sees the
earlier one's answer.

### Events

You can change the values in bold. The others are there to read.

| Event | When | Values |
| --- | --- | --- |
| `repel_check` | before each chance to meet a wild Pokemon | **`active`** |
| `repel_end` | a Repel wears off | |
| `wild_pick` | a wild Pokemon is chosen | **`species`**, **`level`**, `area`, `method` |
| `wild_made` | it has been made | `species`, `level`, **`shiny`**, **`nature`** |
| `wild_battle` | the battle with it begins | `area`, `species`, `level`, `shiny`, `catchable` |
| `trainer_party` | once for each of a trainer's Pokemon | `trainer`, `ally`, `slot`, `count`, **`species`**, **`level`** |
| `exp` | once for each of yours that can still fight, after a foe faints | `slot`, `level`, `fought`, `full`, **`amount`** |
| `fainted` | any Pokemon faints in battle | `side`, `slot`, `species` |
| `battle_item` | you pick an item in battle | `item`, **`refuse`** |
| `ball_try` | you pick a ball | `item`, `species`, `shiny`, **`refuse`** |
| `catch_roll` | a ball was thrown | `item`, `species`, `shiny`, **`shakes`** |
| `nickname` | the game would ask for a nickname | `species`, **`required`** |
| `battle_end` | you are back from a battle | `result`, `wild` |
| `item_spend` | an item is about to be used up | `item`, `count`, `teaching`, **`keep`** |
| `level_up` | one of yours is about to grow | `slot`, `species`, `level`, **`allow`** |
| `gift` | you are given a Pokemon or an Egg | **`species`**, **`level`**, `egg` |
| `map_enter` | you walk or warp into another map | `map`, `area` |
| `blackout` | you black out | |

*   `slot` counts from 1. In `level_up` it is 0 for a Pokemon at the Day Care.
*   `full` is what the Pokemon would get for winning alone, and `amount` what
    the game would give it.
*   `shakes` goes from 0 to 4, and 4 is a catch.
*   `area` and `map` are the game's own numbers. They mean something else in
    each game.
*   `wild_pick` is not raised for the Poke Radar, honey trees, roaming Pokemon
    or ones a story scene places. `wild_made` is raised for all but the roaming
    ones.
*   `ball_try` is not raised for Safari and Sport Balls, which skip the bag.
    `catch_roll` is.
*   `item_spend` is raised for items you use. Selling, giving a Pokemon an item
    and handing one over in the story never ask.
*   In a double battle against two wild Pokemon, `wild_battle` tells about the
    first.

### What a script can use

*   `on.EVENT(function(e) ... end)` listens to an event.
*   `option.NAME` is a setting: a number, `true`, `false` or a word, and `nil`
    when `cheats.txt` doesn't have it.
*   `set.NAME = true` turns a built-in cheat on.
*   `game.id` is `"heartgold"`, `"soulsilver"` or `"platinum"`, and
    `game.has("NAME")` tells whether this game has an event or built-in cheat.
*   `roll(6)` is a random whole number from 1 to 6.
*   `log(...)` or `print(...)` writes to the log.
*   `species`, `move`, `item`, `ability`, `nature` and `element` hold the games'
    names, like `species.SHINX` or `item.POKE_BALL`. `species[403]` is `"SHINX"`.
*   `method` has `GRASS`, `SURF`, `FISHING`, `ROCK_SMASH` and `HEADBUTT`.
    `result` has `WON`, `LOST`, `DRAW`, `CAUGHT`, `FLED` and `FOE_FLED`. `side`
    has `PLAYER`, `FOE` and `ALLY`.
*   Plain Lua: `if`, loops, functions, tables, most of `math` and `table`.

Numbers are whole or have a fraction, but the game only takes whole ones. Use
`//` to divide, not `/`.

### Limits

All cheats together share 128 KB. One event may take 20,000 steps, and loading a
file 200,000. A script that goes over, or sets a value out of its range, is
turned off and the game keeps its own answer. Files, the network and the game's
memory are out of reach.
