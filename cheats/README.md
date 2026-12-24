# Cheats

How to turn cheats on, what each one does, and what they can't do. To write
your own, read the [scripting guide](SCRIPTING.md).

Without a `cheats.txt` nothing loads, and the game plays as the original.

## Turning cheats on

1.  On the SD card, open the port's folder and make a folder called `cheats`:
    *   HeartGold and SoulSilver: `sdmc:/3ds/kohjoh/cheats/`
    *   Platinum: `sdmc:/3ds/sinjoh/cheats/`
2.  Copy `cheats.txt` into it, and the `.lua` files you want.
3.  In `cheats.txt`, change `off` to `on` for each cheat you want.
4.  Start the game. The file is read once, at the start.

If you turn on `menu`, you can change the rest while you play, settings included.

There are two kinds of cheat, and one file turns on both:

*   **Switches** are built into the game. They need no other file.
*   **Scripts** are `.lua` files. `NAME = on` needs `NAME.lua` in the same
    folder.

## Changing settings in the game

Press SELECT and choose Cheats. A turns a cheat on or off. If the cheat has
settings, A opens them instead, and its first line turns it on or off.

*   Left and Right change a setting. Hold one to go faster.
*   A on a number changes it digit by digit: Up and Down turn the digit, Left and
    Right pick another, A keeps the number and B puts the old one back.
*   Changes are saved to `cheats.txt` and count once you close the menu.

`custom_starters` and the randomizers' seeds are best set before a new game. The
menu only opens once you can walk around, so put those in `cheats.txt` first.

## Writing cheats.txt

```ini
# A line that starts with # is a note.
menu = on
level_cap = on
level_cap.limit = 30
```

*   `NAME = on` or `NAME = off` turns a cheat on or off. Other words are ignored,
    and so is a cheat with no line.
*   `NAME.SETTING = value` changes a script's setting. The cheat needs its own
    `on` line too. Leave a setting out to get its usual value.
*   If a name is there twice, the last line counts.
*   Order matters when two scripts change the same thing: the later one sees
    what the earlier one did. `exp_rate` and `level_cap` both change Exp.
    Points, so put the cap last.
*   If there is a `NAME.lua` with the name of a switch, the script runs instead.
*   The file can be 8 KB and list 96 cheats.

The [sample list](cheats.txt) has every cheat with its settings, all off.

## Switches

### Things you press

*   `menu`: SELECT opens a menu while you walk around. It turns cheats on and
    off, uses a Key Item, opens the PC boxes, and makes or puts back save
    backups. For a Pokemon in your party it shows IVs and EVs, renames it,
    teaches or forgets a move, and changes its nature or Ability. **Cheats you
    change here are written to `cheats.txt`**, so they stay that way. Your notes
    and settings are kept.
*   `fast_forward`: L and R together run the game at 2x, then 4x, then normally.
    Arrows in the corner show the speed. The music keeps its own.
*   `skip_scenes`: hold B to rush through a scene.
*   `battle_info`: SELECT shows stat changes, weather and screens, one page at a
    time, while the game asks what your Pokemon will do.

### Items

*   `repel_prompt`: when a Repel wears off, the game asks if you want to use
    another.
*   `use_another`: after a Potion, Rare Candy or other item from your bag works
    on a Pokemon, the game asks if you want to use another. Yes lets you choose
    a Pokemon, starting on the same one. It doesn't ask when you have none left,
    when the item had no effect, when the Pokemon evolves, or when a Rare Candy
    made it swap an old move for a new one. TMs, evolution stones and Sacred Ash
    never ask, and neither does an item used in battle.

### Getting around

*   `always_run`: run without holding B, and hold B to walk. You still need the
    Running Shoes.
*   `fast_walk`: walking and running are faster.
*   `bike_anywhere`: ride the Bicycle indoors too.
*   `fly_anywhere`: fly from places that don't allow it, like caves. You still
    need the move, or `hm_without_move`, and the Badge.
*   `light_caves`: dark caves are lit, as if you had used Flash.
*   `walk_through_walls`: walk through anything on foot. Doors and ledges still
    work, and the edge of the map still stops you. The game won't save where you
    couldn't get out again without the cheat. Save first: you can walk past
    parts of the story.
*   `hm_without_move`: HMs work without being taught, once you have the HM and
    its Badge.
*   `forget_hms`: HM moves can be forgotten like any other move.

### Less waiting

*   `fast_text`: a whole page of text prints at once.
*   `fast_hp_bars`: HP and Exp. bars move four times as fast.
*   `fast_heal`: the Pokemon Center's healing scene is shorter.
*   `no_low_hp_beep`: silences the low-HP alarm.

### Battles

*   `set_mode`: the "Set" battle style: no free switch after a foe faints.
*   `type_hints`: marks each move after its PP: ↑ super effective, → normal, ↓
    not very effective, × no effect. Only against species you have caught, and
    only by type, so an Ability can still surprise you.

### Your save

*   `save_backups`: the first time you save after starting the game, the old
    save is copied to `backups` next to it. The last five stay. You can also
    make one from the menu, at most one a minute, and those are never deleted.

## Scripts

Copy the `.lua` file, then turn it on. Settings show their usual value.

### Exp. Points and levels

*   `exp_all`: everyone in the party gains Exp. Points. `exp_all.percent = 50`
    is how much the ones that didn't fight get.
*   `exp_rate`: more or fewer Exp. Points. `exp_rate.percent = 200`; 100 is the
    game's own amount.
*   `level_cap`: your Pokemon stop at a level, Rare Candies included.
    `level_cap.limit = 50`
*   `leader_cap`: they stop at the level of the next Gym Leader's strongest
    Pokemon. `leader_cap.extra = 0` adds levels to that.
*   `ev_rate`: more, fewer or no effort values. `ev_rate.percent = 200`

### Wild Pokemon

*   `infinite_repel`: weaker wild Pokemon stay away, as if a Repel never ended.
*   `no_encounters`: no wild Pokemon at all. `no_encounters.only = walking` or
    `surfing` limits it to one.
*   `shiny_odds`: `shiny_odds.one_in = 512`. The game's own odds are 8192.
*   `sure_catch`: every ball catches.
*   `sure_bite`: something bites every time you fish.
*   `sure_escape`: running always works, unless something holds you there.
*   `guests`: Pokemon from another version turn up in the grass.
    `guests.one_in = 10`
*   `event_pokemon`: event Pokemon turn up in the grass, very rarely.
    `event_pokemon.one_in = 300`, `event_pokemon.badges = 8`
*   `find_roamers`: roaming Pokemon you have set free come to your route.
*   `pick_swarm`: choose the swarm on days that have one.
    `pick_swarm.number = 1`

### Your Pokemon

*   `good_ivs`: new Pokemon have good IVs. `good_ivs.at_least = 31`,
    `good_ivs.trainers = off`. Ones you own stay as they are.
*   `trade_evolutions`: Pokemon that evolve by trading grow a level instead.
    `trade_evolutions.level = 36`. The held item is still needed.
*   `any_tm`: every Pokemon can learn every TM. `any_tm.hms = on`
*   `friendship`: Pokemon like you faster. `friendship.percent = 300`
*   `fast_eggs`: Eggs hatch sooner. `fast_eggs.steps = 25`; the game counts 255.
*   `must_nickname`: every Pokemon you catch gets a name.
*   `obedience`: traded Pokemon always listen.

### Items and money

*   `reusable_tms`: TMs last. `endless_items`: so does everything else you use.
*   `shop_sale`: `shop_sale.percent = 50` of the usual price.
*   `prize_money`: `prize_money.percent = 200`
*   `coin_rate`: more Coins from the Game Corner. `coin_rate.percent = 300`
*   `berry_rate`: berries grow sooner. `berry_rate.percent = 25` of the usual
    time.
*   `safari_balls`: `safari_balls.count = 99`

### Battle rules

*   `sure_hit`: your moves never miss. `sure_effects`: their side effects always
    happen. `endless_pp`: they use no PP.
*   `damage_scale`: `damage_scale.dealt = 100` and `damage_scale.taken = 100`,
    in percent.
*   `no_battle_items`: no medicine in battle. Balls still work.
*   `sleep_clause`: nobody can put a second Pokemon to sleep.
*   `inverse_battles`: the type chart turned around.
*   `modern_moves`: moves as strong as later games made them.

### Trainers

*   `tougher_trainers`: `tougher_trainers.percent = 120` of the usual level.
    `tougher_trainers.allies = on` includes your partners.
*   `smarter_trainers`: they think before they act.
    `smarter_trainers.items = on` gives their Pokemon berries,
    `smarter_trainers.medicine = off` a Full Restore.
*   `rematches`: trainers you have beaten battle you again.

### Random games

*   `random_species`: every species is swapped for another.
    `random_species.seed = 1`, `random_species.trainers = on`
*   `random_items`: items lying around are swapped. `random_items.seed = 1`,
    `random_items.gifts = off`. Key Items and HMs never are, so you can always
    finish the game.
*   `random_moves`: moves learned by level are swapped. `random_moves.seed = 1`
*   `custom_starters`: `custom_starters.first = 133`, `second = 147` and
    `third = 246`, by National Pokedex number.

A seed always gives the same swaps, also after a restart. Change it for a new
game, not in the middle of one.

### The world

*   `weather`: the same everywhere. `weather.sky = clear`, or `rain`, `snow`,
    `hail`, `sandstorm`, `fog`. Dark caves stay dark.
*   `time_of_day`: always the same hour. `time_of_day.hour = 21`
*   `no_badges`: cut, Surf, Fly and the rest work without their Badges.
*   `shortcuts`: L and R do something while you walk. `shortcuts.l = bicycle`
    and `shortcuts.r = repel` take a Key Item's name, `heal` or `repel`. With
    the game's L=A option on, L stays A and only R works.
*   `auto_save`: saves after a door, once you have walked
    `auto_save.steps = 300`. It is the game's one save, so turn on
    `save_backups` too.

### Nuzlocke

`nuzlocke` starts once you own a Poke Ball. Only the first wild Pokemon in each
area may be caught. One that faints goes to the PC at the next door, unless
nobody else could fight. All of these are `on` unless you turn them off:

*   `nuzlocke.dupes`: families you already had don't count.
*   `nuzlocke.shinies`: shiny Pokemon may always be caught.
*   `nuzlocke.nicknames`: everyone gets a name.
*   `nuzlocke.set_mode`: turns `set_mode` on.

With `menu` on, the menu shows which areas are used up and who has died. For a
harder game, add `no_battle_items` and `leader_cap`.

## What cheats can and can't do

### Playing with others

*   Cheats pause during link battles, Battle Frontier battles and recorded
    battles, and start again afterwards.
*   **They don't pause anywhere else.** They still run while you trade or walk
    around the Battle Frontier, and a Pokemon you caught or edited with them goes
    along into a trade or a link battle.

### Your save

*   What you do with a cheat on is saved like anything else. A Pokemon caught
    with `sure_catch` stays caught, and one you edited in the menu stays edited.
*   Turning a cheat off doesn't undo what it did.
*   Randomizers change what you meet and find from then on, not what you already
    have. Changing the seed halfway changes the rest of the game.

### The menu

*   It opens only while you walk around, not in battle or before a new game
    lets you walk.
*   It edits Pokemon in your party, not in the PC. It can change the name, moves,
    nature and Ability. It can't change the species, level or shininess, and it
    only shows IVs and EVs.
*   It only teaches moves the Pokemon could relearn.
*   Key Items lists the ones you have. It doesn't give you any.
*   The PC boxes stay closed in places like the Safari Zone, Pal Park and the
    Battle Frontier.

### What isn't there

*   The Fairy type and a DexNav.
*   New Pokemon, moves, items, maps or story. Cheats change the numbers and rules
    of what the game already has.
*   Codes from cheat devices, like Action Replay. They don't work here.

A script can only change what the game asks scripts about. The
[scripting guide](SCRIPTING.md) lists all of it.

<a id="differences-between-the-games"></a>

## Differences between the games

Every switch and every shipped script loads in all three games. What some of
them do depends on the game:

| Cheat | HeartGold and SoulSilver | Platinum |
| --- | --- | --- |
| `leader_cap` | 16 Badges, then level 100 | 8 Badges, then the Champion's level |
| `event_pokemon` | 8 Badges: all of Johto's | 8 Badges: all of Sinnoh's |
| `pick_swarm` | 1 to 20 | 1 to 22 |
| `find_roamers` | Raikou, Entei, Latias, Latios | Mesprit, Cresselia, Darkrai and the three Kanto birds |
| `guests` | the other version's Pokemon | Pokemon from Diamond, Pearl and others |
| `coin_rate` | each Voltorb Flip win | what you won in one visit to the slots |
| `safari_balls` | the Safari Zone | the Great Marsh |
| `berry_rate` | berry pots | berry patches |
| `custom_starters` | Chikorita, Cyndaquil, Totodile | Turtwig, Chimchar, Piplup |

*   In Platinum the story still remembers which of the three you picked, so your
    rival has the usual partner, not one that suits your own starter.
*   `hm_without_move` puts Fly in the party menu. In Platinum, Defog too.
*   Seeds don't carry over: the same `random_items.seed` gives other items in
    another game.

## If a cheat does nothing

1.  Check that the line says `on` and the name matches the `.lua` file.
2.  Check that you edited the right folder: `kohjoh` or `sinjoh`.
3.  Look in the port's `logs` folder. The log lists every cheat that is on, and
    says why a script was turned off.
