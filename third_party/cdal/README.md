# Vendored CDAL & BSX Build Headers

This directory contains unmodified upstream interface declaration headers from [cdal-dev/CDAL](https://github.com/cdal-dev/CDAL) pinned to commit `a06ccf7725ea8a900046f446412fb6ee234ea5d6` and verified against SHA-256 digests during CMake configuration.

## Included Files & Licensing

All files in this directory remain under the **CDAL and BSX Source-Available License 1.0** (`LicenseRef-CDAL-BSX-Source-Available-1.0`) with upstream copyright, SPDX, and `LICENSE` notices intact. They are **not** relicensed to MIT.

- `bsx/include/bsx/bsx.h`: unmodified upstream header included as a build dependency under sections 2(c) and 4.
- `bsx/include/bsx/external_menu.h`: unmodified upstream header included as a build dependency under sections 2(c) and 4.
- `bsx/include/bsx/status.h`: unmodified upstream header included as a build dependency under sections 2(c) and 4.
- `bsx/lua/service.h`: unmodified upstream header included as a build dependency under express section 3 authorization from project maintainer Ratty123 on the same terms as sections 2(c) and 4.
- `LICENSE`: unmodified upstream license text.

Official CDAL and BSX runtimes are installed separately by users and are never bundled here. Crimson Mod Menu's independently written BSX Lua bridge, CDAL interop layer, Lua SDK, and example mod remain under the project's MIT license under section 2(b).
