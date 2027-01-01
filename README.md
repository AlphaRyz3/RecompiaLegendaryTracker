# Recompia Legendary Tracker

A mod for Pokémon Pokopia on Recompia. It tells you **when a legendary Pokémon will be on a Dream Island, before you fly there**, in a small panel over the game.

> [!NOTE]
> This project is AI-assisted: the reverse engineering, the math behind the predictions and the code were done with an AI tool. See [AI assistance](#ai-assistance).

**Game version 3.0.0 only**, the one Recompia 0.28.8 uses. Tested on Windows; the Linux and macOS versions are built from the same code but nobody has tried them yet.

## Install

1. In the launcher, open **Mods** and install **Legendary Tracker** from the list. Or download `legendary_tracker-<version>.pkmod` from the [latest release](https://github.com/AlphaRyz3/RecompiaLegendaryTracker/releases/latest) and put it in Recompia's `mods` folder.
2. Allow the mod's code when the launcher asks.
3. Start the game and load your save.
4. In the game's **Settings > Mods**, tick the dolls you own.

## How to find a legendary

The game picks each Dream Island from a hidden number, the _seed_. **You get a new seed every time you change area** or load your save, and each flight moves it on by one step. So you don't have to fly and hope: change area until the panel shows a legendary a few flights away.

**1. Look at the panel.** Here the seed is bad: Cresselia only shows up on flight 36.

![The panel says that Cresselia is only on flight 36](https://raw.githubusercontent.com/AlphaRyz3/RecompiaLegendaryTracker/main/docs/1-bad-seed.jpg)

**2. Go to another area.** The quickest way is the main menu, then return home, then your house in the other area.

![The game asks to confirm the trip to the other area](https://raw.githubusercontent.com/AlphaRyz3/RecompiaLegendaryTracker/main/docs/2-change-area.jpg)

**3. Check again.** The new seed is good: one flight with any doll, then the Butterfree one. If it is not, change area again.

![The panel says to take one flight, then fly with Butterfree](https://raw.githubusercontent.com/AlphaRyz3/RecompiaLegendaryTracker/main/docs/3-new-seed.jpg)

**4. Fly.** From now on, stay in that area and don't close the game, or the seed changes. The legendary is in the deepest room of the cave.

**If you don't skip time**, you have one trip a day, so change area until the panel says FLY NOW before you use it. Or, when the panel asks for one flight first, take today's trip with any doll, stay in that area with the game open until the daily reset, then fly with the right doll.

## Use

Press **F7** to switch between the full panel, one line and hidden.

![The one-line view](https://raw.githubusercontent.com/AlphaRyz3/RecompiaLegendaryTracker/main/docs/one-line.jpg)

The settings are in the launcher's **Mods** page and in the game's **Settings > Mods**, and change at once while you play:

- **Show the overlay**: turn it off when you don't need the mod. Nothing is drawn or calculated until you turn it on again.
- **Hide the legendaries you already own**: the panel lists only the ones you still miss.
- The key, the corner of the screen, how fast it calculates and which dolls you own.

![The mod's settings in the game](https://raw.githubusercontent.com/AlphaRyz3/RecompiaLegendaryTracker/main/docs/settings.jpg)

| What it says                                        | What to do                                                    |
| --------------------------------------------------- | ------------------------------------------------------------- |
| FLY NOW WITH THE STARMIE DOLL                       | Fly with that doll: the legendary is on that island           |
| Take 2 flights with any doll, then fly with STARMIE | Two flights with whatever doll you like, then the Starmie one |
| Cresselia only on flight 12: better change area     | Nothing close enough: go to another area and back             |

## Co-op

On a co-op server the mod makes no predictions, and the panel says so. There the server picks the island with its own seed, and the players' games only get that seed after they land. Use the mod in your solo world.

## How it works

The seed comes from the game's clock at the moment you load the save or arrive in an area. After that only flights change it, whatever doll you use: the day does not matter.

- The mod reads the game's memory through [Modtopia](https://github.com/Dittobyte/modtopia) and works on a private copy. It never writes to the game or to your save, and it does not use the internet.
- A small ARM64 interpreter in the mod runs the game's own generator on that copy, one flight after another, using a little of each frame. If something goes wrong the calculation stops, not the game.
- Everything else (settings, keys, drawing, the clock) is Modtopia's, so the code is the same on every system.

| Legendary | Doll       | Needs                        |
| --------- | ---------- | ---------------------------- |
| Suicune   | Eevee      | the story of area 1 finished |
| Raikou    | Pikachu    | the story of area 4 started  |
| Entei     | Arcanine   | the story of area 4 started  |
| Mewtwo    | Dragonite  | more of the story of area 4  |
| Phione    | Starmie    |                              |
| Cresselia | Butterfree |                              |

"Own it" says **yes** only if the Pokémon lives with you. **Only seen** means you just met it in a story event.

So far it has been tested with one save file.

## Report a problem

If the calculation stops, or the panel says that the Pokémon do NOT match the prediction:

1. Stay where it happens and open the game's **Settings > Mods**.
2. Press **Save a report for the author**.
3. Open an [issue](https://github.com/AlphaRyz3/RecompiaLegendaryTracker/issues) and attach `config/legendary_tracker/report.txt`, from Recompia's folder.

It is a short text file, so you can read it before you send it. It has the version, the area, the seed, what the mod worked out and what went wrong. Of your save it has only what concerns the legendaries: which ones you own and which ones your story has unlocked. There are no names and no account, and I don't need your save file. The mod sends nothing by itself.

## Build

Python 3.11 or newer, on any system:

```
pip install ziglang==0.17.1
python build.py
```

| File                      | What                                                           |
| ------------------------- | -------------------------------------------------------------- |
| `src/mod.c`               | what the player sees, and when to calculate                    |
| `src/islands.c`           | one flight: which functions of the game to run, in which order |
| `src/arm.c`, `src/simd.c` | the ARM64 interpreter                                          |
| `src/report.c`            | the report for bug reports                                     |
| `sdk/`                    | the Modtopia header (MIT)                                      |

## AI assistance

I made this mod with [Claude Code](https://claude.com/claude-code), Anthropic's coding assistant.

- **Claude Code** did the reverse engineering: the areas of memory involved, how the seed is calculated and the math behind the predictions. It also wrote the code and ran the automatic comparisons below.
- **I** had the idea, did the research in the game, decided how the mod should work and look, and did the tests in the real game.

AI-written code can be wrong in ways that look right, so the results were compared with something independent:

- The interpreter gave the same results as the Unicorn emulator on all the game's code, about 1.3 million different instructions.
- 75 flights worked out by the mod matched an earlier version built on Unicorn. That version had predicted a Phione on the third flight, and it was there.
- The same 341 flights, worked out from four different areas, gave the same islands.

The mod runs code on your PC, so read the source before you allow it. If you find a mistake, please open an issue.

## License

[MIT](LICENSE), © 2026 AlphaRyz3. If you reuse the mod or its code, keep that notice.

Unofficial fan tool, not affiliated with Nintendo, The Pokémon Company or Recompia. It contains no game files.
