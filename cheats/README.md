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
| `map_enter` | you walk into another map, or `warp` through a door or the like | `map`, `area`, `warp` |
| `blackout` | you black out | |
| `battle_start` | a battle begins | `wild`, `trainer`, `double` |
| `turn_start` | you are about to choose what to do | `turn` |
| `accuracy` | a move is about to hit or miss | `side`, `target`, `move`, **`chance`** |
| `critical` | the game has rolled for a critical hit | `side`, `target`, `move`, **`critical`** |
| `damage` | a move is about to hurt | `side`, `target`, `move`, `species`, `hp`, `critical`, **`amount`** |
| `pp_spend` | a move is about to use PP | `side`, `move`, **`amount`** |
| `run_try` | you try to run | **`escapes`** |
| `obey` | a traded Pokemon of yours is told to attack | `level`, **`limit`** |
| `prize_money` | you win or lose money after a battle | `won`, **`amount`** |
| `ev_gain` | for each stat, after a foe faints | `slot`, `stat`, **`amount`** |
| `friendship` | a Pokemon is about to like you more or less | `species`, `current`, **`amount`** |
| `encounter` | each step where wild Pokemon live | `method`, `rate`, **`met`** |
| `fishing_bite` | you cast a rod where there is something to catch | **`bites`** |
| `step` | each step you finish | `map`, `x`, `y` |
| `egg_cycle` | each step you finish | **`steps`** |
| `shop_price` | a shop shows or charges a price in money | `item`, **`price`** |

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
*   In battle events, `side` is the one acting and `target` the one it acts on.
    `species` and `hp` in `damage` are the target's.
*   `damage` is raised for moves. Poison, weather, recoil and the like never
    ask. `amount` can't be 0.
*   `chance` is out of 100, and the game itself goes above that. Protect and a
    foe that is up in the air still block a move.
*   With all the badges, every Pokemon obeys and `obey` is not raised.
*   `encounter` comes after the game's own roll, and `met` says how it went.
    Turning it off keeps roaming Pokemon away too, but not the Poke Radar.
*   Items change friendship without asking.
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
    has `PLAYER`, `FOE` and `ALLY`. `stat` has `HP`, `ATTACK`, `DEFENSE`,
    `SPEED`, `SP_ATTACK` and `SP_DEFENSE`.
*   `save` is a table that is kept with the game's save. See below.
*   `party[1]` is your first Pokemon, or `nil`: `id`, `species`, `level`, `hp`,
    `max_hp`, `item`, `nature`, `shiny` and `egg`. `#party` is how many there
    are. In battle, `hp` is from before it began. Only inside handlers, like the
    next three.
*   `party.to_box(2)` moves the second one to the PC and returns `true`. It
    returns `false` when it can't: outside of a `map_enter` with `warp`, when the
    boxes are full, when it holds mail, when nobody else could fight, and in
    places like the Safari Zone and the Battle Frontier.
*   `bag.count(item.POTION)` and `bag.has_ball()` look into the bag, and
    `badges()` counts your Badges.
*   `first_stage(species.LUXRAY)` is the first species of its family.
*   Plain Lua: `if`, loops, functions, tables, most of `math` and `table`.

Numbers are whole or have a fraction, but the game only takes whole ones. Use
`//` to divide, not `/`.

### Remembering things

What a script puts into `save` is there again the next time you play:

```lua
save.met = save.met or 0
on.wild_battle(function(e)
  save.met = save.met + 1
end)
```

It follows the game's own save. Saving the game keeps it, and turning the
console off without saving forgets it. What the file puts there at the start is
used for a new game. `save` holds numbers, `true`, `false`, text up to 255
letters and tables of those.

It is kept in `heartgold.dat`, `soulsilver.dat` or `platinum.dat` in the cheats
folder, never in the save itself. The file remembers the last eight saves, so
putting back a backup works unless it is older than that. When it is, the log
says so and the scripts start over. A cheat you turn off keeps what it knew.

### Limits

All cheats together share 128 KB. One event may take 20,000 steps, and loading a
file 200,000. A script that goes over, or sets a value out of its range, is
turned off and the game keeps its own answer. All cheats together can keep 4 KB
in `save`. Other files, the network and the game's
memory are out of reach.
