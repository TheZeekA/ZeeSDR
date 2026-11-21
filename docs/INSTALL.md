<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Installing ZeeSDR

ZeeSDR runs on Windows 10 (1809 or later) and Windows 11, 64-bit (x64). Everything it needs (the .NET runtime,
the Windows App SDK and the Visual C++ runtime) is included, so you don't install anything else first.

Each release comes as two files. Use one of them:

| File | What it is |
|---|---|
| `ZeeSDR-<version>-win-x64-setup.exe` | **The installer (recommended).** Installs to `C:\Program Files\ZeeSDR`, adds a Start menu shortcut and an uninstaller. It needs administrator rights. |
| `ZeeSDR-<version>-win-x64-portable.zip` | **Portable.** Unzip it anywhere and run `ZeeSDR.exe`. Nothing is installed. |

## 1. Install

### With the installer

1. Run `ZeeSDR-<version>-win-x64-setup.exe`.
2. **SmartScreen warning.** ZeeSDR isn't code-signed yet, so Windows shows *"Windows protected your PC"*.
   Click **More info**, then **Run anyway**. (Your browser may also warn about the download; choose **Keep**.)
3. Approve the User Account Control (UAC) prompt. ZeeSDR installs for all users in Program Files, because its
   USB driver helper runs with administrator rights and must sit in a folder only administrators can change.
4. Choose whether you want a desktop shortcut, then click **Install**. Tick **Launch ZeeSDR** to start it.

To upgrade, run the newer installer. It replaces the old version and keeps your settings.

### With the portable zip

1. Before unzipping, right-click the zip, choose **Properties**, tick **Unblock** and click **OK**. Otherwise
   Windows may show the SmartScreen warning for the app every time.
2. Unzip it, for example to `C:\Tools\ZeeSDR-<version>-win-x64`.
3. Run `ZeeSDR.exe`. If SmartScreen appears: **More info**, then **Run anyway**.

The portable copy keeps its settings in the same place as the installed one (see section 3). To keep the
settings elsewhere (on a USB stick, say), start it with a full path, for example
`ZeeSDR.exe --config-root E:\ZeeSDR\config` (put that in a shortcut's *Target*). Logs then go to `config\logs`.

The driver helper (section 2) also works from the portable copy, but a program that runs as administrator from a
folder you can write to is less safe than one in Program Files, so prefer the installer on a shared PC.

## 2. The RTL-SDR USB driver

Windows doesn't let SDR apps talk to an RTL-SDR dongle until the dongle uses the **WinUSB** driver.

- **If you've used SDR++, SDR# (SDRSharp), HDSDR or Zadig with this dongle on this PC before, the driver is
  already installed.** Plug the dongle in and pick **RTL-SDR** as the source.
- **Let ZeeSDR install it (easiest).** On first run (or whenever you pick RTL-SDR and Windows has no usable driver for it)
  ZeeSDR says the dongle **needs a driver** and explains what will happen. When you press **Install driver**, Windows
  shows a permission (UAC) prompt for ZeeSDR's small helper, `zeesdr-driver-helper.exe`. The prompt names an unknown
  publisher because ZeeSDR is unsigned. The helper installs Windows' own WinUSB driver on that one dongle and nothing else.
  Answer **No** and nothing changes. ZeeSDR never asks for permission by itself, only after you press the button.
  If the install fails or you decline, ZeeSDR shows the Zadig steps below.
- **Or install it once with Zadig (fallback):**
  1. Plug in the dongle. Don't install the DVB-T TV software that came with it.
  2. Download Zadig from <https://zadig.akeo.ie> and run it.
  3. Choose **Options > List All Devices**, then pick **Bulk-In, Interface (Interface 0)** (sometimes shown as
     *RTL2838UHIDIR*). Make sure the driver on the right says **WinUSB**.
  4. Click **Replace Driver** (or **Install Driver**) and wait for it to finish. Unplug the dongle and plug it back in.

If Windows asks for a restart after the driver install, restart once. The driver belongs to the dongle, not to ZeeSDR:
uninstalling ZeeSDR leaves it in place, and SDR++ and other apps keep working with it. If the dongle is "in use", close
any other SDR program that has it open.

## 3. Where ZeeSDR keeps its files

| What | Where |
|---|---|
| Settings, bookmarks, your own presets (`presets`), imported palettes and band plans | `%APPDATA%\ZeeSDR` (usually `C:\Users\<you>\AppData\Roaming\ZeeSDR`) |
| Logs (useful when reporting a problem) | `%LOCALAPPDATA%\ZeeSDR\logs` |
| The program | `C:\Program Files\ZeeSDR` (installer) or the folder you unzipped |

Paste `%APPDATA%\ZeeSDR` into the Explorer address bar to open the settings folder. ZeeSDR never writes into its
program folder.

## 4. Uninstall

- **Installed copy:** open **Settings > Apps > Installed apps**, find **ZeeSDR**, click **...** and **Uninstall**.
  (Or use **Uninstall ZeeSDR** in the old Control Panel's *Programs and Features*.)
- **Portable copy:** close ZeeSDR and delete its folder.

Your settings and logs stay behind so a reinstall picks them up. To remove them too, delete `%APPDATA%\ZeeSDR`
and `%LOCALAPPDATA%\ZeeSDR`.

## Other things an RTL-SDR can do

ZeeSDR is a receiver for listening: it has no preset for things it can't decode. One example is ADS-B, the aircraft
positions sent on 1090 MHz. For that, use a dedicated program such as dump1090 or readsb with your RTL-SDR. Close ZeeSDR
first, because only one program can use the dongle at a time.

## Troubleshooting

- **"ZeeSDR couldn't start"** page: the details on that page and the newest log in `%LOCALAPPDATA%\ZeeSDR\logs`
  say why. Include both when you report it.
- **The RTL-SDR source lists no device:** check the driver (section 2), try another USB port, and close any other
  SDR app that may have the dongle open.
