# Writing Cheats

A cheat is a small [Lua](https://www.lua.org/manual/5.5/) file that listens to
events in the game and may answer them. This guide lists every event, what a
script can and can't do, and where the games differ. To use the cheats that
already exist, read the [cheats guide](README.md).

## Your first script

Save this as `bugs.lua` in the `cheats` folder:

```lua
-- Caterpie you meet are always shiny.
--@ group = Cheats
--@ level = 1; 1 to 100; From level
on.wild_made(function(e)
  if e.species == species.CATERPIE and e.level >= (option.level or 1) then
    e.shiny = true
  end
end)
```

Then add two lines to `cheats.txt` and start the game:

```ini
bugs = on
bugs.level = 5
```

`on.wild_made` asks to be told about every wild Pokemon. `e` holds what the
event knows. Change a value the event lets you change, and the game uses yours.
Leave it alone, and the game does what it always did.

If it doesn't work, look in the port's `logs` folder. A mistake turns the script
off for the rest of the session, and the log says which line it was on.

## What scripts can and can't do

A script can:

*   answer the events below, with values in their range;
*   turn the built-in switches on and off;
*   look at your party, bag, money and Badges;
*   give items and money, heal, set the Repel, use a Key Item, and save;
*   move a Pokemon to the PC while you walk through a door;
*   add a page of text to the menu, and remember things with your save.

A script can't:

*   draw on the screen, play sounds, or show a message or question of its own;
*   change a Pokemon you already own, except by healing it or sending it to the
    PC;
*   take away items or money;
*   add new species, moves, items, types, maps or story;
*   read other files, use the network, or reach the game's memory;
*   change its own settings, or turn another script on or off;
*   run during link battles, Battle Frontier battles or recorded battles.

A script only runs when one of the events below happens. If no event fits your
idea, a script can't do it, and the engine needs a new event first. What needs
drawing or work on every frame has to be a switch in the game itself.

## How events work

*   Listen at the top of the file, not inside a handler. You can listen to the
    same event more than once.
*   If two cheats listen to an event, the one that comes later in `cheats.txt`
    sees the earlier one's answer.
*   Numbers must be whole. Use `//` to divide, not `/`.
*   A value out of its range, a value you may only read, or a misspelled one
    turns the script off, and the game keeps its own answer.
*   Some events are asked very often, and the game **keeps the answer**. They
    are marked "kept" below. The answer has to be the same every time, so don't use
    `roll`, the time or the party in them.

## Events

In each table, "You can change" gives the range. "You can read" is only there to
look at. Values that are yes or no are `true` or `false`.

### Wild Pokemon

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `repel_check` | before each chance to meet one | | `active` yes/no |
| `repel_end` | a Repel wears off | | |
| `encounter` | each step where they live | `method`, `rate` | `met` yes/no |
| `fishing_bite` | you cast a rod where something lives | | `bites` yes/no |
| `wild_pick` | one is chosen | `area`, `method` | `species` 1-493, `level` 1-100 |
| `wild_made` | it has been made | `species`, `level` | `shiny` yes/no, `nature` 0-24 |
| `held_item` | it may hold something | `species`, `level` | `item` 0-536 |
| `wild_battle` | the battle with it begins | `area`, `species`, `level`, `shiny`, `catchable` | |
| `roamer` | a roaming one may be on your route | `species` | `here` yes/no |
| `swarm` | the day's swarm is picked | `choices` | `choice` 1 to `choices` |

*   `encounter` comes after the game's own roll, and `met` says how it went.
    Answering `false` keeps roaming Pokemon away too, but not the Poke Radar's.
*   `wild_pick` isn't raised for the Poke Radar, honey trees, roaming Pokemon or
    ones the story places. `wild_made` is raised for all but the roaming ones.
*   In a double battle against two wild Pokemon, `wild_battle` tells about the
    first.

### Catching and getting Pokemon

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `ball_try` | you pick a ball | `item`, `species`, `shiny` | `refuse` yes/no |
| `catch_roll` | a ball was thrown | `item`, `species`, `shiny` | `shakes` 0-4 |
| `nickname` | the game would ask for a nickname | `species` | `required` yes/no |
| `gift` | you are given a Pokemon or an Egg | `egg` | `species` 1-493, `level` 1-100 |
| `starter` | you see or get a starter | `slot` | `species` 1-493 |
| `pokemon_made` | any new Pokemon is made | `origin`, `species`, `level` | `iv_hp`, `iv_attack`, `iv_defense`, `iv_speed`, `iv_sp_attack`, `iv_sp_defense` 0-31, `nature` 0-24, `shiny` yes/no, `second_ability` yes/no |
| `moveset` | it gets its moves and item | `origin`, `trainer`, `species`, `level` | `move1` to `move4` 0-467, `item` 0-536 |

*   4 `shakes` is a catch.
*   `ball_try` isn't raised for Safari and Sport Balls, which skip the bag.
    `catch_roll` is.
*   `starter` can come more than once for the same slot, so always answer it the
    same way.

### Growing

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `exp` | a foe fainted, once for each of yours that can still fight | `slot`, `level`, `fought`, `full` | `amount` 0-1640000 |
| `level_up` | one of yours is about to grow | `slot`, `species`, `level` | `allow` yes/no |
| `ev_gain` | a foe fainted, once for each stat | `slot`, `stat` | `amount` 0-255 |
| `friendship` | one is about to like you more or less | `species`, `current` | `amount` -255 to 255 |
| `egg_cycle` | each step you finish | | `steps` 1-255 |
| `evolution` (kept) | a Pokemon might evolve | `species`, `level`, `held`, `item` | `into` 0-493 |
| `learn_move` (kept) | for each move a species learns by level | `species`, `form` | `level` 1-100, `move` 1-467 |
| `tm_check` (kept) | whether a species can learn a TM or HM | `species`, `form`, `number`, `hm` | `can` yes/no |

*   `slot` counts from 1. In `level_up` it is 0 for a Pokemon at the Day Care.
*   `full` is what the Pokemon would get for winning alone.
*   `into` is what the game would do, and 0 is nothing. `held` is the item it
    holds, and `item` the stone used on it, or 0. Trades never ask.
*   Items change friendship without asking.

### In battle

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `battle_start` | a battle begins | `wild`, `trainer`, `double` | |
| `turn_start` | you are about to choose | `turn` | |
| `switch_in` | a Pokemon enters | `side`, `slot`, `species`, `level`, `hp` | |
| `accuracy` | a move is about to hit or miss | `side`, `target`, `move` | `chance` 0-1000 |
| `critical` | the game rolled for a critical hit | `side`, `target`, `move` | `critical` yes/no |
| `damage` | a move is about to hurt | `side`, `target`, `move`, `species`, `hp`, `critical` | `amount` 1-9999 |
| `effect_chance` | a move may do something extra | `side`, `target`, `move` | `chance` 0-100 |
| `status` | one is about to be put to sleep, poisoned and so on | `side`, `target`, `move`, `status`, `already` | `refuse` yes/no |
| `pp_spend` | a move is about to use PP | `side`, `move` | `amount` 0-64 |
| `battle_item` | you pick an item | `item` | `refuse` yes/no |
| `run_try` | you try to run | | `escapes` yes/no |
| `obey` | a traded Pokemon is told to attack | `level` | `limit` 1-100 |
| `fainted` | any Pokemon faints | `side`, `slot`, `species` | |
| `prize_money` | money changes hands after a battle | `won` | `amount` 0-999999 |
| `battle_end` | you are back from a battle | `result`, `wild` | |
| `blackout` | you black out | | |

*   `side` is the one acting and `target` the one it acts on. `species` and `hp`
    in `damage` are the target's.
*   `chance` in `accuracy` is out of 100, and the game itself goes above that.
    Protect and a foe up in the air still block a move.
*   `damage` is only for moves. Poison, weather and recoil never ask. It can't
    be 0.
*   `already` is how many in the target's party have that status.
*   With all the Badges every Pokemon obeys, and `obey` isn't raised.

### Trainers

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `trainer_party` | once for each of a trainer's Pokemon | `trainer`, `ally`, `slot`, `count` | `species` 1-493, `level` 1-100 |
| `trainer_ai` | a trainer's battle begins | `trainer`, `side` | `basic`, `strong`, `expert` yes/no |
| `trainer_item` | for each of the four items one can use | `trainer`, `slot` | `item` 0-536 |
| `trainer_sees` | a trainer looks at you | `trainer`, `beaten` | `battle` yes/no |

### Rules of the game

All three are kept. So is `hour`, above.

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `type_matchup` (kept) | the type chart is read | `attack`, `defend` | `percent` 0-200 |
| `move_data` (kept) | a move is read | `move` | `power` 0-250, `accuracy` 0-100, `element` 0-17, `pp` 1-40, `chance` 0-100, `kind` 0-2 |
| `species_data` (kept) | a species is read | `species`, `form` | `hp`, `attack`, `defense`, `speed`, `sp_attack`, `sp_defense` 1-255, `element1`, `element2` 0-17, `ability1` 1-123, `ability2` 0-123, `catch_rate` 1-255 |

### Items and shops

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `item_spend` | an item is about to be used up | `item`, `count`, `teaching` | `keep` yes/no |
| `item_found` | you pick one up | `place`, `hidden` | `item` 1-536, `count` 1-99 |
| `item_given` | somebody gives you one | `place` | `item` 1-536, `count` 1-99 |
| `shop_price` | a shop shows or charges a price in money | `item` | `price` 1-999999 |
| `coins_won` | you win Coins at the Game Corner | | `amount` 0-50000 |

*   `place` is a number for each item and gift, and stays the same after a
    restart. A randomizer can work from it.
*   Key Items and HMs are never asked about. If you answer with one, the game
    ignores it.
*   `item_spend` is for items you use. Selling one, giving one to a Pokemon or
    handing one over in the story never asks.
*   Shops that take Coins or points never ask.

### The world

| Event | When | You can read | You can change |
| --- | --- | --- | --- |
| `step` | each step you finish | `map`, `x`, `y` | |
| `map_enter` | you walk into another map, or `warp` through a door | `map`, `area`, `warp` | |
| `hotkey` | you press L, R or SELECT while you walk around | `button`, `with_b` | |
| `hour` (kept) | the game reads the clock | | `hour` 0-23 |
| `weather` | a map's weather is set | `map` | `weather` 0-5 |
| `badge_check` | an HM asks for its Badge | `badge` | `has` yes/no |
| `berry_growth` | berries grow | | `percent` 0-1000 |
| `safari_balls` | you enter the Safari Zone or Great Marsh | | `balls` 1-99 |

*   With `menu` on, SELECT opens the menu, so don't use it for `hotkey`.
*   With the L=A option on, L is A and never reaches it either.
*   Dark caves don't ask for `weather`.

## What a script can use

### Settings and switches

*   `option.NAME` is a setting from `cheats.txt`: a number, `true`, `false` or a
    word. It is `nil` when the file doesn't have it, so write
    `option.level or 1`.
*   Settings show up in the menu when the script lists them, as described below.
*   `set.NAME = true` turns a built-in switch on, and `false` turns it off.
*   `log(...)` or `print(...)` writes to the log, up to 100 lines in all.
*   `roll(6)` is a random whole number from 1 to 6.

### Listing your settings

Lines that start with `--@` tell the menu which settings there are. They go in
the comments at the top, before the first line of code:

```lua
-- Wild Pokemon are a few levels higher.
--@ group = Challenge
--@ extra = 5; 0 to 50; Levels above
--@ caves = off; on or off; Caves too
```

Each one is `name = usual value; what it may be; label`. It may be:

*   `on or off`
*   `1 to 100`, or `0 to 1000 by 10` to move in tens. The highest is 99999, and
    nothing goes below 0.
*   `species`, for a Pokemon by its National Pokedex number
*   `clear, rain, snow`, a list of words

A script can list 8. Names can have 15 letters, labels 23, and words 23. A line
the menu can't read is left out. The menu doesn't run your script to read these,
so the script still needs its own usual value, as in `option.extra or 5`, and
must cope with whatever someone writes in `cheats.txt`.

`group` is where Johjoh shows the cheat: `Modern`, `Speed`, `Cheats`,
`Challenge` or `Randomizers`. The menu in the game ignores it.

### Names

Write names instead of numbers. `species.SHINX` is 403, and `species[403]` is
`"SHINX"`. Lower case works too, so a word from `cheats.txt` does:
`item[option.gift]`.

*   `species`, `move`, `item`, `ability`, `nature`, `element`: the games' names.
*   `method`: `GRASS`, `SURF`, `FISHING`, `ROCK_SMASH`, `HEADBUTT`.
*   `result`: `WON`, `LOST`, `DRAW`, `CAUGHT`, `FLED`, `FOE_FLED`.
*   `side`: `PLAYER`, `FOE`, `ALLY`.
*   `stat`: `HP`, `ATTACK`, `DEFENSE`, `SPEED`, `SP_ATTACK`, `SP_DEFENSE`.
*   `origin`: `WILD`, `GIFT`, `EGG`, `TRAINER`.
*   `status`: `SLEEP`, `POISON`, `BAD_POISON`, `BURN`, `FREEZE`, `PARALYSIS`.
*   `sky`, for `weather`: `CLEAR`, `RAIN`, `SNOW`, `HAIL`, `SANDSTORM`, `FOG`.
*   `kind`, for `move_data`: `PHYSICAL`, `SPECIAL`, `STATUS`.
*   `button`: `L`, `R`, `SELECT`.

### Your party, bag and Badges

Use these inside handlers, not at the top of the file.

*   `#party` is how many Pokemon you have, and `party[1]` the first one, or
    `nil`. It has `id`, `species`, `level`, `hp`, `max_hp`, `item`, `nature`,
    `shiny`, `egg` and `name`. In battle, `hp` is from before it began. `name`
    loses its accents.
*   `bag.count(item.POTION)`, `bag.has_ball()`, `bag.money()` and `badges()`.
*   `first_stage(species.LUXRAY)` is the first species of its family.
*   `area_name(e.area)` is the name on the map, like `"ROUTE 29"`.

### Doing things

These work only while you walk around: in `step`, `map_enter`, `battle_end`,
`blackout`, `repel_end` and `hotkey`.

*   `bag.add(item.POTION, 5)` gives up to 999, and returns `false` when they
    don't fit.
*   `bag.add_money(500)` gives money.
*   `party.heal()` heals everyone.
*   `repel.steps` is how long the Repel lasts. Set it from 0 to 250.
*   `bag.use(item.BICYCLE)` uses a Key Item, and `save_game()` saves, as soon as
    you can move. The game still refuses where it always would.

`party.to_box(2)` moves your second Pokemon to the PC and returns `true`. It
works only in `map_enter` when `warp` is `true`. It returns `false` when the
boxes are full, when the Pokemon holds mail, when nobody else could fight, and
in places like the Safari Zone and the Battle Frontier.

### A page in the menu

`page` adds a page to the menu. The function runs each time it is opened, and
returns up to 100 rows. A row is text, or two texts for the left and the right.
Each text shows up to 31 letters.

### Lua itself

`if`, loops, functions and tables all work, and so do `..` and `#`. These
functions are there:

*   `assert`, `error`, `ipairs`, `next`, `pairs`, `select`, `tonumber`,
    `tostring`, `type`
*   `math`: `abs`, `ceil`, `floor`, `fmod`, `huge`, `max`, `maxinteger`, `min`,
    `mininteger`, `sqrt`, `tointeger`, `type`
*   `table`: `concat`, `insert`, `pack`, `remove`, `sort`, `unpack`

There is no `string`, `io`, `os`, `require`, `pcall` or `setmetatable`.

## Remembering things

What a script puts into `save` is there again the next time you play:

```lua
save.met = save.met or 0

on.wild_battle(function(e)
  save.met = save.met + 1
end)

page("Wild Pokemon", function()
  return { { "Met so far", tostring(save.met) } }
end)
```

*   It follows the game's own save. If you turn the console off without saving,
    it forgets too.
*   It holds numbers, `true`, `false`, text up to 255 letters, and tables of
    those, up to six deep.
*   A cheat you turn off keeps what it knew.
*   It is kept in `heartgold.dat`, `soulsilver.dat` or `platinum.dat` in the
    `cheats` folder, never in the save itself. The file remembers the last eight
    saves. If you put back an older backup, the scripts start over, and the log
    says so.

## More examples

L heals the party, once each time you walk through a door:

```lua
local healed = false

on.map_enter(function(e)
  if e.warp then healed = false end
end)

on.hotkey(function(e)
  if e.button ~= button.L or e.with_b or healed then return end
  party.heal()
  healed = true
end)
```

A present for every tenth battle you win:

```lua
save.wins = save.wins or 0

on.battle_end(function(e)
  if e.result ~= result.WON then return end
  save.wins = save.wins + 1
  if save.wins % 10 == 0 then bag.add(item.RARE_CANDY, 1) end
end)
```

Trainers' last Pokemon is five levels stronger, and Tackle is worth using:

```lua
on.trainer_party(function(e)
  if not e.ally and e.slot == e.count then e.level = math.min(e.level + 5, 100) end
end)

on.move_data(function(e)
  if e.move == move.TACKLE then e.power = 60 end
end)
```

<a id="writing-for-more-than-one-game"></a>

## Writing for more than one game

Every event is there in all three games, and so is every function. The games
themselves differ:

*   `area`, `map`, `trainer` and `place` are the game's own numbers. The same
    number means something else in another game.
*   **Items above 467 are only in HeartGold and SoulSilver**, like the Apricorn
    balls. In Platinum, answering an event with one turns the script off, and
    `bag.add` returns `false`.
*   `ROCK_SMASH` and `HEADBUTT` never come up as a `method` in Platinum.
*   `badges()` goes up to 16 in HeartGold and SoulSilver, and 8 in Platinum.
    `badge` in `badge_check` is 1 to 8 for the Badges in the order of their
    region, and Surf and Fly ask for other ones.
*   `choices` in `swarm` is 20 in HeartGold and SoulSilver, and 22 in Platinum.
*   `coins_won` is one win at Voltorb Flip, or a whole visit to Platinum's
    slots.
*   `starter` has Chikorita, Cyndaquil and Totodile as slots 1 to 3, and
    Turtwig, Chimchar and Piplup in Platinum. HeartGold and SoulSilver raise `gift` right
    after it. Platinum's story remembers the Pokemon you would have picked.
*   `roamer` is for Raikou, Entei, Latias and Latios, or for Mesprit, Cresselia,
    Darkrai, Moltres, Zapdos and Articuno in Platinum.
*   `weather` knows only the six kinds in `sky`. The games' own kinds of heavy rain, falling
    ash and the like read as the nearest one, and stay as they are if you don't
    change them.

`game.id` is `"heartgold"`, `"soulsilver"` or `"platinum"`:

```lua
local gift = item.ULTRA_BALL
if game.id ~= "platinum" then gift = item.HEAVY_BALL end

on.battle_end(function(e)
  if e.result == result.CAUGHT and roll(5) == 1 then bag.add(gift, 1) end
end)
```

`game.has("NAME")` tells whether this version of the port has an event or a
switch. Use it if your script should also run on an older one.

## Limits

*   A `.lua` file can be 32 KB, and its name up to 31 letters, digits and
    underscores.
*   All scripts together share 128 KB of memory, 96 handlers, 16 pages and 4 KB
    in `save`.
*   One event may take 20,000 steps, and loading a file 200,000.

A script that goes over is turned off. The others keep running.
