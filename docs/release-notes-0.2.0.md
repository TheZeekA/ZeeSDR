# ZeeSDR 0.2.0 release notes

ZeeSDR 0.2.0 is the first stable release. It is a Windows 10/11 (x64) receiver for the RTL-SDR, built on the radio
engine of SDR++, with a WinUI 3 shell and a Direct3D 11 waterfall. This page says what is in it and, just as
importantly, what has and has not been checked.

## What is in 0.2.0

- **Start from what you want to hear.** Task presets ("What are you listening to?"), a first-run wizard with an
  explained driver install, and four-part help on every setting (tooltip, info button, F1).
- **Find and name stations.** Bookmarks in coloured lists, starter lists, CSV / ZeeSDR / SDR++ import and export, band
  plans, **Find FM stations**, station names from RDS or from your lists, and a **Signal Finder**.
- **Cleaner sound.** *Reduce hiss & static*.
- **Record, scan, decode.** Recorder (sound or raw IQ), Scanner, POCSAG pagers, VOR compass, ISS pictures (SSTV), APRS
  positions and messages, and Meteor weather pictures (experimental, see below).
- **Satellites.** Pass predictions from orbit data bundled with the app, an opt-in **Update satellite data** button, and
  **Tune and start** with an optional Doppler follower.
- **Plays well with other programs.** rigctl server and a raw-signal (IQ) exporter, both off by default and
  loopback-only until you confirm "Allow other computers".
- **Made for everyone.** Narrator names, F6 regions, keyboard-only use, high contrast, text size up to 200%, reduced
  motion, culture-aware numbers, and every piece of interface text in a pack ready for translation (no translation is
  shipped yet; the sentences that view models show now come from the pack too).
- **Source and licence.** GPLv3 with a section 7 additional permission for the Microsoft components. Every installer
  and portable zip bundles the complete corresponding source.

## Known limits (please read)

**Hardware.** Only the RTL-SDR (USB or `rtl_tcp`) and IQ recordings are supported. Other radios are not claimed to work.

**Not confirmed on real signals.** The author has an RTL-SDR and no guaranteed antenna set-up for these. They were tested
with generated and recorded test signals only, so treat a silent result as "unconfirmed", not as proof of a fault:

- **Meteor weather pictures (LRPT) are experimental.** Only the 72 000 symbols-a-second signal is decoded. Satellites
  that send at 80 000 symbols a second (a different, interleaved layout) show no picture. Not confirmed on a real pass.
- **SSTV (ISS pictures)** and **APRS (AFSK 1200, AX.25)** decoders: tested with generated signals, not confirmed on
  real traffic.
- **POCSAG pagers**: speed detection and message decoding were fixed against generated signals; FLEX is not supported;
  not confirmed on real pager traffic.
- **Doppler following** (Satellites, Tune and start): checked against a fake radio in tests; not confirmed on a real pass.
  It moves the selected VFO only, and it pauses if you retune by hand.
- **Update satellite data**: the download, size limits and certificate handling are tested against a scripted stand-in for the server; it has not been run against celestrak.org by the author. If it fails, ZeeSDR keeps the
  bundled data. Pass times drift as the orbit data ages; ZeeSDR warns after one and two weeks.

**Not included.** ADS-B aircraft positions (use dump1090 or readsb), FLEX pagers, M17, a weather-satellite preset, a
real translation, an ARM64 build, a code-signed installer, MSIX and winget packaging.

**Layout.** At 200% text with the pseudo-locale (wide test strings) a few side-panel buttons and some dialogs do not wrap
and can clip. Empty-box hints can clip in the file and folder setting boxes. English at normal and 200% text is fine.

**Installer.** The installer and zip are not code-signed, so Windows SmartScreen warns on first run: choose
**More info**, then **Run anyway**. The portable zip should be unblocked first (Properties, **Unblock**).

## Privacy

No accounts, analytics, telemetry or automatic update check. The only network connections are the ones you start:
`rtl_tcp` to the host you type, the rigctl server and IQ exporter you switch on, the browser links you click, and the
**Update satellite data** button (celestrak.org over HTTPS, nothing about you or your location is sent). APRS and pager
content is kept in memory only.
