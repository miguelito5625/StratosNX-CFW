# StratosNX CFW — Quick Setup Guide

## 1. Download the Latest Release
Download the latest release of **StratosNX CFW** from [GitHub Releases](https://github.com/miguelito5625/StratosNX-CFW/releases).

## 2. Prepare Your microSD Card
1. Extract the archive on your PC.
2. Copy and overwrite the contents of **`SD_card_root/`** to the root of your microSD card.
3. Place your `.xci` backups (or `.xc0`/`.xc1` splits for FAT32) in `/games/`, `/xci/`, or the root of your microSD card (or on a USB drive).

## 3. Boot Your Console
1. Launch **Hekate** via your modchip, RCM loader, or [TegraRcmGUI](https://github.com/eliboa/TegraRcmGUI/releases/latest) using `bootloader/update.bin` (or `payload.bin`).
2. Select **Atmosphere** (or your **CFW - FSS0 EMU / SYS** boot entry).
3. Once in the HOME Menu, you will see the notification confirming **StratosNX CFW** and the XCI Loader sysmodule are ready.

## 4. Mount & Play `.xci` Games
1. Open **XCI Loader NX** from the Album (Homebrew Menu) or use **XCIFlow (HomeNX)**.
2. Select any `.xci` game from microSD or USB and press **[A]** to mount it as a virtual game card.
3. Return to the HOME Menu and launch the game directly without installing it.
