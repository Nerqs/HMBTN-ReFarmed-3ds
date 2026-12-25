# Harvest Moon: Back to Nature on the New Nintendo 3DS / 2DS

*[Leia em português](README.pt-BR.md)*

An unofficial, native port of *Harvest Moon: Back to Nature* (PlayStation, USA, SLUS-01115) to the
**New Nintendo 3DS and New 2DS**. The game's own program is translated to C by static recompilation and
compiled for the console: no emulator runs the game, and the bottom screen becomes part of it.

> **No game files are in this repository.** You build the port on your computer from **your own copy**
> of the game. See [Legal](#legal).

| Rucksack and tools | Who is where in town | Your fields |
|---|---|---|
| ![The farm on the top screen, the tools and the rucksack on the bottom one](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/bag.png) | ![The town map with the villagers on the bottom screen](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/map.png) | ![What needs water and what is ripe, crop by crop](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/fields.png) |

| The farm's map, below | Animals | Villagers |
|---|---|---|
| ![The game's farm map on the bottom screen, with a Back button](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/farm-map.png) | ![A dog's affection, health and what it needs today](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/animals.png) | ![Hearts, birthdays, today's talk and gift](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/people.png) |

| Gifts they like | Farm and coming days | Options | Save states |
|---|---|---|---|
| ![The tastes found so far, with the items' pictures](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/tastes.png) | ![Stamina, money, festivals and birthdays ahead](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/farm.png) | ![The Comfort options](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/options.png) | ![Four save state slots](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/states.png) |

Pictures from the Azahar emulator. They are kept in the
[readme-media](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/tag/readme-media) release, not in the code.

## What is new compared with the original game

### The second screen

The bottom screen is always on, with the date, the time and your money at the top. Tap the
tabs at the bottom, or press START to pause and flip through them with L and R.

- **Rucksack and tools.** The game's own pictures of everything you carry. Tap a tool to put it in your
  hand: no more opening the menu to switch. Each tool shows how far it is towards the blacksmith's next
  upgrade, the watering can its water, and the basket how much it holds.
- **Two tools at once.** One on Y, as in the original, and a second one on X. In the pause, choose them
  with Y and X on the rucksack page.
- **Map.** The town with each villager's face where they are right now. SELECT pauses straight onto it.
- **Animals.** Which of them still need care today (talk, brush, milk, shear, feed), affection, health,
  wool, a calf on the way, and how many days of fodder and feed are left in store.
- **Fields.** Your field at a glance: how many plots need water and how many are ripe, with the count of
  each crop. *See map* opens the game's own farm map on the bottom screen, and *Back* returns to the pause.
- **Villagers.** Hearts, birthday, where they are, and whether you talked and gave a gift today. Tap one
  to see the tastes you found: each gift shows what they think of it.
- **Farm.** Power Berries, stamina and fatigue, money, lumber and the other stocks, the fish in the pond,
  and the coming days: festivals and birthdays. Tap a birthday to open that villager. *Notebook* opens the
  game's original menu.
- **Chest, cabinet and fridge.** Their menus open on the bottom screen: tap an item, choose how many and
  move it. The buttons work as before.
- **Names and birthday.** A touch keyboard when the game asks for a name, and a calendar with its four
  seasons to pick your birthday.
- **Options**, behind the gear, also on the title screen (below).
- **Save states**: four slots in Options > States. A second tap confirms, so nothing is lost by
  accident. Memory card saves stay as they are.

### The top screen

- **Widescreen**, 400×240, drawn by the console's graphics chip (PICA200).
- **Better 3D:** steady scenery, without the PlayStation's wobble, and smoother colours.
- **Smooth motion:** the camera and the scenery move at 60 pictures a second, with the game at full speed.
- **Horse and dog races** fill the whole screen, without stretching.

### Options

Every change from the original is an option you can turn on or off. Those that change what is in your
save ask first and keep a copy of your memory card. Most of them come from
[HMBTN-ReFarmed](https://github.com/d4rksp4rt4n/HMBTN-ReFarmed).

<details>
<summary><b>Comfort</b>: 27 options</summary>

| Option | What it does |
|---|---|
| Better 3D | Steady scenery, no wobble, smoother colours |
| Smooth motion | The camera and the scenery move smoothly, at 60 pictures a second |
| Sharper picture | Clear far scenery. Turned off, edges shake less but far away it is softer |
| Fill the edges | Ground instead of black where the wide view goes past the end of a place |
| Swap A and B | A confirms and B cancels, in text too |
| Text speed | 1x is the original. Tap to go up to 4x |
| Sound volume | 1x is the original, up to 4x. Starts at 2x |
| Quick windows | Instant menus and faster doors |
| Save without asking | Always uses memory card 1 |
| Fast memory card | Less waiting when saving and loading |
| Faster loading | Less time on Now Loading and at doors |
| Fast disc | Reads the disc faster when loading |
| Speed up scenes | Hold START during a scene |
| Empty bag doesn't stop you | R and ZR don't stop you on an empty bag |
| 24-hour clock | 14:30 instead of PM 2:30 |
| Birthdays | Marked on the calendar in your house |
| Friendship page | The town's hearts, in the START menu |
| Animal reminders | Shows the care still needed today |
| Mail reminder | An envelope over the mailbox |
| TV reminder | TV shopping on Saturdays |
| Egg quality | A letter on the picture: N, G or E |
| Easier doors | They open even if you're off-centre |
| Easier eggs | Picks up the egg without lining up |
| Refuse a pointless gift | Only when friendship wouldn't change |
| Bigger shipping bin | Items thrown near the bin go in too |
| Sprite's chair | Fixes the cut-off foot at the Sprites' |
| Random names | SELECT suggests a name when naming |

</details>

<details>
<summary><b>Game</b>: 18 options</summary>

| Option | What it does |
|---|---|
| Stack in the rucksack | 99 per slot. Unstack before turning off |
| Choose the amount | With the one above: how many to move |
| Open the shipping bin | Take back what you put in today |
| Buy in bulk | The shop asks how many you want |
| Walk through crops | You can reach the middle of a 3x3 |
| Run past animals | Running, cows and sheep don't block you |
| Bell calls them all | All leave the barn, or all go back in |
| No wild dog | It won't attack the animals at night |
| Cabinet from the start | The first house's boxes become a cabinet |
| Sturdy greenhouse | Storms don't break the greenhouse |
| Bigger greenhouse | 12 more rows of plots |
| Big fridge | Sold on TV: 64 more slots |
| Choose what's built | You pick the order with the carpenter |
| Hire the Sprites | Paid, for a week or 30 days |
| Clothes shop | Anna sells overalls in 10 colours |
| Closer horse races | The horses of the Spring 18 race are more alike and have good and bad days, so the favorite wins less often. Odds and prizes stay. Off by default |
| Easier fishing | A sound at the bite, more time to reel in, shorter waits and less junk. Off by default |
| Whole mine floor | Edges and around the ladder give ore too. Off by default |

</details>

<details>
<summary><b>Cheats</b>: 6 options</summary>

| Option | What it does |
|---|---|
| Endless stamina | You never get tired or faint |
| Stop the clock | The day only passes when you sleep |
| Bigger rucksack | Eight slots. Kept in the save |
| Materials maxed out | Lumber, fodder, feed: 999. In the save |
| Trained tools | Highest level. Kept in the save |
| Start with 100,000 G | On entering the farm. Kept in the save |

</details>

**System** turns all of them off at once and shows a speed meter.

### And also

- **Languages.** The game's text in English or, optionally, in Brazilian Portuguese (GabriPires' fan
  translation, downloaded when you build). The bottom screen follows: Portuguese with the Portuguese game,
  English otherwise. [Adding a language](#translating-the-bottom-screen) takes one text file.
- **HOME Menu** title with its own icon and banner (optional), besides the Homebrew Launcher.
- Saves are ordinary PlayStation memory card files, which also work in emulators.

## What you need

- A hacked **New 3DS, New 3DS XL, New 2DS XL** with the Homebrew Launcher (Luma3DS, for example).
  The older models (3DS, 3DS XL, 2DS) were not tested and should be too slow.
- `dspfirm.cdc` in `/3ds/` on the SD card. Without it the game has **no sound**. In Luma3DS: open the
  Rosalina menu (L + Down + SELECT) > *Miscellaneous options* > *Dump DSP firmware*.
- Your own **USA disc image** (SLUS-01115) as `.cue` + `.bin`. Other versions don't work: the build
  checks the files and tells you. [Details](README-ReFarmed.md#bring-your-own-copy).
- A computer with about 2 GB free.

## Building on Windows

1. Install [Python 3.8 or newer](https://www.python.org/downloads/), ticking *Add python.exe to PATH*.
2. Install [devkitPro](https://github.com/devkitPro/installer/releases), ticking **3DS Development**.
   Keep the default folder, `C:\devkitPro`.
3. Download this repository (**Code > Download ZIP**, then extract it) or use `git clone`.
4. Copy your `.cue` and `.bin` into the `disc` folder.
5. Run, in that folder:

```
python build.py --3ds
```

For the game in Portuguese, add `--lang pt`. (`montar-3ds.bat` asks the same questions, in Portuguese.)

## Building on Linux

Install Python 3.8+ and [devkitPro pacman](https://devkitpro.org/wiki/devkitPro_pacman), then:

```
sudo dkp-pacman -S 3ds-dev
source /etc/profile.d/devkit-env.sh
python3 build.py --3ds
```

The Linux build of this port has not been tested yet.

## Installing on the console

The result is in `dist/3ds/`. On the SD card it goes like this:

```
/3ds/dspfirm.cdc
/3ds/hmbtn/hmbtn.3dsx
/3ds/hmbtn/texto-pt.dat      (only for the game in Portuguese)
/3ds/hmbtn/<your game>.cue
/3ds/hmbtn/<your game>.bin
```

With the SD card in the computer, the build can copy everything for you (replace `E:\` with the card's drive):

```
python build.py --3ds --sd E:\
```

Then open the **Homebrew Launcher** and choose *Harvest Moon BTN*. Saves go to `/3ds/hmbtn/saves/` and
save states to `/3ds/hmbtn/states/`: to update, replace only `hmbtn.3dsx` (and `texto-pt.dat`).

### On the HOME Menu (optional)

Add `--cia` and the build also makes an installer, so the game gets its own icon on the HOME Menu:

```
python build.py --3ds --cia
```

The first time, it downloads [makerom](https://github.com/3DSGuy/Project_CTR) and
[bannertool](https://github.com/carstene1ns/3ds-bannertool) into `deps/`. Then:

1. Copy `dist/3ds/hmbtn.cia` to `/cias/` on the SD card.
2. On the console, open **FBI**, go to *SD* > *cias* > `hmbtn.cia` and choose *Install CIA*.

The `/3ds/hmbtn/` folder is still needed: the installed game reads the disc, `texto-pt.dat`, the saves and
the options from there. `hmbtn.3dsx` keeps working from the Homebrew Launcher, with the same saves. To
update, install the new `.cia` over the old one.

The icon (the cow) and the banner are taken from your disc when you build; they are not in the repository.

## Controls

| Console | In the game (PlayStation) |
|---|---|
| D-Pad or Circle Pad | walk |
| B / A | ✕ / ○ (the *Swap A and B* option swaps them) |
| Y | □: use the tool |
| X | use the second tool |
| L, R / ZL, ZR | L1, R1 / L2, R2 |
| START | pause, with the pages on the bottom screen |
| SELECT | pause straight onto the map |
| Right stick (C-Stick) | scroll the list on the bottom screen |

In the pause, L and R change pages; on the rucksack page Y and X choose each button's tool.

## Translating the bottom screen

Its text is in [`3ds/lang/`](3ds/lang): `en.txt` (the reference, with every text) and `pt.txt`. To add a
language, copy `en.txt` to a file named with the language's code (`fr.txt`, `de.txt`...), translate the part
after each `=`, and build with

```
python build.py --3ds --ui fr
```

`--lang fr` picks it too, once the game itself has that translation. Keep each `%d` and `%s` where it is;
the build checks that, and shows any text you left out in English. Pull requests with new languages are
welcome.

## Common problems

- **No sound:** `dspfirm.cdc` is missing (see above).
- **The game can't find the disc:** the `.cue` and `.bin` must be in `/3ds/hmbtn/`, and the `.bin`'s name
  must be the one written inside the `.cue`.
- **It froze:** next time it starts there may be a `/3ds/hmbtn/freeze.log`. It helps to find the cause.

## Legal

A fan project, not affiliated with Natsume, Marvelous, Victor Interactive, Sony or Nintendo. The trademarks
and the game belong to their owners. You need your own copy.

**Don't share what you build.** `hmbtn.3dsx` and `hmbtn.cia` contain the game's translated code, and
`texto-pt.dat` and the disc image contain the game's data. Share only the address of this repository.

## Credits

- 3DS port: [Nerqs](https://github.com/Nerqs).
- Performance: [higorhgon](https://github.com/higorhgon), whose renderer and optimizations made the 60 fps camera
  possible (since 8.17).
- [HMBTN-ReFarmed](https://github.com/d4rksp4rt4n/HMBTN-ReFarmed), by d4rksp4rt4n (DarkSpartan): the base
  of this port, with its fixes, options and cheats. Its README is in [README-ReFarmed.md](README-ReFarmed.md).
- [HarvestMoonBTN-Recomp](https://github.com/GabrielBigardi/HarvestMoonBTN-Recomp), by Gabriel Bigardi:
  the original recompilation project.
- [Portuguese translation](https://github.com/GabriPires/traducao-hm-btn-ptbr), by GabriPires.
- [devkitPro](https://devkitpro.org), libctru and citro3d.

[MIT](LICENSE) licence, with the copyright notices of the projects it comes from. It covers the code in this
repository, not the game.

How the port works: [docs/3DS.md](docs/3DS.md).
