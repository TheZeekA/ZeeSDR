<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# SGP4 verification vectors

These two files are the published verification set for SGP4/SDP4 that accompanies

> D. A. Vallado, P. Crawford, R. Hujsak and T. S. Kelso, "Revisiting Spacetrack Report #3", AIAA 2006-6753.

- `sgp4-ver.tle`: 33 test records (the original `SGP4-VER.TLE`): two element lines per record followed, after column 69, by
  the start, stop and step times in minutes. Near-earth and deep-space cases, resonant orbits, decayed and invalid
  satellites. Three records (33333, 33334, 33335) are error-code probes whose checksum digit is not valid; the tests parse
  those with the checksum check switched off, everything else with it on.
- `sgp4-ver-expected.txt`: the published results (the original `tcppver.out`): one block per record, one row per time
  (minutes since epoch, TEME position in km, velocity in km/s, then derived elements that the tests ignore).
  For record 33334 the published single row is stale output of the previous record (the model refuses that orbit).

They were fetched once, unchanged, from a public copy of the paper's distribution and are used only by
`engine/tests/orbit_sgp4_test.cpp`; they are test data and are not shipped. ZeeSDR's own SGP4
(`engine/zeesdr/orbit/sgp4.cpp`) was written from the published equations and no third-party source was copied; the
tolerance of the tests is 1e-5 km on position and 1e-8 km/s on velocity.
