# Play tests

These play kohjoh and sinjoh from start to finish the way a person would. Each
case puts a real save on a pretend SD card, boots the port in headless Lotus,
presses buttons, saves in the game, and then reads the save file to see what
happened. Nothing pokes the game's memory. If a case says you beat Whitney,
the badge is in the save.

## Running

```shell
python3 -B run.py --list
python3 -B run.py --jobs 8
python3 -B run.py 'hg/gym-*' pt/reload
```

`hg` is HeartGold, `ss` is SoulSilver and `pt` is Platinum. Most cases take
well under a minute. Cynthia takes over a minute, and longer on a busy machine.

Every run gets its own folder of results, with one folder per case: numbered
pictures, `log.txt`, `start.sav` and `end.sav`. The last picture is usually
the quickest way to see what went wrong. The exit code is 1 if anything
failed. Skipped cases do not count as failures, so read the last line.

## Setting up

Copy `local.example.toml` to `local.toml` and point it at your files. It needs:

1. Lotus, for `lotus-mcp`.
2. For each port, a built `.3dsx`, and the pack and manifest made from your
   own ROM.
3. `hgss-save` and its registry, from sav4hgss-cli.
4. savetool, the small PKHeX program in `savetool/`. Build it with the .NET 10
   SDK:

   ```shell
   dotnet publish savetool/SaveTool.csproj -c Release -r linux-x64 \
       --self-contained true -o savetool/dist
   ```

5. The folders that hold your saves.

Saves are not in the repository. `saves.toml` lists them by the SHA-256 of
their raw 512 KiB, so filenames don't matter, and `.dsv` and No$GBA files are
unpacked first. A case whose save is missing is skipped.

## Which saves are fair

A starting save has to be something a player could have. savetool refuses to
write one if PKHeX calls a party member illegal. Moving the player, setting
story flags, choosing who leads and turning on fast text are all fine. Raising
levels or inventing items to win a fight is not. If a team keeps losing, find
a better save or play better.

## Adding a case

Cases live in the `cases_*.py` files, and the plays they share are in
`steps.py`:

```python
case.add("pt/nurse", case.Start("pt-lucky-6", place=(6, 8, 6, 0)), steps.heal)
```

`Start` names the save and what to change in it; `case.py` describes each
field. `None` in its place means an empty card. A play raises an error through
`case.check` when the save is not what it should be. Check the save, not only
the picture: a nice picture of a lost battle is still a lost battle.

Some things will catch you out:

1. sav4hgss's story scenes only take HeartGold saves, so SoulSilver cases set
   flags instead.
2. Hide flags matter. If someone is already hidden when a script tries to
   remove them, the game asserts, and it looks just like a port bug.
3. `place` cannot set height. Byron stands on a platform, so his case walks in
   through the door and rides the lifts.
4. A console stops after 36,000 pictures without a reset, which is ten minutes
   of game time. A case that hits the limit is usually stuck, not slow.

## Not covered

Sound, the real console, frame rate, and anything that needs a second player.
A pass here means the game's logic and saves hold up in Lotus. It doesn't mean
it feels right in your hands.
