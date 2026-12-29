# XBE Recomp Linux Launcher

A native Linux launcher for [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) ports, which are Windows programs. It installs a port, gets the GE-Proton the player wants, and starts the game with it. Steam is not needed.

It holds nothing about any one game. Each port brings it in with a small `game.ini` and ships its own Linux download.

## What the player sees

- **GE-Proton version**: *Latest* (the default, which follows new releases), the last 10 releases, and **Show older versions** for the rest. Versions already in Steam's `compatibilitytools.d` are used from there.
- **Your copy of the game**: an `.iso`, or `default.xbe` in the folder of the extracted files. It is checked against the releases the port works with. It can also be dropped on the window or put beside the launcher.
- **Install**, **Play**, **Update**, and a **Log** page. A controller works all of it.

The window steps aside while the game runs, and comes back with the log if the game fails.

The launcher needs SDL2, curl, tar and Python 3, and `bsdtar` or `unzip` if there is one. To choose a file with a dialog it needs `kdialog` or `zenity`.

## Adding it to a port

1. Copy a file from [`examples`](examples) and fill it in:

   | Key | |
   |---|---|
   | `name`, `id` | The game's name, and a short name for its folder |
   | `exe` | The port's executable in its zip |
   | `repo`, `asset` | The GitHub repository and the name of the Windows zip in its releases, with `*` for a version in it: `Game-XBERecomp*.zip` |
   | `prerelease` | `1`: pre-releases count as releases |
   | `xbe`, `xbe_sha1` | The game program on the disc (`default.xbe` if left out), and the SHA-1s that work, separated by commas |
   | `xbe_help` | A line on which copy is needed |
   | `keep` | Files in the zip that an update leaves alone once they exist |
   | `env` | `KEY=VALUE` for the game; can be repeated. Steam's launch options win over it |

2. Run `./package.sh game.ini`. It makes `<Game>-XBERecomp-Linux.tar.gz`, to attach to the port's release beside the Windows zip.

Keep the Linux download a `.tar.gz`: a port's own updater may take any `.zip` in the release for the Windows one.

To ship a download that needs no second one for the port itself, put the port's zip beside the launcher, under a name that fits `asset`. It is used when GitHub can't be reached.

## Where things go

In `~/.local/share/xbe-recomp` (or under `$XDG_DATA_HOME`):

| | |
|---|---|
| `proton/`, `umu/` | GE-Proton versions and [umu](https://github.com/Open-Wine-Components/umu-launcher), shared by every port. umu runs Proton without Steam; the system's own is used if it has one |
| `games/<id>/game` | The port, with its settings and saves |
| `games/<id>/prefix` | Its Wine prefix |
| `games/<id>/launcher.log` | The last run's log |

The player's game files stay where they are: the port's `assets` folder gets links to them. Downloads are checked against the checksums their releases publish before they are installed.

## Building

`make` (needs a C compiler and SDL2's headers), then `make test`. The tests need Python 3 and use a stand-in for GitHub and Proton.

Without the window: `launcher [--proton latest|GE-ProtonX-Y] [--game FILE] --refresh | --install | --play`.

## Credits

The window and controller code come from [Miggas's JSRF launcher](https://github.com/Miggas/JSRF-Recomp) (MIT). The window is drawn with [Nuklear](https://github.com/Immediate-Mode-UI/Nuklear).
