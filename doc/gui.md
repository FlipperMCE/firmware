# Display and Menus

[← Back to README](../README.md)

The screenshots on this page are rendered from the firmware's GUI code (see [Updating the screenshots](#updating-the-screenshots)).

## Boot Splash

<img src="images/gui/splash.png" width="256" alt="Boot splash with the firmware version in the bottom right corner">

The splash screen is shown while the device starts. With the default splash image, the firmware version is printed in the bottom right corner; nightly builds show `NIGHTLY`. A [custom splash image](customization.md#general-boot-splash) is shown without it. Debug builds also show a `D` in the bottom left corner.

## Main Screen

| Numbered card | Game ID card |
| --- | --- |
| <img src="images/gui/main.png" width="256" alt="Main screen with card 1, channel 1"> | <img src="images/gui/main-gameid.png" width="256" alt="Main screen with a game ID card"> |
| **Japanese card** | |
| <img src="images/gui/main-gameid-jp.png" width="256" alt="Main screen with a Japanese game ID card"> | |

The top line shows the state of the emulated card:

- **Left:** a memory card icon followed by the card size in blocks. A card with an exclamation mark and `--` are shown while no card is loaded.
- **Right:** the GameCube icon and, left of it, the encoding of the card: **W** for Western, **J** for Japanese (see [Card Sizes and Encoding](features.md#card-sizes-and-encoding)).

Below it, **Card** shows the card number, the folder name or the game ID, and **Chan** shows the channel. Game ID cards are shown without the `DL-DOL-` prefix of their folder, e.g. `GALE-USA`. The dot in the top right of **Card** lights up while the GameCube writes to the card. The next line shows the channel name or the game title, scrolling if it is too long.

The bottom line shows what a short press does. By default, a short press on the left or right button selects the previous or next channel, and holding it selects the previous or next card (see [Tap action](#tap-action)). Pressing both buttons together opens the menu.

If the card has a [card image](customization.md#general-card-images), it replaces the main screen after 3 seconds without a button press.

## Loading a Card

| Loading | Back from a gecko mode | Remount failed |
| --- | --- | --- |
| <img src="images/gui/card-loading.png" width="256" alt="Card loading screen with progress bar"> | <img src="images/gui/mode-remount.png" width="256" alt="Card loading screen while the microSD is remounted"> | <img src="images/gui/mode-remount-error.png" width="256" alt="SD Error screen: SD remount failed"> |

While a card is being loaded from or created on the microSD, the progress and transfer speed are shown. The main screen returns once the card is ready.

When a gecko mode is left for memory card mode, this screen comes up at once with `Remounting SD` until FlipperMCE has the microSD back and the GameCube has seen the device removed for a second. If the microSD does not answer, **SD Error** shows `SD remount failed`, and FlipperMCE keeps retrying.

## MMCE Exclusive Mode

| Idle | Reading and writing | SD errors |
| --- | --- | --- |
| <img src="images/gui/exclusive-idle.png" width="256" alt="MMCE exclusive mode screen, idle"> | <img src="images/gui/exclusive-active.png" width="256" alt="MMCE exclusive mode screen with activity indicators"> | <img src="images/gui/exclusive-errors.png" width="256" alt="MMCE exclusive mode screen with SD errors"> |

Shown while a loader such as Swiss uses the microSD in exclusive mode (see [MMCE Support](features.md#mmce-support)). The memory card is turned off meanwhile. The screen follows the layout of the [SDGecko Mode](#sdgecko-mode) screen:

- **Top line:** an SD card icon with the size of the microSD, and the GameCube icon.
- **Read** and **Write:** the amount of data the GameCube read and wrote since exclusive mode started. The dot in the top right of each lights up while data is transferred.
- **Text line:** `MMCE Exclusive`, or the number of failed microSD reads and writes if there were any.

The buttons do nothing while the GameCube owns the microSD. The main screen returns when the loader leaves exclusive mode, e.g. when it boots a game.

## SDGecko Mode

| Idle | Reading and writing |
| --- | --- |
| <img src="images/gui/sdgecko-idle.png" width="256" alt="SDGecko Mode screen, idle"> | <img src="images/gui/sdgecko-active.png" width="256" alt="SDGecko Mode screen with activity indicators"> |
| **Write errors** | **Starting** |
| <img src="images/gui/sdgecko-errors.png" width="256" alt="SDGecko Mode screen with write errors"> | <img src="images/gui/sdgecko-starting.png" width="256" alt="SDGecko Mode screen while the mode starts"> |

In [SDGecko Mode](features.md#sdgecko-mode), the screen follows the layout of the main screen:

- **Top line:** an SD card icon with the size of the microSD, and the GameCube icon.
- **Read** and **Write:** the amount of data the GameCube read and wrote since the mode started. The dot in the top right of each lights up while data is transferred.
- **Text line:** `SD Gecko Mode`, or the number of failed writes if there were any.

Pressing both buttons together opens the menu.

The screen comes up as soon as the mode is chosen, at boot too, with `Starting...` and no figures. Meanwhile the memory card saves and stops, and the GameCube sees the device removed for a second, so that it detects the new device. The figures and the menu follow once the mode runs. If the mode cannot use the microSD, the text line shows `SD card unusable` and FlipperMCE returns to memory card mode. The same holds for [USB Gecko Mode](#usb-gecko-mode).

## USB Gecko Mode

| Port closed | Output kept | Port open, data transferred |
| --- | --- | --- |
| <img src="images/gui/usbgecko-idle.png" width="256" alt="USB Gecko Mode screen, no terminal"> | <img src="images/gui/usbgecko-kept.png" width="256" alt="USB Gecko Mode screen with output kept for the computer"> | <img src="images/gui/usbgecko-active.png" width="256" alt="USB Gecko Mode screen with activity indicators"> |

In [USB Gecko Mode](features.md#usb-gecko-mode), the screen has the same layout:

- **Top line:** `Port open` while a terminal has the USB Gecko serial port open, `Port closed` otherwise.
- **To PC** and **To GC:** the data the GameCube sent and received since the mode started. The dot lights up while data is transferred.
- **Text line:** `USB Gecko Mode`, or `Kept` and the amount of GameCube output waiting for a terminal to open the port.

Pressing both buttons together opens the menu.

## Menu

Press both buttons together on the main screen to open the menu, and again to close it. In the menu:

- **Short press left / right:** move the selection up / down.
- **Hold right:** open or change the selected entry.
- **Hold left:** go back to the previous page.

The title of a page stays at the top while its entries scroll. Entries show their current value on the right. Entries that open another page without a value show `>`. On pages with a list of choices, the current choice is marked with `>` and selected when the page opens; picking a choice returns to the previous page.

| Main menu | Main menu, scrolled |
| --- | --- |
| <img src="images/gui/menu-main.png" width="256" alt="Main menu"> | <img src="images/gui/menu-main-scrolled.png" width="256" alt="Main menu scrolled to Info"> |

### Mode

| Mode | SD Gecko? | USB Gecko? |
| --- | --- | --- |
| <img src="images/gui/menu-mode.png" width="256" alt="Mode page"> | <img src="images/gui/menu-sdgecko-confirm.png" width="256" alt="SDGecko Mode confirmation page"> | <img src="images/gui/menu-usbgecko-confirm.png" width="256" alt="USB Gecko Mode confirmation page"> |

**Mode** selects **Memory Card**, **SD Gecko** or **USB Gecko** (see [SDGecko Mode](features.md#sdgecko-mode) and [USB Gecko Mode](features.md#usb-gecko-mode)). Switching to a gecko mode asks for confirmation first, since the memory card is turned off. A gecko mode can also be switched straight to the other one. Firmware built with the FTDI option (see [USB Gecko Mode](features.md#usb-gecko-mode-as-an-ftdi-device)) also offers **USB Gecko FTDI**, but only with its file on the microSD.

### Tap action

Hold the right button on **Tap action** to switch between **Chan** (tap to change channel, hold to change card) and **Card** (tap to change card, hold to change channel). The selection is saved on the device.

### Card Settings

| Card Settings | Default Size |
| --- | --- |
| <img src="images/gui/menu-card-settings.png" width="256" alt="Card Settings page"> | <img src="images/gui/menu-card-size.png" width="256" alt="Default Size page"> |

- **Card Restore** and **Game ID** are toggled by holding right, see [Card Restore](features.md#card-restore) and [Game ID Switching](features.md#game-id-switching).
- **Size** sets the size of newly created cards in blocks.
- **Encoding** sets the encoding of newly created cards: **World** or **Japan**.

### Display

| Display | Contrast |
| --- | --- |
| <img src="images/gui/menu-display.png" width="256" alt="Display page"> | <img src="images/gui/menu-display-contrast.png" width="256" alt="Contrast page"> |

- **Auto off** and **Dim after** set the time without button presses after which the display turns off or dims. A button press or a card write restores it.
- **Contrast** and **VCOMH** set the display brightness. Their pages stay open after a choice so the levels can be compared.
- **Flip** rotates the display and buttons by 180°.
- **Reset Splash** removes a [custom splash image](customization.md#general-boot-splash) so the built-in one is shown again from the next start.

### USB Storage

Hold right on **USB Storage** to make the microSD available to a computer as a USB drive, see [USB mass storage](usb.md#usb-mass-storage). The GameCube loses the memory card until the drive is ejected.

### Info

<img src="images/gui/menu-info.png" width="256" alt="Info page">

Shows the firmware version and commit, whether it is a debug build, and the manufacturer ID, OEM ID and manufacturing date of the microSD.

## Updating the Screenshots

The screenshots are generated by compiling the GUI code on the computer with stubbed hardware and rendering each screen:

```sh
misc/gui-screenshots/render.sh
```

This writes the images to `doc/images/gui/`. It requires a C compiler and Python 3. The screens and the example data shown are defined in `misc/gui-screenshots/sim.c`.
