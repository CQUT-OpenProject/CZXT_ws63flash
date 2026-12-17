# CZXT_ws63flash

English | [简体中文](README.md)

This independently maintained fork of [ws63flash](https://github.com/goodspeed34/ws63flash) targets BearPi-Pico H3863 (WS63). We revisited the BurnTool serial protocol and kept the upstream CLI.

[Changelog](CHANGELOG.md) · [Protocol notes (Chinese)](docs/protocol.md)

## Build with CMake

Requirements: CMake 3.16+ and a C11 compiler (MSVC on Windows; GCC or Clang on Linux/macOS).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Windows release binaries use the static MSVC runtime (`/MT`) and do not depend on MSYS2, Qt, `libburn.dll`, or the VC++ redistributable:

- `ws63flash.exe`
- `ws63fwpkg.exe`
- `ws63sign.exe`

To install into a local directory, run `cmake --install build --config Release --prefix ./install`.

## Usage

Flash an fwpkg:

```sh
ws63flash --flash COM3 path/to/fwpkg
ws63flash --flash /dev/ttyUSB0 /path/to/fwpkg
```

Use 921600 baud:

```sh
ws63flash -b921600 --flash COM3 path/to/fwpkg
```

Flash selected images (loaderBoot is always included automatically):

```sh
ws63flash --flash COM3 path/to/fwpkg ws63-liteos-app-sign.bin
```

Write raw binaries to explicit addresses, or erase the whole flash:

```sh
ws63flash --write COM3 root_loaderboot_sign.bin ws63-liteos-app-sign.bin@0x230000
ws63flash --erase COM3
```

Options: `-b`/`--baud`, `--late-baud`, `-v`/`--verbose`, `--help`, `--version`. On Windows, `COM3` is automatically opened as `\\.\COM3`.

Firmware package helper:

```sh
ws63fwpkg --build LOADERBOOT [BIN@ADDR...] --out out.fwpkg
ws63fwpkg --inject in.fwpkg BIN@ADDR --out out.fwpkg
```

## Safety and accuracy fixes

- Package erase sizes use each image's `burn_size`, rounded up to 4 KiB for ordinary flash images. `0` means no erase; `0xFFFFFFFF` means whole-chip erase. The incorrect 8 KiB length rounding was removed.
- Before transferring loaderBoot, the tool checks write and aligned erase ranges for all ordinary flash images. Package parsing rejects undocumented erase values from `0xF0FFFFFF` through `0xFFFFFFFE`.
- Raw `--write` images have no `burn_size`, so their erase length is aligned up to 4 KiB.
- Every SEBOOT frame validates magic, length, type/complement, and CRC16/XMODEM; ACK results and timeouts are checked.
- On H3863 boards with only a RST button, handshake frames are streamed every 10 ms to catch the short ROM boot window.
- Each `DOWNLOAD` waits for the post-erase ACK and then for the bootloader's image-complete ACK after YMODEM closes.
- YMODEM retries on NAK/timeout, reports short reads and write failures, and cannot spin forever.
- All firmware, package, and signing files use binary mode. `--inject` uses explicit little-endian encoding instead of writing host structs.
- fwpkg parsing and injection validate table CRC, bounds, 32-bit address wrap, duplicate names, and unsafe same-file overwrites.

## Important limitations

Non-destructive hardware validation has been completed on an H3863 board (CH340, `COM3`, RST-only): handshake, loaderBoot RAM upload, YMODEM, 921600 late-baud switching, and reset all passed. Actual Flash erase/write has not yet been verified; before writing, use known-good firmware matching the board and keep a recovery method available.

`ws63sign` preserves the upstream reverse implementation's behavior: it writes the 0x300-byte metadata header, code length, SHA-256 hash, and 16-byte zero padding, while leaving the public-key, certificate, and vendor ECC signature areas zero. It is not a complete secure-boot signer with the vendor private key; `--write-program` relies on this behavior. Production secure-boot images must be signed with the official signing chain.

## Acknowledgments

Gong Zhile <gongzl@stu.hebust.edu.cn> wrote and maintained the upstream project.
qi-xmu contributed macOS improvements. HiFoss Community sponsored the hardware.

## License

GNU GPL v3 or later. See [LICENSE](LICENSE).
