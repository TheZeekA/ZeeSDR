<p align="center"><img src="assets/brand/zeesdr-wordmark-light.svg#gh-light-mode-only" width="420" alt="ZeeSDR"><img src="assets/brand/zeesdr-wordmark-dark.svg#gh-dark-mode-only" width="420" alt="ZeeSDR"></p>

<p align="center"><img src="docs/images/hero.png" alt="Three real ZeeSDR windows: the main window with its waterfall, the Find FM stations dialog, and the Signal Finder listing signals beside the waterfall"></p>

<h3 align="center">Software-defined radio that explains itself.</h3>

<p align="center">
A native Windows receiver for the RTL-SDR, with a GPU-drawn waterfall, plain-language presets,<br>
and help on every setting. Built on the engine of <a href="https://github.com/AlexandreRouma/SDRPlusPlus">SDR++</a>.
</p>

<p align="center">
<a href="LICENSE"><img alt="License: GPLv3" src="https://img.shields.io/badge/license-GPLv3-blue.svg"></a>
<img alt="Platform: Windows 10 and 11, x64" src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011%20x64-0078d4.svg">
<img alt="Hardware: RTL-SDR" src="https://img.shields.io/badge/hardware-RTL--SDR-informational.svg">
</p>

---

## Why ZeeSDR

Software-defined radio is wonderful: one USB stick and you can hear airliners, ships, ham radio, weather
satellites and the FM band. It is also a pile of jargon. *Gain, de-emphasis, squelch, bandwidth, sample rate,
snap interval*: a newcomer opens a powerful program, sees a hundred settings, and has no idea which of them
matter for the thing they actually want to hear.

**ZeeSDR starts from the other end.** You say what you want to listen to, and it sets the radio up for you.

- Pick **"What are you listening to?"** and choose *FM broadcast*, *Airband*, *Marine VHF*, *Ham 2 m*... ZeeSDR tunes,
  picks the mode and bandwidth, and changes only the settings that preset owns.
- Every setting has a hover tooltip and an info button that explain, in four short parts, what it is, what it does,
  and when you would change it. **F1** opens the same help for whatever has the keyboard focus.
- A first-run wizard checks for your dongle, installs its USB driver (with a plain explanation of the Windows
  permission prompt), and starts you on a preset.
- Everything an expert needs is still there: flip the **Simple / Advanced** switch and the full set of settings appears.

It is a real Windows program, not a port: WinUI 3 controls, a Direct3D 11 waterfall, Narrator and keyboard support,
and a proper installer.

## See it

The main window, in the default light theme. The side panel is tidy: each section opens only when you want it.

<p align="center"><img src="docs/images/main-window.png" width="900" alt="The ZeeSDR main window: toolbar with Start, source, frequency, mode and presets; the Radio section open on the left; a spectrum and waterfall in the middle with four named stations labelled from the user's bookmark list"></p>

*Screenshots in this README are real captures of the running app, taken with the scripts in [`scripts/`](scripts)
against synthetic test recordings: five made-up FM stations, a made-up airport beacon and a made-up pager message.
No real broadcasts and no personal data are in them.*

<table>
<tr>
<td width="50%"><img src="docs/images/side-panel-collapsed.png" alt="The ZeeSDR window with every side-panel section collapsed into a tidy list: Radio, Source, Audio, Display, Bookmarks, Signals, Recorder, Decoders"><br><sub>Collapsed side panel: eight sections, nothing in your way.</sub></td>
<td width="50%"><img src="docs/images/palettes.png" alt="The same waterfall drawn in four colour schemes: Aurora, Viridis, Ember and Ocean"><br><sub>Colour schemes (Aurora, Viridis, Ember and Ocean shown; seven in all) on the GPU waterfall.</sub></td>
</tr>
</table>

## Highlights

### Start from what you want to hear

<table>
<tr>
<td>
<b>Task presets</b><br><br>
FM broadcast, airband (AM), airport beacons (VOR), marine VHF, ham 2 m / 70 cm, HF ham SSB, shortwave
broadcast, PMR446 / FRS walkie-talkies and pagers (POCSAG).
<br><br>
A preset changes only the settings it owns, and picking another one puts the leftovers back. Presets are plain JSON
files in <code>presets\</code>; add your own in <code>%APPDATA%\ZeeSDR\presets</code>.
<br><br>
<sub>The pager preset is honest about its limit: it decodes POCSAG pagers only, not FLEX or encrypted ones (see the
<a href="#roadmap">roadmap</a>).</sub>
</td>
</tr>
</table>

### A first run that holds your hand

<table>
<tr>
<td><img src="docs/images/wizard-1.png" alt="First-run wizard, first page"></td>
<td><img src="docs/images/wizard-2.png" alt="First-run wizard, second page"></td>
<td><img src="docs/images/wizard-3.png" alt="First-run wizard, choosing what you want to listen to"></td>
<td><img src="docs/images/wizard-4.png" alt="First-run wizard, last page"></td>
</tr>
</table>

The wizard looks for an RTL-SDR, offers to install the WinUSB driver it needs (the only moment ZeeSDR asks Windows
for administrator rights, and only after you press the button), and starts a preset. Skip it any time. If you
decline the driver step, ZeeSDR shows the [Zadig](https://zadig.akeo.ie) steps instead. Details are in
[docs/INSTALL.md](docs/INSTALL.md).

### Help that is actually on the screen

<table>
<tr>
<td width="50%"><img src="docs/images/help-flyout.png" alt="The help flyout for the Squelch setting, open over the side panel"><br><sub>The info button on any setting: what it is, what it does, when to change it.</sub></td>
<td width="50%"><img src="docs/images/command-palette.png" alt="The command palette with 'record' typed in"><br><sub>The search button finds any setting or command by name.</sub></td>
</tr>
</table>

Plus six one-time TeachingTips for the core ideas, and a status-bar coach that suggests a fix when the signal clips,
or the squelch mutes everything, or nothing is heard. The frequency box understands what you type and shows it back
(`7.074` becomes "7.074 MHz"; `100.1M` means 100.1 MHz).

### Find stations, name them, keep them

<table>
<tr>
<td width="55%"><img src="docs/images/find-stations.png" alt="The Find FM stations dialog listing six stations found across the FM band, each with an editable name"></td>
<td>
<b>Find FM stations</b><br><br>
One sweep of the FM band builds a named list of everything you can receive. Stations that send an RDS name are
named by it; the rest are named by frequency, and you can rename them or leave some out before saving.
<br><br>
<b>Station names everywhere</b><br><br>
The RDS name shows beside the frequency. For stations that send none, ZeeSDR uses the name from your own lists and
puts it on the waterfall.
<br><br>
<sub>(The made-up stations in this picture carry no RDS, so any noise-read names were renamed by hand in the dialog,
which is what it is for.)</sub>
</td>
</tr>
</table>

<table>
<tr>
<td width="50%"><img src="docs/images/starter-lists.png" alt="The Add a starter list dialog"></td>
<td width="50%"><img src="docs/images/bookmarks-list.png" alt="The Bookmarks section showing four named bookmarks, with Import, Export and More buttons"></td>
</tr>
</table>

- **Bookmarks** in several coloured lists you can edit, search, and show or hide on the waterfall.
- **Starter lists** you can add in one click (each becomes an ordinary list you can edit): marine VHF channels, UHF CB
  (New Zealand and Australia), APRS and the space station, aviation emergency, 27 MHz CB, PMR446, FRS/GMRS, NOAA weather
  radio and shortwave time signals.
- **Import and export** as CSV, as ZeeSDR lists, or as SDR++ `frequency_manager` JSON, so your SDR++ lists come across.
- **A New Zealand band plan** with plain-language band hints, drawn as a strip above the waterfall.

### Find signals for you

<table>
<tr>
<td width="62%"><img src="docs/images/signal-finder.png" alt="The Signal Finder switched on: labelled chips on the waterfall and a list of found signals in the side panel, each with Tune and Bookmark buttons"></td>
<td>
The <b>Signal Finder</b> (off until you turn it on) watches the part of the spectrum you can see and lists the
signals that stand out from the background hiss, nearest to your frequency first.
<br><br>
Each row has <b>Tune</b> and <b>Bookmark</b> buttons and a guess at what it is ("a narrow carrier", "possibly
single-sideband voice or data") that is labelled as a guess. Chips on the waterfall mark them, there are next and
previous keys, and a double-click near a marked signal can snap to its centre.
</td>
</tr>
</table>

### Cleaner sound: Reduce hiss &amp; static

<table>
<tr>
<td width="30%"><img src="docs/images/noise-reduction.png" alt="The Radio section with Reduce hiss and static set to Medium, showing the hiss reducer, crackle remover and treble cut controls"></td>
<td>
One drop-down in the Radio section: <b>Off, Light, Medium, Strong or Custom</b>. In Advanced you also get:
<ul>
<li><b>Hiss reducer</b> that learns the background noise and turns it down,</li>
<li><b>Static and crackle remover</b> for clicks and ignition noise,</li>
<li><b>Treble cut</b> with an adjustable pitch,</li>
<li><b>Remove whistles and steady tones</b> (AM and the voice sideband modes),</li>
<li>live readouts of how much hiss was turned down and how many clicks were removed.</li>
</ul>
It works on WFM, NFM, AM and the voice sideband modes (not CW or raw), the presets pick a sensible level for the
band, and while it is Off it is not in the audio chain at all, so Off costs nothing and sounds exactly as before.
Squelch and the other radio controls sit right beside it.
</td>
</tr>
</table>

### Record, scan, decode

<table>
<tr>
<td width="25%"><img src="docs/images/section-recorder.png" alt="The Recorder section with its recordings list"></td>
<td width="25%"><img src="docs/images/section-scanner.png" alt="The Scanner section"></td>
<td width="25%"><img src="docs/images/section-decoders.png" alt="The Decoders section with a pager decoder card and an airport beacon card"></td>
<td width="25%"><img src="docs/images/connections.png" alt="The Connections section with the raw-signal sender and the rigctl server, both off"></td>
</tr>
<tr>
<td><sub>Recorder: sound or the raw signal (IQ), into a recordings folder; IQ plays back in ZeeSDR.</sub></td>
<td><sub>Scanner: a band range or a list of channels, with an automatic level.</sub></td>
<td><sub>Decoders: off until you turn them on.</sub></td>
<td><sub>Connections: every tool is off until you turn it on.</sub></td>
</tr>
</table>

- **Recorder.** Record (Ctrl+R) the sound or the raw radio signal into a recordings folder; the status bar shows the
  time and size. Sound plays in Windows; an IQ recording plays back in ZeeSDR itself.
- **Scanner.** Sweeps a band range, or steps through a bookmark list, and stops when it hears something.
- **Weather-satellite pictures (Meteor LRPT) — experimental.** Decodes only the 72 000 symbols-a-second signal (not the 80 000
  one some newer satellites use), and has been checked with generated test signals only, not yet with a real pass.
- **ISS pictures (SSTV) and APRS positions** (a table of what amateurs broadcast on your country's channel, kept in memory
  only). Both have been tested with generated signals; neither is confirmed on real traffic yet.
- **Satellites.** Tell it your location once and it lists the passes of satellites you can listen to, from orbit data
  bundled with the app; **Update satellite data** (opt-in, one button) downloads fresh data from celestrak.org. Passes are
  predictions, and they drift as the data ages. **Tune and start** can follow the Doppler shift while a satellite passes
  (it moves the selected VFO only; not yet confirmed on a real pass).
- **Airport beacon compass (VOR).** Tune a VOR beacon and the decoder shows the radial, the direction from the beacon to
  you, as a compass.
- **Pager decoder (POCSAG).** Auto-detects the speed. Pager messages are private, so ZeeSDR explains the law first,
  keeps messages in memory only, and never saves, copies or shares them.

<table>
<tr>
<td width="50%"><img src="docs/images/vor-compass.png" alt="The airport beacon decoder showing a compass needle and 'You are on the 135 degree radial'"><br><sub>The airport beacon compass, on a made-up beacon.</sub></td>
<td width="50%"><img src="docs/images/pager-notice.png" alt="The notice shown before the pager decoder is first used"><br><sub>The plain-language notice shown before the pager decoder is used.</sub></td>
</tr>
</table>

### Plays well with other programs

<table>
<tr>
<td width="50%"><img src="docs/images/lan-warning.png" alt="The warning dialog shown before the rigctl server accepts connections from other computers; the default button is 'Keep it on this computer'"></td>
<td>
<b>Rigctl server</b> lets WSJT-X, Gpredict and fldigi read and set ZeeSDR's frequency and mode.<br><br>
<b>Send raw signal to another program</b> streams the radio's IQ over TCP or UDP in SDR++'s format, with the
bandwidth it needs shown up front.<br><br>
Both are <b>off until you turn them on and listen on this computer only</b>. Letting other computers connect takes an
explicit, plain-language confirmation whose default answer is "Keep it on this computer". Connections are capped,
every wait has a deadline, and the DSP thread never waits on the network.
<br><br>
<b>rtl_tcp</b> is supported as a source, so a dongle on another PC works too.
</td>
</tr>
</table>

### Made for everyone

- **Screen reader and keyboard.** Controls have Narrator names, regions are reachable with **F6**, there are
  keyboard shortcuts for the common actions, and the whole window can be used without a mouse.
- **High contrast, big text, less motion.** The text size can be raised to 200% without clipping, the waterfall has a
  high-contrast rendering, and animations follow the Windows setting.
- **Ready for translation.** Every piece of text in the interface lives in a help pack with a per-key fallback
  to English, and numbers follow your regional format. The first real translation is on the [roadmap](#roadmap).

<table>
<tr>
<td width="50%"><img src="docs/images/text-200.png" alt="ZeeSDR with text scaled to 200 percent: the toolbar and Radio section still fit and wrap"><br><sub>Text at 200%.</sub></td>
<td width="50%"><img src="docs/images/high-contrast-test.png" alt="ZeeSDR in its high-contrast test mode, with a black and white waterfall"><br><sub>The waterfall's high-contrast mode.</sub></td>
</tr>
</table>

<sub>These two pictures come from the app's own switches for them (`--text-scale`, `--high-contrast-test`). Real
Windows high-contrast themes and the Windows text-size setting are checked by hand, not by these screenshots.</sub>

ZeeSDR starts in a light theme. A dark theme, or one that follows Windows, is a choice under **Settings, Advanced, Appearance, Theme**:

<p align="center"><img src="docs/images/main-dark.png" width="760" alt="ZeeSDR in the dark theme"></p>

### A toolbar that adapts to the source

<p align="center"><img src="docs/images/toolbar-gain.png" alt="The toolbar with the RTL-SDR source selected, showing the Auto gain switch beside the mode and preset pickers"></p>

Start/Stop, source, frequency, mode, a **Record** button, the preset picker, search, and, for a source that has
gain, a labelled **Gain** control (an Auto switch, plus a slider when you turn Auto off) with a **Squelch** switch and slider beside it. As the window narrows, items move into a **More** menu.

### Out of the box

- **Installer and portable zip**, with the .NET runtime, the Windows App SDK and the VC++ runtime included.
- **Driver helper**: installs Windows' own WinUSB driver on your dongle, with an explained permission prompt.
- **Bundled source.** Every release carries the complete corresponding source for the GPL, plus third-party notices.
- **Crash-safe logs** (kept 7 days, on your PC only), an unclean-exit notice, and an **About** box with a **Copy
  details** button for bug reports.
- **Import from SDR++**: brings your SDR++ settings, frequency lists, palettes and band plans across.

<p align="center"><img src="docs/images/about.png" width="760" alt="The About dialog with the version, author, licence, source and credit to SDR++"></p>

## ZeeSDR and SDR++

ZeeSDR **is built on SDR++**. Its radio engine, DSP, source and decoder modules come from
[SDR++ by Alexandre Rouma](https://github.com/AlexandreRouma/SDRPlusPlus) and its contributors: that is a
remarkable piece of work, and ZeeSDR would not exist without it. ZeeSDR does not try to replace SDR++. It asks a
narrower question: *what would an SDR program look like if it were designed for a Windows user who has just plugged
in a dongle?*

| | **ZeeSDR** | **SDR++** |
|---|---|---|
| Hardware support | **RTL-SDR only today** (USB, `rtl_tcp`, recordings). Others are planned | **Far wider**: Airspy, HackRF, SDRplay, BladeRF, LimeSDR, PlutoSDR, USRP, SoapySDR and more |
| Platforms | Windows 10 and 11 (x64) | Windows, Linux, macOS, Android |
| Maturity and community | New; one author | Mature, large user base, active community |
| Plugins and modules | A fixed set of built-in modules | A module system that others extend |
| Getting started | Task presets ("What are you listening to?"), a first-run wizard, explained driver install | Choose and configure modules and settings yourself |
| Help | Four-part help on every setting, F1, tooltips, TeachingTips, a live coach | Documentation and wiki |
| User interface | Native WinUI 3 shell, Windows look and feel, Simple and Advanced views | Cross-platform Dear ImGui interface |
| Waterfall | Direct3D 11 renderer, 7 colour schemes, band-plan strip, bookmark and signal labels | OpenGL waterfall |
| Accessibility | Narrator names, F6 regions, keyboard-only use, high-contrast waterfall, 200% text, reduced motion | Not a stated goal |
| Localisation | Every string in a pack, culture-aware numbers; no translation shipped yet | English interface text |
| Band plans | Ships a New Zealand plan with plain-language hints; imports SDR++ plans | Band plan files |
| Station names | Names stations from RDS or from your lists, on the waterfall and the toolbar; **Find FM stations** | Frequency Manager lists |
| Finding signals | **Signal Finder** with chips, list and snapping | Scanner module |
| Noise reduction | **Reduce hiss &amp; static**: hiss reducer, crackle remover, treble cut, whistle remover | IF noise reduction, high-pass and low-pass |
| rigctl | Server, off by default, loopback-only, **confirm-to-allow-LAN** guard | Server and client |
| Decoders | POCSAG pagers, VOR compass, ISS pictures (SSTV), APRS, Meteor LRPT (experimental, 72k only) | POCSAG, M17, Meteor, VOR, weather satellites, and several experimental ones |
| Server mode | Not yet | SDR++ server and client |
| Licence | GPLv3 | GPLv3 |

The SDR++ column is taken from the SDR++ source bundled under `engine/sdrpp` and its public project page; if you
spot something out of date, please open an issue. If you own a HackRF or an Airspy, or you use Linux, **SDR++ is the
right tool today**, and a great one.

## Quick start

1. **Download** the installer (`ZeeSDR-<version>-win-x64-setup.exe`) or the portable zip
   (`ZeeSDR-<version>-win-x64-portable.zip`) from the project's releases page.
   The project page is <https://github.com/TheZeekA/ZeeSDR> (the repository is private until the first public release).
2. **Run it.** The builds are not code-signed yet, so Windows SmartScreen shows "Windows protected your PC": choose
   **More info**, then **Run anyway**. (For the zip, right-click it, choose Properties and tick **Unblock** first.)
3. **Plug in your RTL-SDR** and start ZeeSDR. The first-run wizard checks for the dongle and, if Windows has no driver
   for it, explains the one permission prompt and installs it. If you have used SDR++, SDR# or Zadig with this dongle
   before, the driver is already there.
4. **Pick "What are you listening to?"**, press **Start**, and click a bright stripe on the waterfall.

The full guide, including where settings live and how to uninstall, is in [docs/INSTALL.md](docs/INSTALL.md).

**System requirements:** Windows 10 version 1809 or later, or Windows 11, 64-bit (x64), and a graphics adapter that
supports Direct3D 11 (a software adapter can be chosen with `--adapter warp`). Nothing else to install: the .NET
runtime, the Windows App SDK and the Visual C++ runtime are included. **Hardware:** an RTL-SDR dongle for live radio, or
play back an IQ recording with no hardware at all.

## How it fits together

<p align="center"><img src="docs/images/architecture.svg" width="860" alt="Diagram: the RTL-SDR feeds the C++ engine zeesdr_core.dll, built on SDR++. The WinUI 3 app ZeeSDR.exe controls it through a C ABI and draws the waterfall with the Direct3D 11 renderer zeesdr_render.dll."></p>

The engine is a headless C++ library with a C interface (`zeesdr_engine.h`), so other programs can use it too (see
[docs/BUILDING.md](docs/BUILDING.md)). The renderer is a separate Direct3D 11 library. The app is a thin WinUI 3 shell
that builds its settings screens from the engine's own descriptions of its settings.

## Roadmap

What exists is above. Here is what does **not** exist yet.

- **Only the RTL-SDR is supported today.** Support for other radios (the engine inherits SDR++'s source modules) is
  planned but not started; the owner can test an RTL-SDR only. Nothing else is claimed to work.
- **Weather-satellite pictures** are experimental: Meteor LRPT at 72 000 symbols a second only, not confirmed on a real pass, and there is no weather-satellite preset.
- **ADS-B aircraft positions** are not decoded. For those, use a dedicated tool such as dump1090 or readsb with your RTL-SDR (close ZeeSDR first).
- **More decoders** (FLEX pagers, M17, a constellation view) are planned.
- **A first real translation**, an ARM64 build, a code-signed installer, MSIX and winget packaging are planned.
- **Other platforms** (Linux, macOS) are not planned.

The detailed plan and what each phase delivered is in [docs/superpowers/plans/ROADMAP.md](docs/superpowers/plans/ROADMAP.md).

## Privacy

ZeeSDR has no accounts, no analytics, no telemetry and no automatic update check. Searching the app and engine source for network
code finds only these things, all started by you:

- the **rtl_tcp** source, which connects to the host you type;
- the **rigctl server** and **IQ exporter**, which are off by default and listen on this computer only until you confirm
  "Allow other computers";
- the **Update satellite data** button in the Satellites section, which connects to celestrak.org (HTTPS, no personal data
  sent) only when you press it and confirm;
- links in the About box and the driver dialog (the project page, the licence, SDR++, Zadig) that open your browser only
  when you click them.

Settings, bookmarks and logs stay on your PC (`%APPDATA%\ZeeSDR` and `%LOCALAPPDATA%\ZeeSDR\logs`). Pager messages are
kept in memory only. Nothing is uploaded; if you report a bug you choose what to paste.

## Credits and licence

- **SDR++** by [Alexandre Rouma](https://github.com/AlexandreRouma/SDRPlusPlus) and contributors: the radio engine, DSP
  and many modules. ZeeSDR carries SDR++'s licence and its credit in the About box.
- ZeeSDR is written by **Teddy Jones** (<teddyjones@outlook.co.nz>).
- Licensed under the **GNU General Public License, version 3** ([LICENSE](LICENSE)). An additional permission under
  GPLv3 section 7 (linking with the Microsoft WinUI, Windows App SDK and .NET runtime components) is in
  [docs/ADDITIONAL-PERMISSIONS.md](docs/ADDITIONAL-PERMISSIONS.md).
- **Microsoft components.** ZeeSDR ships the Microsoft WinUI, Windows App SDK, WebView2, .NET and Visual C++ runtimes
  under their own licences, with Microsoft's copyright notices and licence texts in `THIRD-PARTY-NOTICES.txt`. Windows,
  WinUI, WebView2, .NET and Visual C++ are trademarks of Microsoft Corporation; ZeeSDR is an independent project, not
  affiliated with or endorsed by Microsoft.
- **Source:** every release (installer and portable zip) bundles the complete corresponding source in a `source` folder
  (see `README-SOURCE.txt` there); the repository is at <https://github.com/TheZeekA/ZeeSDR>. Third-party licences are in
  [`licenses/`](licenses) and in About, Licences.

## Building from source

Short version (full instructions, options, packaging and the test suites are in [docs/BUILDING.md](docs/BUILDING.md)):

```powershell
scripts/bootstrap.ps1                          # once: build tools, CMake, Ninja, .NET 10 SDK, vcpkg
. scripts/devshell.ps1                         # in every new shell
scripts/build-app.ps1 -Configuration Release   # native engine and renderer, then the WinUI 3 app
scripts/test-app.ps1 -Configuration Release    # Shell, Native and App tests (no hardware needed)
```

The screenshots in this README are retaken with `scripts/capture-readme-screens.ps1` (see the header of that script).

## Contributing and bug reports

Issues and pull requests are welcome on the [project page](https://github.com/TheZeekA/ZeeSDR). For a bug report, open
**About** and press **Copy details**, then paste the result into the issue: it holds the version and build information.
Add what you did and what you expected; if the app crashed, attach the newest file from `%LOCALAPPDATA%\ZeeSDR\logs`
after looking it over. Please do not paste pager messages or anything private.

## Contact

Teddy Jones, <teddyjones@outlook.co.nz>.
