# StratosNX CFW (XCI Loader + HomeNX)

> **[Leer en español](ReadMe.md)**

**StratosNX CFW** is a custom Nintendo Switch CFW pack built on **Atmosphère** and combined with **HomeNX** (custom HOME menu replacement) to mount `.xci` games as virtual game cards without installing them, directly from microSD or USB storage.

![XCIFlow - Virtual Game Cards](screenshots/image%20(1).jpg)

---

## Key Features

- **XCI Loader NX (Virtual GameCard):** Direct mounting of `.xci` backups (including FAT32 `.xc0`/`.xc1` splits) through a dedicated sysmodule and `fs.mitm` integration inside Atmosphère (`package3`), avoiding full game installation.
- **XCIFlow (HomeNX + XCI Loader):** Minimalist 3D CoverFlow HOME menu replacement with three quick tabs (**Cartuchos / Cartridges**, **Apps instaladas / Installed Apps**, and **Apps NRO**).
- **Animated Virtual Slot & Ambient Glow:** Visual cartridge insertion with cover-driven dynamic lighting, local microSD cover cache (`VGCB`), and fast HOME menu resume without USB I/O freezes.
- **Direct USB Execution (XCI & Homebrew/Ports):** Stream `.xci` titles from the `games/` folder and launch homebrew/NRO apps directly from a `switch/` folder in the root of any USB storage device—ideal for running large ports from USB without filling up your microSD card.
- **Live System HUD:** Top bar displaying microSD & USB storage usage, Wi-Fi/battery status, clock/date, Switch-style user selector, and `Update`, `DLC`, and file size badges.
- **Version Tracking & Compatibility:** Update alerts via `versions_db.tsv`, compressed NACP support (HOS 20+), and tested compatibility on **Horizon OS 23.0.1** with **Atmosphère 1.12.3** (basic support up to **HOS 23.6.0**).
- **Enhanced StratosNX Bootmenu:**
  - **HDMI Video Output:** Native video output to external displays/TVs when docked.
  - **Hardware Button Navigation:** Full menu navigation and selection using the **Volume (+/-)** and **Power** buttons.
  - **Bluetooth Controller Support:** Wireless navigation using **Joy-Con** or **Pro Controller** over Bluetooth.
  - **Built-in emuNAND (emuMMC) Creation:** Create an emuMMC directly from the bootmenu. *(Requirement: an unallocated partition of at least **10 GB** on the microSD card).*

---

## Screenshots

| Virtual Slot Insertion | Installed Apps | NRO Apps |
| :---: | :---: | :---: |
| ![Virtual Slot](screenshots/image%20(2).jpg) | ![Installed Apps](screenshots/image%20(3).jpg) | ![NRO Apps](screenshots/image%20(4).jpg) |

| StratosNX Bootmenu — emuMMC Creation |
| :---: |
| ![Bootmenu - emuMMC Creation](screenshots/image%20(5).jpg) |

---

## Quick Setup

In the GitHub **Releases** section, two packages are available depending on your setup:

### Option 1 — Full Pack (`StratosNX-CFW.rar`)
Best if you want the complete **StratosNX CFW** experience (StratosNX Bootmenu, patched Atmosphère, HomeNX/XCIFlow, XCI Loader NX, and extras).

1. Extract `StratosNX-CFW.rar` (or copy the contents of `SD_card_root/`) to the root of your microSD card.
2. Boot into CFW using Hekate / Atmosphère (pre-patched `package3` included).
3. Launch **XCI Loader NX** or use **XCIFlow (HomeNX)** to mount `.xci` files from microSD or USB and start your games or homebrew.

### Option 2 — Light Version (`StratosNX-XCI-Loader-Light.rar`) for Existing Atmosphère Users
Designed for users who **already have their own Atmosphère setup** and only want to add **XCI Loader NX** without overwriting their configs (`system_settings.ini`, `exosphere.ini`, `hekate_ipl.ini`, `hosts`), themes, HomeNX, or other homebrew apps.

- **What's included?**
  - `atmosphere/package3` (with the 4 patched KIPs: `ams_mitm`, `sm`, `ncm`, and `loader`, built on **Atmosphère 1.12.3**), along with `atmosphere/stratosphere.romfs` and `bootloader/payloads/fusee.bin` to keep version compatibility aligned.
  - `atmosphere/contents/4200000000000562/` (XCI Loader sysmodule: `exefs.nsp`, `flags/boot2.flag`, and `toolbox.json`).
  - `switch/XCI Loader NX/` (`XCI Loader NX.nro` and `versions_db.tsv`) plus `stratosnx.ini` at the SD root.
  - Included extras: `switch/.overlays/XCI-Loader-Overlay.ovl` (for Ultrahand/Tesla) and `switch/xci_loader/xci_loader.nro` (classic interface).
- **Installation:**
  1. Copy and paste the contents of `StratosNX-XCI-Loader-Light.rar` to the root of your microSD card, allowing it to overwrite the base Atmosphère files (`package3`, `stratosphere.romfs`, and `fusee.bin`).
  2. Make sure your signature patches / `sys-patch` are active and verify that **no stale loose KIPs** (`ams_mitm.kip`, `ncm.kip`, `sm.kip`, or `loader.kip`) exist inside `atmosphere/kips/`.
  3. Reboot your console and launch **XCI Loader NX** from the Homebrew Menu (or via the overlay if you use Ultrahand/Tesla).

---

## Compatibility

> [!NOTE]
> At this time, **StratosNX CFW** has been primarily developed and verified on **Horizon OS (firmware) 23.0.1**, and now ships with **Atmosphère 1.12.3** (adding basic support up to **Horizon OS 23.6.0**). While some components may work on other firmware versions, full stability and expected behavior are not guaranteed outside this tested environment.

---

## Project Credits & Base

- Custom CFW pack built on **Atmosphère**, **Hekate**, and **HomeNX / SwitchU**.

---

## Legal Notice

> [!IMPORTANT]
> This project is intended strictly for backing up, preserving, and loading `.xci` dumps created from physical game cartridges that you legitimately own. **StratosNX CFW** does not condone, encourage, or support piracy or the use of unauthorized software.
