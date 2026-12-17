# Changelog

## Unreleased (CZXT fork)

- Switched to a CMake-only build. See [build instructions](README_EN.md) for migration from Autotools.
- Added native Windows, macOS and Linux builds, offline regression tests and Windows packaging.
- Updated H3863 handshakes, frame checks, erase sizing and YMODEM retries.
- Validate every ordinary flash image before transfer and reject undocumented erase values.
- Hardened binary file handling, package parsing and injection.

## [Upstream](https://github.com/goodspeed34/ws63flash) releases

### 0.3.1 (2025-08-13) — Fully Equipped

**Major New Features**

* Support injecting binaries to a fwpkg.
* Support signing/flashing a program machine code.
* Support erasing without providing a loaderboot bin.

### 0.2.3 (2025-01-26) — Yisi

**Major New Features**

* Support non-POSIX flashing baudrate on MacOS (Thanks for qi-xmu's PR#3).

**Improvements**

* Support automatic reset after flashing.

### 0.2.2 (2024-12-13) — Nostalgia

**Major New Features**

* Support baudrate negotiation during handshake, Enable baudrate
  switching for Hi2821, Hi3861...
* Provide static builds for linux x86_64 and packed deb package.

**Improvements**

* Default to the old baudrate negotiation method for compatibility

### 0.2.1 (2024-11-16) — Beyond~~~

**Major New Features**

* Support writing bin(s) to specific address

**Improvements**

* Create Chinese README and default to the Chinese Ver.
* Update README and ws63flash(1) manual

**Bug Fixes**

* Fixed compilation error on OpenBSD

### 0.2.0 (2024-10-09) — Improvement > BurnTool

**Major New Features**

* Adopting new command line style ([OPTIONS...] [VERB] ...)
* Support erasing flash

**Bug Fixes**

* Fixed baud option not applied on 0.1.0

**Improvements**

* Support displaying percentage of progress instead of printing dots
* Make the receiving of command frame more robust

**Deprecations/Removals**

* Removed erase size table, aligned erase size to 2K

### 0.1.0 (2024-10-06) — Initial Release for ws63flash

**Major New Features**

* Support basic fwpkg flashing
* Support on MSYS/CYGWIN and POSIX environments.
