# Persona 3 FES for PSP

Persona 3 FES running natively on the PSP, made by a converter from **your own** disc image. This is a native port, not an emulator.

> **Beta.** The Journey has been played on a real PSP, but this is a huge game: expect some bugs. **The Answer is untested.**

This repository and its downloads contain **no game data** and no finished game. You need your own copy of Persona 3 FES (USA, SLUS-21621).

**Download:** [the latest release](../../releases) (`p3-psp-convert.zip`), then follow the steps for [Windows](#windows) or [Linux](#linux).

| Ready to start | Finished | Menu music |
| --- | --- | --- |
| ![The converter before it starts](docs/images/start.png) | ![All steps done](docs/images/finished.png) | ![The list of menu music](docs/images/music.png) |

## What to expect

- **Bugs:** This is a huge game. The Journey was played on a real PSP and a small group of testers helped, but you should still expect some bugs.
- **The Answer is untested:** It is included, but nobody has tested it on a PSP yet. Please treat it as experimental and report what you find.
- **Performance:** Many areas, some Tartarus floors and many battles reach 30 FPS, but there are still drops, for example in some cutscenes and for a short time after changing floors. The graphics were not cut back to hide them.
- **Disc version:** Only the USA version (SLUS-21621) works. The converter stops with a "Wrong disc" message if you try another one. Modded disc images do not work, with one exception: undub images, see the next point.
- **Japanese voices:** If you have made an undub image (`.iso`) from your own USA disc, choose it as the disc image and you get the Japanese voices. Only voices, music and movies may differ from the original disc. Nothing for this is included here, so please don't ask for it.
- **Saves:** The game uses the PSP's own save screen by default. If you prefer the original PS2 save screen, you can switch to it with one tick box in the converter. With the PS2 save screen, your saves are inside the game folder (`mc0`), so back it up before you delete or replace the folder.
- **Picture:** The 3D view fills the PSP's wide screen, and text and portraits keep their shape. Menus and shops fill the screen too, without black sides; their panels are a little wider than on the PS2. Films are stretched over the whole screen. In the converter you can also choose 4:3 with black bars, or the stretched picture of the first version.
- **Controlling your party:** In a battle, open "Tactics" and give a party member the tactic "Direct Commands". From then on you choose each of their actions yourself. Any other tactic gives control back to them. **Turn on "Tactics Memory" in the game's Config menu** if you want to keep this after the battle. When it is off, the game sets everyone back to "Act Freely" after each battle. This is built in, so a modded disc image is not needed.
- **Your own XMB look:** Choose from 16 backgrounds and 21 songs, all made from your own disc image, or use your own picture and music.

## What you need

- A PSP-2000 or later with custom firmware (the PSP-1000 is not supported because it has less memory), or PPSSPP
- Your own Persona 3 FES (USA) disc image as an `.iso`. Unpack CSO, CHD or 7z files first.
- About 6 GB of free space on the memory card for the finished game folder
- About 9 GB of free disk space on your computer, or up to 14 GB if the game folder and the temporary files are on different drives
- An internet connection for the first run, because the converter downloads the tools it needs
- A 64-bit PC with Windows 10/11 (tested on Windows 10) or Linux

## How the converter works

1. It checks that your disc image is the right version.
2. It downloads the PSP compiler and the source code of the p3fes-decomp project, then builds the PSP program (`EBOOT.PBP`) on your computer.
3. It takes the game files from your disc image and converts the sound, movies and large pictures to formats the PSP can use.
4. It makes the XMB icon, background and music from your disc image.
5. It puts everything into one game folder that you copy to your memory card.

The whole process takes about 13 minutes on a fast computer, and longer on a slow one or with a slow connection. You can press "Stop" at any time, and the next run continues from there.

## Windows

1. Unpack the ZIP into a folder with a short, simple path, for example `C:\p3psp`.
2. Start `P3-Converter.exe` and leave it in that folder. If Windows shows a warning, that is because the file is not signed: click "More info", then "Run anyway". The source code of the EXE is in the ZIP. You can also use `start_windows.bat` instead.
3. The first start downloads a portable Python. Nothing is installed on your system.
4. Under "Disc image (.iso)", choose your ISO. Under "Game folder to make", choose an empty folder named `P3FESPSP`. You can leave the other two fields empty.
5. Optional: choose your XMB background and music with "Background ..." and "Music ...", choose the save screen with the tick box, and choose how the picture fills the screen.
6. Press "Make what is missing" and wait until it finishes. Near the end, several PPSSPP windows open for about a minute and close by themselves. Leave them open.

## Linux

1. Install Python 3.10 or newer with `numpy`, `Pillow` and `tkinter`, plus `gcc`, `g++` and `ffmpeg` (with libx264).
   - Arch: `sudo pacman -S python python-numpy python-pillow tk gcc ffmpeg`
   - Debian/Ubuntu: `sudo apt install python3 python3-numpy python3-pil python3-pil.imagetk python3-tk gcc g++ ffmpeg`
2. Unpack the ZIP and open a terminal in the `p3-psp-convert` folder.
3. Start the converter: `python3 tools/convert_gui.py`
4. Choose your ISO and an empty folder named `P3FESPSP`. You can leave the other two fields empty.
5. Optional: choose your XMB background, music, save screen and picture.
6. Press "Make what is missing" and wait until it finishes.

If `PPSSPPHeadless` is installed, the converter also prepares the character models in advance. Without it, the game prepares each model the first time it appears. If you prefer the terminal, the commands are in [docs/CONVERTER.md](docs/CONVERTER.md).

## Playing it

- **PSP:** Copy the `P3FESPSP` folder to `PSP/GAME/` on your memory card, then start the game from the XMB.
- **PPSSPP:** Tick "For PPSSPP on this computer" before you convert, then copy the `P3FESPSP` folder to `PSP/GAME/` in PPSSPP's memory stick folder. A folder made this way does not fit on a real memory card.

The finished folder contains the game, so please keep it for yourself. Please don't ask for the ISO or a finished game folder, and don't share them here.

## Reporting bugs

Open an [issue](../../issues/new/choose); the form asks for what is needed. **Never attach files of the game** (the ISO, `EBOOT.PBP` or anything else from the `P3FESPSP` folder except the logs and your own save).

## Credits and licences

- [persona4-psp](https://github.com/dreikk91/persona4-psp) (MIT): renderer, sound, movie player and movie format, with fixes from its fork [persona4-portable](https://github.com/MeMeNT0xMoRii/persona4-portable)
- [p3fes-decomp](https://github.com/Megami-Decomps/p3fes-decomp) (CC0): the game's source code, downloaded by the converter
- [atracdenc](https://github.com/dcherednik/atracdenc) by Daniil Cherednik (LGPL 2.1): encoder for the menu music, downloaded by the converter
- [Direct Commands](https://gamebanana.com/mods/426860) by Alexankitty, teolicht and TGE: the PS2 mod that our party control follows. Ours is written anew for the port; no code of the mod is included.
- PS2RC by SandstoneDev: this port began as one made with it, and its analysis found the function addresses. No code of PS2RC is included. `tools/psmf.py` is our own code; the PSMF layout was worked out from files made by PS2RC's muxer and from its documentation.

```
Based on PS2RC by SandstoneDev
https://github.com/SandstoneDev/PS2RC
Community: https://discord.gg/wV8x46ZTDu
```

**Thank you to everyone behind these projects:** the p3fes-decomp and persona4-psp contributors, MeMeNT0xMoRii, SandstoneDev, Daniil Cherednik, and the PSPDEV, FFmpeg and PPSSPP teams. This port would not exist without your work. Thank you to the testers, too!

The port was made by [Gokhawk](https://github.com/Gokhawk) with Claude, an AI by Anthropic. Our own code is under the [GNU GPL, version 3 or later](LICENSE), and the folder `third_party/persona4-psp` stays under the MIT licence; every part by others is listed in [THIRD_PARTY.md](THIRD_PARTY.md). All options and the terminal commands: [docs/CONVERTER.md](docs/CONVERTER.md)

This is an unofficial fan project. It is not affiliated with or endorsed by Atlus, Sega, Sony or any of the projects above. All rights to Persona 3 FES belong to their owners.
