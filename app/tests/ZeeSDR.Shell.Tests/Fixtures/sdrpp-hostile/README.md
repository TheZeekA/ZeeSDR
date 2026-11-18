<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# sdrpp-hostile

This folder is empty on purpose. `SdrppImporterTests.HostileFolderYieldsWarningsOnly` writes the hostile SDR++ files
into a temporary folder at test time (a 50 MB `config.json` is too large to commit):

- `config.json` of 50 MB
- `radio_config.json` nested 10 000 deep
- `rtl_sdr_config.json` with every value of the wrong type
- `audio_sink_config.json` with a bare `NaN` (not valid JSON)
- `frequency_manager_config.json` with 10 000 bookmarks, `NaN`, `null` and `1e300` frequencies and lone surrogates
- `res/bandplans/x.json` with a band whose `start` is above its `end`
