<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Satellite data shipped with ZeeSDR

- `satellites.json`: the satellites ZeeSDR lists, with downlink frequencies, an honest "can ZeeSDR decode this?" flag
  (`pictures`, `decoder`, `listen` or `none`), a plain `why` sentence and a `verifiedOn` date. A downlink may carry its own
  `decode`, `decoder` and `preset` (the ISS has voice, pictures and packets on two frequencies). `retired: true` entries are never
  listed; they only let the help say why NOAA's picture satellites are missing. The sources of each frequency are in the
  appendix of `docs/superpowers/plans/2026-11-22-phase4c-pass-prediction.md`.
- `tle-snapshot.txt`: the orbit data (TLE, a short text description of an orbit) of the catalog's satellites, from
  celestrak.org, with the snapshot date on the first line. It goes stale: refresh it at every release with
  `scripts/make-tle-snapshot.ps1` (run by hand by the maintainer; it is the only script that uses the network, and neither
  tests nor CI run it).
- `cities.json`: towns and cities (New Zealand first) with coordinates rounded to 2 decimals, for the location picker. These are
  public facts written by hand.

Anything that cannot be checked against a public listing (SatNOGS DB, AMSAT status, WMO OSCAR) is left out, not guessed.
