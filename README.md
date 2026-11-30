<p align="center">
    <img src="doc/FlipperMCE.png" alt="FlipperMCE Logo" width="20%">
</p>

# FlipperMCE Firmware

FlipperMCE is a *MemoryCard Emulator* that is heavily based on sd2psx by developer @xyzz (see [here](https://github.com/sd2psx)).

## Features

It has the following base feature set:

- **Card Restore**
- **Game ID**
- **Multiple CardSizes**
- **Game2Folder mapping**
- **Settings File**
- **Per Card Configs**


### Card Restore

If active, FlipperMCE will always boot to the last used card.

### Game ID

Many loaders implement a special protocol, that allows the cube to transmit the Game ID of the currently started game to an *MCE*. FlipperMCE supports this protocol (see *doc/mcp*) and will load or create a card for each trasmitted Game ID if configured so.

### Mulitple CardSizes

*FlipperMCE* support Card Sizes from 4 - 64 MBits.


## Game2Folder mapping

There are some games, that share save data for multiple game ids. For these cases, a custom game to folder mapping can be created.

If a game with a mapped id is loaded, instead of using the game id based folder, the mapped folder is used for storing the card.

The mapping needs to be defined in ```.flippermce/Game2Folder.ini``` in the following way:

```ini
[GC]
GT4P=FolderName
```

*Note: Be aware: Long folder names may not be displayed correctly and may result in stuttering of MMCE games due to scrolling.*
*Note 2: Make sure there is an empty line at the end of the ini file.*


### Settings File

*FlipperMCE* generates a settings file (`.flippermce/settings.ini`) that allows you to edit some settings through your computer. This is useful when using one SD card with multiple *FlipperMCE* devices.

A settings file has the following format:

```ini
[General]
FlippedScreen=OFF
[GC]
CardRestore=ON
GameID=ON
CardSize=64
```

Possible values are:

| Setting       | Values                                |
|---------------|---------------------------------------|
| CardRestore   | `OFF`, `ON`                           |
| GameID        | `OFF`, `ON`                           |
| CardSize      | `4`, `8`, `16`, `32`, `64`            |
| FlippedScreen | `ON`, `OFF`                           |

*Note: Make sure there is an empty line at the end of the ini file.*

### Per Card Configs

There are some configuration values that can be modified on a per card base within a config file named  `CardX.ini` in a card folder, where `X` is the card index.

*Note: Make sure there is an empty line at the end of the ini file.*

```ini
[ChannelName]
1=Channel 1 Name
2=Channel 2 Name
3=Channel 3 Name
4=Channel 4 Name
5=Channel 5 Name
6=Channel 6 Name
7=Channel 7 Name
8=Channel 8 Name
[Settings]
MaxChannels=8
CardSize=8
```

### Card splashes

Add a splash image that the device shows in the card browser. Use the included splash generator (`misc/splashgen.html`) to convert a source image to the device `.bin` format, then place the generated file in the card folder on your SD card.

Naming and behavior
- Folder-level splash (default for the folder):
    - Path: `MemoryCards/GC/<card_folder>/<card_folder>.bin`
    - Example: `MemoryCards/GC/SuperGame/SuperGame.bin` — used when no channel-specific image exists.
- Channel-specific splash (overrides folder-level for that channel):
    - Path: `MemoryCards/GC/<card_folder>/<card_folder>-<channel_number>.bin`
    - Example: `MemoryCards/GC/SuperGame/SuperGame-1.bin` — shown only for channel 1 of that card folder.
- Fallback rules:
    - If a channel-specific file exists it is used.
    - Otherwise the folder-level `<card_folder>.bin` is used.
    - If neither exists, no splash is shown.

Practical notes
- `<channel_number>` matches the on-device channel index (1..N).
- Filenames must match exactly; FAT SD cards are usually case-insensitive but keep names consistent.
- Use `misc/splashgen.html` to produce correctly-sized and packed `.bin` files for the OLED.
- Keep names short — very long filenames may cause display or performance issues.
- Store splash `.bin` files alongside that card's `CardX.ini` and save data in the same folder.

### Display controls

Press both buttons to open the menu. **Tap action** selects whether a short press changes the channel or the card. Holding either button changes the other one. Under **Display**, **Dim after** and **Auto off** have independent timers. A button press or a card write restores brightness. These preferences are stored on the device.

For a custom boot image, export `splash.bin` with `misc/splashgen.html`, copy it to the microSD root, and restart FlipperMCE. The firmware installs the image at startup and removes the file after verifying the flash write. **Display → Reset Splash** restores the built-in image on the next boot. The generator also exports a standalone splash UF2 or combines it with a FlipperMCE firmware UF2.

OLED transfers use DMA by default. Build with `-DFLIPPERMCE_OLED_DMA=OFF` to use blocking transfers.

### USB serial commands

Open the USB CDC serial port and submit commands with Enter. Enable local echo in the terminal if you want to see what you type.

```text
help
version
status
card next|prev|NUMBER
channel next|prev|NUMBER
game ID
set card NUMBER [channel NUMBER]
set game ID [channel NUMBER]
ls [PATH]
stat PATH
```

Use a four-character GameCube ID with `game`, for example `game GZLE`. Card selection and filesystem inspection return busy while the device is switching cards, writing, or servicing console-side raw SD access. `ls` lists up to 16 entries. USB-debug builds also accept `reset bl` and `reset dev`. Holding either button during boot opens the firmware bootloader.

The microSD filesystem can be unpartitioned or use MBR or GPT. FAT32 and exFAT are supported.

### Experimental USB storage

Build with `-DFLIPPERMCE_USB_MSC=ON` to enable **USB Storage** in the main menu and `set mode mass` over CDC. FlipperMCE disconnects from the GameCube and reconnects to the computer as a USB serial port and a drive exposing the entire microSD. Entry is refused while GameCube-side SD access or a card operation is active.

Eject the drive from the operating system to return to the selected GameCube card. The serial port re-enumerates on each transition. After a cable loss or suspend, reconnect and eject the drive. If the device reports a remount error after eject, reconnect to CDC and run `set mode gc` to retry. If the device lost power during a write, check the microSD in a card reader before returning it to the console.

Host regression checks for the MSC callbacks and SD ownership transitions are available with `sh tests/msc/run.sh`.

## Known issues

### wii will not recognize the card as memory card

Within the wii System Menu, the card may occasionally not be recognized. If this happens please try the following things:

- Close and re-open Gamecube Cardbrowser
- Switch the mounted card using the buttons on FlipperMCE
- Re-Plug FlipperMCE

## Special Thanks to...

- **Vapor, rippenbiest, Mancloud**: for beta testing ❤️
- **@gameBitfunx**: for PCB design, testing and support ❤️
- **@xyz**: for sd2psx ❤️
- **sd2psXtd Team**: (you know who you are 😉 )
- **8BitMods Team**: for helping out with card formatting and providing lots of other useful information for things like unlock ❤️
- **@extrems**: For insights into EXI communications and libOGC2 SDK
- **@niemasd**: For his [*GameDB-GC*](https://github.com/niemasd/GameDB-GC) database - Game naming and ID would not be possible without it! ❤️
