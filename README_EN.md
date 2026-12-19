# CZXT_ws63flash

English | [简体中文](README.md)

This independently maintained fork of [ws63flash](https://github.com/goodspeed34/ws63flash) targets BearPi-Pico H3863 (WS63). We revisited the BurnTool serial protocol and merged the utilities into a single CLI.

[Changelog](https://github.com/CQUT-OpenProject/CZXT_ws63flash/releases) · [Protocol notes (Chinese)](docs/protocol.md)

## Downloads and releases

[GitHub Releases](https://github.com/CQUT-OpenProject/CZXT_ws63flash/releases) provides static Linux amd64 and arm64 binaries, macOS arm64 and Windows amd64 executables, and `SHA256SUMS`. On Linux, download the binary and manifest into the same directory and run:

```sh
sha256sum --check --ignore-missing SHA256SUMS
chmod +x ws63flash-linux-amd64
./ws63flash-linux-amd64 help
```

To release, update the CMake project version and push a matching `vX.Y.Z` tag such as `v0.4.0`. GitHub Actions builds, tests and checks the executable version on all four targets before generating checksums and publishing the release.

## Build with CMake

Requirements: CMake 3.16+ and a C11 compiler (MSVC on Windows; GCC or Clang on Linux/macOS).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Only `ws63flash` is installed. Windows uses the static runtime. Python 3 is optional for integration tests and unnecessary at runtime.

## CLI

Run `ws63flash help` to list commands. Use `ws63flash help flash` or `ws63flash flash --help` for usage, protection options and an offline example.

```sh
ws63flash list --json
ws63flash probe COM3 --timeout 15 --retries 1
ws63flash probe COM3 --loader loader.bin -b921600 --late-baud
ws63flash info app.fwpkg --json
ws63flash extract app.fwpkg app.bin --out images
ws63flash extract app.fwpkg --out all-images
ws63flash build loader.bin app.bin@0x230000 --out app.fwpkg
ws63flash inject app.fwpkg extra.bin@0x300000 --out updated.fwpkg
ws63flash sign program.bin --out program.signed
ws63flash flash --dry-run app.fwpkg app.bin --layout board.conf --json
ws63flash flash COM3 app.fwpkg app.bin --layout board.conf
ws63flash write --dry-run loader.bin app.bin@0x230000 --protect 0x0:0x1000
```

- Probe defaults to ROM handshake only. Press RST again to resume boot. Only use a trusted --loader as it executes in RAM before reset. Probe sends no flash commands. Timeout (1–3600 seconds, default 15) and retries (0–10, default 0) apply only to ROM handshake timeouts.
- `flash` and `probe` default to 1,000,000 baud, matching the WS63 profile in BurnTool_H3863; use `-b115200` with an adapter that cannot sustain the faster rate. The handshake still starts at 115200 and switches to the requested rate through the protocol.
- List includes available USB metadata. Info checks table CRC and hashes each image. Extract accepts plain ASCII alphanumeric names with dots, underscores and hyphens and refuses overwrite.
- Use --json with list, info, probe and flashing operations. Check exit status and read diagnostics on stderr. Counts reflect image completion ACKs. The verified field stays false.
- Omit PORT with --dry-run. No serial access occurs. Omitting image names selects all normal flash entries. Check board compatibility and recovery options before writing.

## Partition protection

Illustrative syntax only. Supply hexadecimal byte capacity and physical ranges from the actual SDK layout. Partition IDs are not addresses.

```ini
# board.conf
size=0x400000
protect=0x0:0x1000
protect=0x3F8000:0x8000
```

Supply one size and any number of protect lines. Repeat --protect START:LENGTH for additional ranges. Without --layout, physical capacity is unknown. Address overflow, overlap, explicit protection and 4 KiB erase start alignment are still checked. Whole-chip erase requires `ws63flash erase PORT --allow-chip-erase`. Package chip erase also requires explicit authorization and must be the first selected flash operation. Any protected range forbids chip erase.

## Safety and accuracy fixes

- Package erase sizes use each image's `burn_size`, rounded up to 4 KiB for ordinary flash images. `0` means no erase; `0xFFFFFFFF` means whole-chip erase. The incorrect 8 KiB length rounding was removed.
- Before transferring loaderBoot, the tool checks write and aligned erase ranges for all ordinary flash images. Package parsing rejects undocumented erase values from `0xF0FFFFFF` through `0xFFFFFFFE`.
- Raw `write` images have no `burn_size`, so their erase length is aligned up to 4 KiB.
- Every SEBOOT frame validates magic, length, type/complement, and CRC16/XMODEM; normal bootloader completion ACKs require `5A A5`, while the ROM handshake `5A 00` is not accepted for erase, write, or reset completion.
- Flashing executes a validated write plan; unknown package image types block flashing, and `flash` and `write` do not re-filter images while executing.
- On H3863 boards with only a RST button, handshake frames are streamed every 10 ms to catch the short ROM boot window.
- Each `DOWNLOAD` waits for the post-erase ACK and then for the bootloader's image-complete ACK after YMODEM closes.
- YMODEM retries on NAK/timeout, reports short reads and write failures, and cannot spin forever.
- All firmware, package, and signing files use binary mode. `inject` uses explicit little-endian encoding instead of writing host structs.
- fwpkg parsing and injection validate table CRC, bounds, 32-bit address wrap, duplicate names, and unsafe same-file overwrites.

## Important limitations

Hardware validation has been completed on an H3863 board using CH340 under Linux: ROM handshake, loaderBoot RAM upload, erase/write of the application partition `[0x230000, 0x470000)`, the image-completion ACK, and reset all passed at 1,000,000 baud. The application booted normally after reset and existing user-partition data remained intact. The older 921600 late-baud path also has a hardware record. Whole-chip erase, full-package recovery, and Windows hardware writes remain unverified; before writing, use known-good firmware matching the board and keep a recovery method available.

`ws63flash sign` preserves the upstream reverse implementation's behavior: it writes the 0x300-byte metadata header, code length, SHA-256 hash, and 16-byte zero padding, while leaving the public-key, certificate, and vendor ECC signature areas zero. It is not a complete secure-boot signer with the vendor private key. Production secure-boot images must be signed with the official signing chain.

## Acknowledgments

Gong Zhile <gongzl@stu.hebust.edu.cn> wrote and maintained the upstream project.
qi-xmu contributed macOS improvements. HiFoss Community sponsored the hardware.

## License

GNU GPL v3 or later. See [LICENSE](LICENSE).
