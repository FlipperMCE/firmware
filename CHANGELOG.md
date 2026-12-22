# Changelog

## 2.0.0

### Features

- Added a global `MaxChannels` setting for memory cards (1-255, 8 by default), with per-card overrides. A card on a channel above a lowered limit moves to the highest allowed one.
- MMCE exclusive mode now shows the size of the microSD and the amount of data read and written, like SDGecko Mode.
- Switching to a gecko mode shows that mode's screen right away (`Starting...`), and leaving it shows the card loading screen (`Remounting SD`), instead of a separate "Switching mode" screen.
- Added SDGecko Mode: FlipperMCE emulates an SD Gecko with the whole microSD, at up to 27 MHz. It is switched in place from the menu, over USB or by the GameCube, and remembered across restarts.
- Added USB Gecko Mode: FlipperMCE emulates a USB Gecko and carries its data over a second USB serial port, for console output and DOL uploads. Output sent while no terminal is open is kept in the PSRAM (up to 8 MB). It is switched like SDGecko Mode.
- Added an optional FTDI-style device for USB Gecko Mode (build option `FLIPPERMCE_USBGECKO_FTDI`), with USB IDs supplied by the user in `.flippermce/USBGeckoFTDI.ini`. The menu offers it only when that file is present.
- Added a USB-CDC command interface for card, channel and game ID selection, status, mode switching, and listing microSD files.
- Added USB mass storage for accessing the microSD from a computer: **USB Storage** in the menu or `set mode mass`.
- Added support for GPT and superfloppy microSD layouts.
- Added display settings for auto off, dimming, contrast, VCOMH and the tap action, and a custom boot splash installed from `splash.bin` on the microSD. **Reset Splash** restores the built-in one.
- Added the firmware version to the default boot splash, and a `D` for debug builds.
- Added microSD details (CID) to the Info menu and the boot diagnostics.

### Fixes

- Fixed FlipperMCE freezing when opening the display contrast setting: the display ran out of memory for the page.
- Fixed settings changed while the microSD is in use by a gecko mode or exclusive MMCE being lost: they are written to `settings.ini` once FlipperMCE has the microSD back.
- Fixed unnecessary card reloads when changing channels on a single-channel card.
- Fixed `settings.ini` changing `Encoding` when Game ID or Card Restore was changed: it was written from the Game ID flag, and `JAP` was read back inverted.
- Fixed sector erases above the first two sectors of a card being skipped while the console was told they succeeded, which made titles that rewrite the whole card (Pokémon Box) fail to save. Erases outside the card now report an error.
- Documented the `DL-DOL-<ID>-<REGION>` keys of the Game2Folder mapping.
- Fixed new card image creation seeking to an incorrect offset.
- Fixed USB Gecko Mode not being detected by current libogc2 programs while data from the computer was waiting, and `usb_flush()` stopping early.
- Fixed switching straight between SDGecko Mode and USB Gecko Mode, which showed "Busy".
- Fixed FlipperMCE freezing when switching into or out of USB Storage or USB Gecko Mode: the USB stack now restarts from scratch for the new device, like sd2psXtd.
- Fixed reads from the computer stalling in the FTDI-style USB Gecko device when a write was a multiple of 64 bytes (Swiss's USB Gecko file server stopped after the first read).
- Fixed games booted from Swiss's USB Gecko device hanging at a black screen: Swiss's in-game code sends the send-ready and receive-ready checks as single bytes and selects again within a few bus cycles. USB Gecko Mode now ends these checks after their only meaningful bit.
- Fixed USB storage dropping off a Mac (FlipperMCE hung until replugged): macOS clears the halt of busy endpoints after a port reset, which made TinyUSB panic. Same fix as in sd2psXtd.
- Fixed `set mode mass` from SDGecko or USB Gecko Mode answering "Busy: card operation in progress": it now says to switch to memory card mode first. A mode switch refused while the console uses the card says so.
- Fixed `.flippermce/USBGeckoFTDI.ini` being ignored when its keys had no `[FTDI]` section line.
- Fixed games booted from MMCE starting while FlipperMCE still reloaded its memory card: leaving exclusive mode now completes only once the card is back, which libogc2 (Swiss) already waits for.
- Fixed commands sent right after a deselect being lost or garbled: libogc2 and the Nintendo SDK select again within 25-150 ns, e.g. Clear Status right after Read Status, while FlipperMCE restarted its receiver on every deselect. A lost Clear Status made formatting and saving from current libogc2 homebrew fail (I/O error) and kept card switches by game ID pending ("busy"). The receiver now only samples while the card is selected and needs no restart.
- Fixed MMCE block reads and writes getting lost when the console deselected the card before FlipperMCE had read the whole command (such as the sector range of a read), which stalled Swiss's in-game MMCE patch. Bytes of a command still being read are now kept after the deselect.
- Fixed MMCE block reads and writes hanging the console after an abandoned one: a write pending after a reset or timeout refused every read, and a pending read refused every write. Refused requests send no INT, so libogc2 waited forever. A new request now replaces any pending one.
- Fixed lost MMCE block reads when a new read replaced an abandoned one, which could stall games in Swiss's in-game MMCE patch.
- Fixed MMCE block reads by loaders that read the sector right after the read command, such as older gekkoboot builds: the data arrived one byte late and booting from MMCE failed.
- Fixed the memory card not being detected by games after booting from MMCE: a card switch no longer waits for a pending MMCE interrupt.
- Fixed card switches during play (manually or by game ID) with a game booted from MMCE: a switch now waits for the MMCE read in progress, no longer stops FlipperMCE for half a second, and the card comes back without an interrupt that the MMCE driver could take for its next sector. The console cannot reach MMCE while the card is switched (it does not select a slot reported empty); Swiss's in-game MMCE patch waits for it.
- Fixed MMCE sector reads returning wrong data when a memory card command came between a sector's ready interrupt and its read, as from a game whose card library holds the bus while Swiss's in-game MMCE patch reads (The Legend of Zelda: Four Swords Adventures). The card unlock also no longer starts over after MMCE requests or the ID probe.
- Fixed Swiss hanging right after starting a game from MMCE: bytes the console clocked that FlipperMCE did not read (such as the rest of the game name) overran its command receiver, which then received Swiss's next request shifted by a few bits and dropped it.
- Fixed FlipperMCE staying "Busy" after the GameCube was switched off or reset in the middle of an MMCE read: card, channel and mode changes were refused until the next MMCE request or a restart. They now stop the memory card also when the console no longer answers, and an MMCE read in progress no longer refuses them.
- Fixed MMCE and the memory card not being found until FlipperMCE restarted, after the GameCube was switched off in the middle of a byte: all following replies were shifted by a few bits.
- Fixed booting from MMCE failing once after the GameCube was switched off while a sector was ready to be read: the next boot got that sector instead of the device ID.
- Fixed games booted from SDGecko Mode ending in a black screen (Swiss, slot B): the in-game code sends the next command within a few hundred nanoseconds after a deselect, while FlipperMCE was still tidying up from it. The command lost its first bits, and all following data came shifted by one bit.
- Fixed the microSD not being found in SDGecko Mode until FlipperMCE restarted, after the GameCube was switched off during a read: the next boot got the rest of that read instead of the device ID.
- Fixed the USB connection hanging until FlipperMCE was replugged, when a USB hub corrupted a packet while another device on it connected: FlipperMCE now notices and reconnects within about two seconds.
- Fixed release builds stopping at startup after a reset without power loss (e.g. after flashing), until the device was unplugged: the PSRAM was still in QPI mode.
- Fixed games missing from the GameDB: their name is decoded from the loader and shown as transmitted.
- Fixed a missing game name after setting a game ID.
- Fixed switching cards while the card image screen was shown.
- Fixed the GameCube card lifecycle on card switches and in exclusive MMCE mode.
- Added missing credits to @niemasd for GameDB-GC.

### Changed behavior

- The USB-CDC command interface follows sd2psXtd's: a `> ` prompt with echo and Backspace, sd2psXtd's command names (`card up|down`, `channel up|down`, `set card|channel|game ...`, `set mode ...`) and messages, a multi-line `version`, `ls` with up to 512 entries, and `reset bl` / `reset dev` in every build. FlipperMCE's earlier spellings (`card next`, `game ID`, `c+`, `sdg`, ...) are gone.
- SDGecko Mode and USB Gecko Mode share their buffers with the memory card's write tracking, and release builds no longer reserve a debug log buffer: about 15 KB less RAM in use.
- `picotool reboot -u` and 1200 baud on the serial port reboot into the bootloader in every build, like sd2psXtd.
- Reworked the display to follow the sd2psXtd GUI: main screen with card status header, menu with scrolling pages, and screens for SDGecko Mode, USB Gecko Mode and MMCE exclusive mode.
- Redrew the GameCube icon, and replaced the encoding letter after the block count with a **W** or **J** badge next to the icon.
- Game ID cards are shown without the `DL-DOL-` prefix of their folder, e.g. `GALE-USA`.
- OLED frames are sent with DMA (build option `FLIPPERMCE_OLED_DMA`).
- Reorganized the documentation and added screenshots rendered from the GUI code.
- Leaving memory card mode unplugs the card from the console between two commands, then stops the card emulation, like taking the card out. The console sees "no card" during a gecko mode or USB Storage, as before.
- Device modes are chosen in the settings and run from one loop in `main.c`, like sd2psXtd. The USB Gecko port, the GUI screens and the build are split into smaller units. The memory card keeps its structure from 1.1.3.
- During long replies (card reads, unlock, MMCE sector reads, game name) the command receiver is parked, and the card interrupt is a fixed 10 µs pulse from its state machine.

## 1.1.3 - 2026-01-14

### Features

- Added the pre-boot memory card ID.
- Debug builds continue booting if the PSRAM is not identified.

### Fixes

- Fixed loading the settings from the microSD.
- Fixed returning when no write has been started.
- Fixed the release build.

### Changed behavior

- Writes use DMA.

## 1.1.2 - 2025-11-26

### Fixes

- Fixed Game2Folder mapping.

## 1.1.1 - 2025-11-20

### Fixes

- Fixed some games seeing corrupt cards.
- Fixed a race condition in block reads, and block reads use DMA.
- Fixed the unlock for games like the Zelda Collector's Edition.
- Fixed card changes in SD mode.

## 1.1.0 - 2025-11-01

### Features

- Added card images (game splash).
- Added Block Device Mode (MMCE microSD access).

### Fixes

- Fixed GCMM compatibility.
- Many robustness fixes.
