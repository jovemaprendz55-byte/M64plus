# Third-party software

## Mupen64Plus-Next (Libretro core)
- Upstream: https://github.com/libretro/mupen64plus-libretro-nx
- Pinned source revision: `8623e490a8773fcb6c10f424cebbdb0ac44e88ea`
- License: GNU General Public License, version 2 (GPL-2.0-only).
- The Android build packages this core for ARM64. Its source and license must remain available with distributed builds.

## ParaLLEl-RDP
- Included in the Mupen64Plus-Next source tree.
- Upstream project: https://github.com/Themaister/parallel-rdp
- License: MIT. See `licenses/ParaLLEl-RDP-LICENSE-MIT.txt`.

The M64plus project must comply with the GPL-2.0 obligations when distributing the combined application and the Mupen64Plus-Next core. Keep corresponding source code and notices available to recipients.


## LoopGamer Vulkan frontend reference
- Upstream: https://github.com/bugaram/loopgamer
- File adapted: `android/app/src/main/cpp/libretro_vulkan.cpp`
- Upstream license: MIT. The MIT license notice is included at `licenses/LoopGamer-MIT-LICENSE.txt`.
- This frontend implementation is used as a Vulkan/libretro integration component; LoopGamer's application and unrelated code are not included.


## libretro API header
- Upstream: https://github.com/libretro/RetroArch/blob/master/libretro-common/include/libretro.h
- License: MIT (license statement is included in the header itself).
- Used for the public libretro ABI declarations in the Android frontend.
