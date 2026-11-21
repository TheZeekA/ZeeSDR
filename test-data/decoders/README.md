<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Decoder test data

## pocsag-synthetic-48k.wav

- **Synthetic.** It contains no real pager traffic.
- It was made by ZeeSDR's own test encoder (`engine/tests/support/pocsag_encoder.h`): one 1200-baud POCSAG
  alphanumeric page, "ZEESDR TEST 1", to the made-up pager number 1234567, function 3.
- Format: 16-bit IQ WAV, 48 000 samples a second, about 1.9 s long.
- The page is 12.5 kHz above the recording's centre, with ±4.5 kHz FSK (binary 1 = the lower tone, ITU-R M.584)
  and a little added noise.
- To regenerate it:
  `zeesdr_module_tests --gtest_filter=Pager.FixtureDecodesThroughFileSource --write-fixture`
- Used by `Pager.FixtureDecodesThroughFileSource`, and later by the app self-test step `pager-decode`.

## Real recordings
There are none. Every pager test uses synthetic baseband made by `engine/tests/support/pocsag_encoder.h`. The first
verification against a real paging channel is still open (owner [HW] item P1).
