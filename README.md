# XBE Recomp Linux Launcher

A native Linux launcher for [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) ports, which are Windows programs. It installs a port, gets the GE-Proton the player wants, and starts the game with it. Steam is not needed.

It holds nothing about any one game. Each port brings it in with a small `game.ini`, gives it its own look with a `theme.ini`, and ships its own Linux download. The code is the same for all of them.

## What the player sees

- **GE-Proton version**: *Latest* (the default, which follows new releases), the last 10 releases, and **Show older versions** for the rest. Versions already in Steam's `compatibilitytools.d` are used from there.
- **Install folder**: anywhere the player likes. A folder with other things in it gets one inside for the game. An installed game is moved, saves and all.
- **Desktop shortcut**: starts the game without the launcher's window or Steam, from the desktop and the menu. It uses the GE-Proton that is there and downloads nothing.
- **Uninstall**: takes the port and its Wine prefix away: what the launcher put in the folder (`launcher-files.txt` there lists it) and what the port makes. Saves, settings, the game's files and the player's own textures and music stay for the next time, and so does anything else in the folder. GE-Proton stays too, as other ports use it.
- **Steam** page. **Add to Steam** puts the game in the Steam library, for Game Mode. Under **Steam starts** the player chooses what it opens: **The game** at once (the default, and the same as the shortcut), or **This launcher** first. A port can make its own artwork. With a [SteamGridDB](https://www.steamgriddb.com) key, it gets artwork too. Steam has to be restarted to see it. **Remove from Steam** takes the game out again, with the pictures the launcher put there.
- **Install**, **Play**, **Update**, and a **Log** page. A controller works all of it.

The window steps aside while the game runs, and comes back with the log if the game fails. What Proton leaves running is ended after the game, so that it can be played again. A game that is still running, from another launcher or because it never ended, can be closed from the window.

The launcher needs SDL2, curl, tar and Python 3, and `bsdtar` or `unzip` if there is one. To choose a folder with a dialog it needs `kdialog` or `zenity`.

## Adding it to a port

The port's repository gets a folder, `linux`, with two files. None of the launcher's code is copied, so a fix here reaches every port. [`examples`](examples) has both files for Gunvalkyrie and Links 2004.

**1. `linux/game.ini`**: what the port is.

| Key | |
|---|---|
| `name`, `id` | The game's name, and a short name for its folder |
| `exe` | The port's executable in its zip |
| `repo`, `asset` | The GitHub repository and the name of the Windows zip in its releases, with `*` for a version in it: `Game-XBERecomp*.zip` |
| `prerelease` | `1`: pre-releases count as releases |
| `steamgriddb` | The game's number on SteamGridDB, from its page's address. Left out, it is looked up by `name`, which has to match exactly |
| `steam_art` | A folder beside `game.ini` with a `make.py`, which makes the Steam artwork on the player's PC, from their own copy of the game. Nobody needs a key then; a player who saves one gets SteamGridDB's instead, and the port's where it has none. It is run as `python3 -I make.py OUT PORT PREFIX` (where the pictures go, the folder the port is in, its Wine prefix; then names, such as `icon`, if only some are wanted) and leaves `portrait.png`, `wide.png`, `hero.png`, `logo.png` and `icon.png`. It ends with 3 if it finds no game |
| `keep` | Files in the zip that an update leaves alone once they exist |
| `env` | `KEY=VALUE` for the game; can be repeated. Steam's launch options win over it |

**2. `linux/theme.ini`**: how it looks. Every line is optional.

| Key | |
|---|---|
| `text`, `dim`, `accent`, `good`, `bad` | Colours of the words, as `#rrggbb` or `#rrggbbaa`. `accent` is for headings and what is picked |
| `background`, `panel`, `border` | The window, the list and log, and the lines around things |
| `button`, `button_hover`, `button_active`, `button_text`, `button_text_active` | The buttons and tabs |
| `rounding` | How round the buttons' corners are, in pixels |
| `icon` | A square PNG: the window's icon, and the shortcut's when the port makes none |
| `font`, `font_size` | A `.ttf` or `.otf`, and its size in pixels (20). With an image, in the image's pixels: the letters grow with the window |
| `row_height` | How high a row is, in sizes of the font (1.7) |
| `capitals` | `1`: the words on buttons and tabs in capitals |
| `image` | A PNG or JPEG that the window is drawn over. It is fitted to the window |
| `title`, `tabs`, `list`, `main`, `status` | With an image, where each part goes on it: `left top width height`, in the image's pixels. `title = none` when the image has the name on it |
| `button_image`, `button_image_lit` | Buttons and tabs, and the one a click or A would press |
| `bar_image`, `bar_image_lit` | The progress bar, empty and full |
| `lamp_image`, `lamp_image_lit` | The versions in the list, and the one picked |
| `field_image` | What a line to type in is drawn over |
| `needle_image`, `gauge` | A gauge's needle pointing right, the pin in the middle of its picture, and where on the image it turns (a square). It shows how much of a download is done, and stands at full once the port is installed |

The buttons', the bar's and the fields' pictures are fitted to any length: their ends, each as wide as the picture is high, keep their shape.

The font and pictures can be elsewhere in the port's repository, such as `../fonts/Eden Mills Bd.otf`: packing copies them.

The download has the launcher and a folder, `data`, with all the rest. [Gunvalkyrie's](https://github.com/cgpartlow/Gunvalkyrie-XBERecomp/tree/main/linux) theme uses all of this.

**3. The download.** This workflow in the port's repository, `.github/workflows/linux.yml`, makes `<Game>-XBERecomp-Linux-Proton.tar.gz` and attaches it to each release as it is published:

```yaml
name: linux
on:
  release: { types: [published] }
  workflow_dispatch:
permissions: { contents: write }
jobs:
  package:
    uses: cgpartlow/xbe-recomp-linux-launcher/.github/workflows/package.yml@main
```

A public repository can only call it once this one is public too. To make the download by hand on Linux, build the launcher and run `./package.sh path/to/linux`.

**Trying a look** without packing: `XBE_LAUNCHER_GAME=path/to/linux/game.ini build/launcher`.

Keep the Linux download a `.tar.gz`: a port's own updater may take any `.zip` in the release for the Windows one.

To ship a download that needs no second one for the port itself, put the port's zip beside the launcher, under a name that fits `asset`. It is used when GitHub can't be reached.

## Where things go

In `~/.local/share/xbe-recomp` (or under `$XDG_DATA_HOME`):

| | |
|---|---|
| `proton/`, `umu/` | GE-Proton versions and [umu](https://github.com/Open-Wine-Components/umu-launcher), shared by every port. umu runs Proton without Steam; the system's own is used if it has one |
| `games/<id>/game` | The port, with its settings and saves, unless the player chose another folder |
| `games/<id>/prefix` | Its Wine prefix |
| `games/<id>/launcher` | The copy of the launcher that Steam and the shortcut start; `start` in it goes straight into the game. A newer download brings it up to date when it is opened |
| `steamgriddb.conf` | The player's SteamGridDB key, readable by them alone, for every port |
| `games/<id>/launcher.log` | The log of that copy's last run. The launcher the player unpacked has its log beside it |

**SteamGridDB** needs a key for every request. Each player gives their own free one: a key in this repository or in a download would be public. Artwork the player set in Steam is never replaced: `games/<id>/art` has a copy of each picture the launcher put there, and it only replaces those.

**Steam's list** (`shortcuts.vdf`) is kept as `shortcuts.vdf.bak` before it is changed. The account that used Steam last gets the game. Steam as a Flatpak is not supported.

The launcher has nothing to do with the player's game files: the port finds and checks them itself, in its `assets` folder or wherever it lets the player choose. Downloads are checked against the checksums their releases publish before they are installed.

## The code

| | |
|---|---|
| `src/jobs.c` | What it does: releases, installing, updating, starting the game. Nothing about the look |
| `src/main.c` | The window |
| `src/theme.c` | Reads `theme.ini` |
| `src/pad.h` | Moving around the window with a controller |
| `src/steam.c` | Steam's list of non-Steam games |
| `src/json.c`, `src/util.c` | GitHub's answers; files, the log, running programs |

## Building

`make` (needs a C compiler and SDL2's headers), then `make test`. The tests need Python 3 and use a stand-in for GitHub and Proton.

Without the window: `launcher [--proton latest|GE-ProtonX-Y] [--folder PATH] --refresh | --install | --play | --uninstall | --add-to-steam | --remove-from-steam | --steam-starts game|launcher | --create-shortcut | --remove-shortcut | --start`. `--start` is Steam's and the shortcut's: it plays with what is there, and shows a message if it can't.

## Credits

The window and controller code come from [Miggas's JSRF launcher](https://github.com/Miggas/JSRF-Recomp) (MIT). The window is drawn with [Nuklear](https://github.com/Immediate-Mode-UI/Nuklear), and reads images with [stb_image](https://github.com/nothings/stb).
