# FT8/FT4 encoder against WSJT-X

`compare.py` packs about 6,200 messages with AetherSDR's encoder (`Ft8Pack77`, `Ft4Encode`) and with WSJT-X's own `ft8code`
and `ft4code`, and compares the message type, the text a receiver would read, the 77 bits and the tones of both modes. Run it
after a change to the encoder. It isn't part of the default build or of CI.

**Needs** a build of WSJT-X 3.0.2: its installer leaves `ft4code` out.

**Run**

```sh
cmake --build build --target ft8_encode
python3 tools/ft8-encoder/compare.py --driver build/ft8_encode --wsjtx <WSJT-X build folder>
```

It exits 1 when any message packs differently. `--golden tests/data/ft8_encoder_golden.tsv` writes the sample that
`ft8_encoder_test` checks, up to 60 messages of each type.

For some malformed messages, WSJT-X's packer uses a variable that it never set, so its answer depends on what was left in
memory. The encoder refuses those messages, and the comparison leaves them out.

**Results, 2026-12-23**, WSJT-X 3.0.2 on macOS: 6,228 messages, none packed differently, 338 left out.
