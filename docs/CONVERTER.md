# Persona 3 FES for PSP: converter

Makes the PSP version of Persona 3 FES (USA, SLUS-21621) from **your own** disc image: the program and its data folder. The result
contains the game: keep it for yourself. This package holds no game data and no finished program.

The Answer is included, but nobody has tested it on a PSP yet.

## You need
- a PSP-2000 or later (64 MB; the PSP-1000 is not supported) with custom firmware, or PPSSPP
- the disc image as `.iso` (CSO, CHD and 7z must be unpacked first). An undub image (Japanese voices), made from your own USA disc, works
  too: choose it as the disc image. Everything but voices, music and movies must be the original, or the converter stops. To change a
  game folder from one image to the other, choose the other image and press "Make what is missing"
- about 7 GB for the game folder and the temporary files together when both are on one disk (large files are shared, not copied);
  12 GB when they are on two disks; 2 GB for the compiler. The folder for temporary files may be deleted when all is done: a later run,
  also for another background, then unpacks the disc again
- Linux x86_64: Python 3.10 or newer with `numpy` and `Pillow`, `gcc` and `g++`, and `ffmpeg` with libx264; for the window also `tkinter`
- or Windows 10/11 x64: nothing else, see below

## Windows
Unpack the ZIP into a folder with a short path of plain English letters, for example `C:\p3psp`, and start `P3-Converter.exe`. It must
stay in that folder. Windows may warn about it, because the file is not signed: "More info", then "Run anyway". Its source is
`tools/launcher/launcher.c`; `start_windows.bat` does the same in plain text, if you would rather use that. The first
start downloads a portable Python (48 MB); later steps download the PSP compiler (105 MB, and 177 MB for its libraries), ffmpeg (119 MB),
a C compiler (77 MB) and PPSSPP (20 MB) when they need them. Every download is checked against a checksum in these scripts. Nothing is installed:
everything lies in `windows_python` here and in the folders for temporary files. For the terminal commands below write
`windows_python\python\python.exe` instead of `python3`.
The program comes out byte for byte the same as on Linux. Tested on a real Windows 10 (28 December 2026, with
`P3-Converter.exe` and with `start_windows.bat`) and with Wine 11.
The step `models` opens up to 8 windows of PPSSPP for about a minute and closes them again: leave them open.

## Use
Window: `python3 tools/convert_gui.py`, choose the image and an empty folder for the game, then press "Make what is missing". The
first time this also builds the program. The other two folders may stay empty.

Terminal:

    python3 tools/build_eboot.py --iso GAME.iso --out PROGRAM                      the program, a few minutes
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM          the game folder for a memory card
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --pc     the game folder for PPSSPP
    python3 tools/convert.py --out P3FESPSP --status                                  what is there

Copy `P3FESPSP` to `PSP/GAME/` on the memory card.

`build_eboot.py` downloads the PSP compiler (pspdev, 177 MB; on Windows see above) and the source of p3fes-decomp at one commit from GitHub and checks both.
With `--pspdev FOLDER` it uses a compiler you have; it must be GCC 15.2.0. A stopped run goes on where it was. A second run makes only
what is missing or old. Only one run at a time can use a folder for temporary files.

**A newer version of this converter**: unpack it over the old one and keep the folders beside it, then only the program is built. In a new
place it works too if you choose your old game folder; it then downloads the compiler again. The window says when the program was built
by another version; "Make what is missing" then offers to build it again. In the terminal run `build_eboot.py` again, then `convert.py`.

**Your saves**: the game uses the save screen of the PSP. Its saves lie in `PSP/SAVEDATA/P3FESPSP...`, like those of other games, up to 16 for
The Journey and 16 for The Answer; you see them in the PSP menu too. If you would rather have the save window of the game, take the tick
away in the converter's window, or use `--save-screen game`; its saves lie in `P3FESPSP/mc0`. The choice is a small file, `oldsave.txt`, in the
game folder: with it the game's window, without it the PSP's screen.
Saves from `mc0` are copied into the PSP's screen once, when it is first opened; `mc0` itself is never changed by that. The other way round
nothing is copied. Deleting `P3FESPSP` deletes `mc0` too: when you replace the folder on the card, copy `mc0` and `import.txt` to a safe place first
and back into the new folder afterwards. To update,
copy only the files that the converter names at its end ("New or changed, copy to ...") over the old ones.

**The picture**: as made, the 3D view is wider than on the PS2 and fills the screen, while the text, the portraits and the battle display keep their
shape; the panels of menus and shops are spread over the whole width. Films always fill the screen. `--screen 4x3` shows the game in 4:3 with black bars, `--screen stretch` the 4:3
picture stretched over the whole screen, `--screen wide` goes back. The choice is a small file in the game folder, `screen_4x3.txt` or
`screen_stretch.txt`; without them the picture is the wide one.

## Steps of convert.py
| step | makes | without it |
|---|---|---|
| program | `EBOOT.PBP` from `--program`, with the pictures and music of the PSP menu made from your disc | nothing starts |
| data | `hybdata.bin`, `hybstr.bin` | nothing starts |
| index | `p3files.idx` | nothing starts |
| disc | `disc/*.CVM`, or the image with `--pc` | nothing starts |
| sound | `SOUND/` | no sound |
| sprites | `p3sprite.bin` | some large pictures are missing |
| staff | staff roll text | no staff roll text |
| movies | `movies/*.p4v`, `*.wav` | movies are left out |
| models | `skinpack.*` | each model is prepared at its first visit |

`models` is optional and needs a test build and, on Linux, PPSSPPHeadless (Windows: PPSSPP is downloaded). The window does this by itself.
In the terminal: add `--test-program` to `build_eboot.py` and
`--test-program PROGRAM/test_program` to `convert.py`.

## PSP menu: background, moving icon, music
The step `program` makes them from your disc: the logo and a moving icon, a background, and the title screen's music. This package holds
none of them. There are 16 backgrounds; the first one (`blue_moon`) is taken if you choose nothing:

    python3 tools/convert.py --iso GAME.iso --backgrounds                                    makes and lists them, all on one picture
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --background orpheus
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --background my_picture.jpg

In the window: "Background ...". A later choice only changes `EBOOT.PBP`. The PSP may show the old picture until
you leave the menu entry and come back.

**Music**: the title screen's song is taken if you choose nothing. In the window "Music ..." has 21 songs of your disc, "No music" and a sound
file of your own (MP3, WAV, FLAC ...), with a button to listen. In the terminal:

    python3 tools/convert.py --musics                                                                       lists the songs
    python3 tools/convert.py --iso GAME.iso --music mass_destruction --music-start 42 --listen              writes menu/listen.wav, nothing else
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --music mass_destruction --music-start 42
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --music my_song.mp3
    python3 tools/convert.py --iso GAME.iso --out P3FESPSP --program PROGRAM --music none

The menu plays about 17 seconds, then begins again: the PSP allows 500000 bytes for the moving icon and the music together.

The music needs `g++`: the ATRAC3 encoder [atracdenc](https://github.com/dcherednik/atracdenc) (Daniil Cherednik, LGPL 2.1) is downloaded
as source and built in the work folder. Pictures of the films need `ffmpeg`. Without them these parts are left out and named.

For files of your own give `build_eboot.py` a folder with `--xmb`: `ICON0.PNG` (144x80), `PIC0.PNG` (310x180), `PIC1.PNG` (480x272),
`ICON1.PMF` (moving icon) and `SND0.AT3` (music), the last two at most 500000 bytes together. These stay, only empty places are filled.

## Movies in PPSSPP
With the files of a PSP firmware 6.61 in its `PSP/NAND` folder, PPSSPP plays the movies as a PSP does. With an older firmware there they
stay black. Without one, some builds of PPSSPP 1.20.4 for Linux close at the first movie (a fault in PPSSPP, seen with a GCC build); leave
the `movies` folder out then.

## Licences and credits
- our own code: GNU GPL, version 3 or later, `LICENSE`, with an additional permission in `THIRD_PARTY.md`
- persona4-psp (MIT, `third_party/persona4-psp/LICENSE`, our changes in that folder too): renderer, sound, movie player and movie format
- p3fes-decomp (CC0): the game's source, downloaded by `build_eboot.py`
- the PSP compiler for Windows is a build by the persona4-psp project; ffmpeg for Windows by gyan.dev, w64devkit by Chris Wellons,
  portable Python by Astral,
  PPSSPP (GPL 2 or later) by Henrik Rydgård and contributors. They are downloaded from their own pages, not part of this package.
- PS2RC by SandstoneDev: this port began as one made with it, and its analysis of the game found the function addresses in
  `p3_fn_starts.txt`. No code of PS2RC is included.
  `tools/psmf.py` is our own code; the PSMF layout was worked out from files made by PS2RC's muxer and from its documentation.

```
Based on PS2RC by SandstoneDev
https://github.com/SandstoneDev/PS2RC
Community: https://discord.gg/wV8x46ZTDu
```

Every part with its licence: `THIRD_PARTY.md`. Thank you to everyone who worked on these projects.

Not affiliated with or endorsed by any of these projects, Sony Interactive Entertainment, or the game's publisher.
