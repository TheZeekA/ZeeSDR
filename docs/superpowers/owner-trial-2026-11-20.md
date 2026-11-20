# Tonight's hardware trial: ZeeSDR 0.2.0-beta.1

You need the RTL-SDR and an antenna. Each item says what to do and what you should see. Skip any you don't use, such as WSJT-X or Gpredict. For anything that doesn't behave as described, note the item number and what happened.

**Install:** `G:\ZeeSDR-wt\release-trial\out\ZeeSDR-0.2.0-beta.1-win-x64-setup.exe`. There is also a portable zip next to it. The installer isn't signed, so SmartScreen will warn you: choose **More info → Run anyway**.

## A. First run and driver
1. Start ZeeSDR with the RTL-SDR plugged in. The first-run wizard appears.
2. If the wizard says the driver is missing, click **Install driver** and accept the Windows admin prompt (UAC). The radio should be found afterwards.
3. On the wizard's "What are you listening to?" page, use the keyboard only: arrow keys and End should move through the list. Pick **FM broadcast**, then Finish.

## B. FM station names
4. Press **Start** and tune to a strong FM station. Within a few seconds its name (from RDS) appears next to the frequency, e.g. "· MORE FM". Hovering it shows the song or programme text.
5. Hop between several stations quickly. The name disappears straight away and the new one appears. You should **never** see two stations' names mixed together.
6. **Find FM stations** (Bookmarks ⋯ menu, or Ctrl+K and type "find"):
   - Press Start. It sweeps the band in about 3 minutes and lists stations with their names.
   - Save the list. Names then show on the waterfall and beside the frequency even for stations without RDS.
   - Afterwards the radio should be back exactly where it was: same frequency and mode.
7. Try **Stop and keep these** halfway through a sweep. Then try closing the app halfway through a sweep and reopening it: your settings should be unchanged.

## C. Your lists
8. Bookmarks → offer of starter lists. Add **Marine VHF** and **UHF CB (NZ/AU)**. Check that marine channel 16 is at 156.800 MHz and UHF CB channel 5 at 476.525 MHz, and that traffic is where the list says.
9. Edit a bookmark's notes only. Its frequency must not change, even for odd frequencies like 476.4375 MHz.
10. Import your SDR++ frequency list (`frequency_manager_config.json`). Export a list "For SDR++" and load it in SDR++. Export as CSV and open it in Excel: there should be no formulas.
11. Check the New Zealand band plan on the waterfall (band colours and the plain-language band hints).

## D. Recorder
12. Press **Record** (or Ctrl+R) on an FM station for about a minute.
    - The status bar shows time and size. Click it to stop.
    - The file is named after the station.
    - Recordings → **Play** opens it in Windows.
13. Set the recorder to raw signal (IQ, Advanced settings) and record 30 s.
    - Check that the size estimate looks right.
    - Then **Play in ZeeSDR** and press Start. You should hear the same station at the same frequency.
14. Recordings → **Open folder** opens `ZeeSDR Recordings` in your user folder.
15. Optional: set the recordings folder to a USB stick and pull it out mid-recording. You should get a plain message, and the file plays up to the moment it stopped.

## E. Scanner
16. With the FM preset, run Find FM stations (item 6). That is the range scanner. Note whether it stops on noise or on real stations, and whether it skips weak ones. The automatic level needs tuning on real hardware.

## F. WSJT-X / Gpredict / fldigi (only if you use them)
17. Settings → Advanced → **Connections** → Rigctl Server → turn it on.
18. **WSJT-X:** Settings → Radio → Rig "Hamlib NET rigctl", network server `127.0.0.1:4532`. **Test CAT** should pass. Changing the band in WSJT-X should retune ZeeSDR.
19. **Gpredict:** add a radio on 127.0.0.1:4532 and run Doppler tracking on a pass. ZeeSDR's frequency should follow.
20. **fldigi:** Hamlib NET rigctl. The frequency follows ZeeSDR's.
21. Turn on **Allow other computers**. A plain warning appears first, and Windows Firewall will ask: choose *Private networks*. Connect from another PC if you have one. Turn it off again, and that connection should drop at once.

## G. General
22. Narrow and widen the window. No toolbar buttons should disappear; overflow items go into the "More" menu.
23. Close the app while recording, while a sweep runs, and while WSJT-X is connected. Each time it should close cleanly and reopen normally.

## H. Pager and VOR decoders (the next build, not 0.2.0-beta.1)
These need a build made after Phase 4a; 0.2.0-beta.1 doesn't have them. The Decoders section is in the settings panel (it starts collapsed).
- **P1. Pager messages.** Pick the **Pagers** preset and find a channel with short chirping bursts. In the Decoders section press **Turn on** on the Pager decoder.
  - A notice about pager privacy appears first. **Cancel** leaves it off; **I understand** turns it on, and the notice doesn't come back.
  - Messages appear in the output pane under the waterfall, newest first, with the time, pager number, kind, speed and text.
  - Note which speeds (512, 1200, 2400 baud) you see, and whether any message looks garbled.
  - There must be no way to copy, save or select a message. Turn the decoder off: the messages disappear. Reopen ZeeSDR: none come back.
- **P2. The wording.** Read the notice and the Pagers preset's note. Are they right for New Zealand law? Pager messages are private: it is against the law to use or pass on one you weren't meant to receive. Tell us any change.
- **P3. Follow the radio.** With a decoder on, tune the radio quickly up and down. The decoder's marker on the spectrum follows. Drag the decoder's marker by hand: following stops, and a message says so.
- **P4. VOR.** Near an airport, pick **Airport beacons (VOR)**, tune a beacon you can hear (108–117.95 MHz), and turn on the airport beacon decoder. The compass shows the radial, the direction from the beacon to you. Compare it with a map.
## Known limits in this build
- Meteor satellite pictures, pager and VOR decoders aren't in this build. Pager and VOR are in the next build (section H); Meteor comes later.
- Multiple receivers, network audio and the SDR++ server mode come in a later step.
- The station name only shows on the toolbar when there's room. Maximise the window if you don't see it.
