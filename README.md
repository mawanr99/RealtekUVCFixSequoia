# RealtekUVCFix

Experimental Lilu plugin for enabling the built-in Realtek infrared camera on the Dell Precision 5540 under macOS Tahoe.

## Tested hardware and software

- Dell Precision 5540
- Built-in Realtek IR camera
- USB vendor ID: `0x0BDA`
- USB product ID: `0x58F4`
- UVC version: `0x0150`
- macOS Tahoe 26.5 (Darwin 25.5.0) and 26.6 (25G72, Darwin 25.6.0)
- Intel x86_64 Hackintosh
- Lilu 1.7.2

Dell documents the Precision 5540 infrared camera as an optional camera device separate from the standard HD camera.

## Problem

On the tested Dell Precision 5540, macOS detects the built-in IR camera and exposes its camera formats, but streaming never starts:

- the IR camera LED remains off
- no first video frame is received
- QuickTime, Photo Booth, FaceTime, and other AVFoundation applications wait indefinitely

The camera hardware, USB mapping, endpoints, and MJPEG output were verified independently with a patched build of libuvc.

## Root cause

In the tested macOS Tahoe build, `UVCFamily.framework` calculates the Video Streaming Probe/Commit control length as:

```c
length = bcdUVC >= 0x0101 ? 34 : 26;
```

The Realtek UVC 1.5 camera used by the Dell Precision 5540 requires a 48-byte control block.

RealtekUVCFix changes the runtime logic to:

```c
length = bcdUVC >= 0x0150 ? 48 : 34;
```

## How it works

RealtekUVCFix is a Lilu plugin.

It hooks the shared-cache page validation path (`cs_validate_page`) and replaces verified instruction patterns in the UVC frameworks while the dyld shared cache is mapped:

- Probe/Commit control length in `UVCFamily.framework` (the root cause above)
- IR support: maps the Realtek IR format to `L008`, gives the IR function its own camera ID, corrects the `L008` row width, and filters unilluminated IR frames

Patched pages are file-backed, so macOS can drop them and reload the original bytes from disk. The patches are reapplied on every page-in.

The shared cache is an APFS-compressed file. Once a patched page is resident, macOS cannot page in an evicted neighbour from the same compression chunk, and the camera service dies with `SIGBUS` ("compressed data hash mismatch"). RealtekUVCFix reads each compression chunk that holds a patch once and keeps it wired read-only for the rest of the boot. The wiring is released right before volumes are unmounted at shutdown.

It does not modify the System volume or the dyld shared cache on disk.

## Installation

1. Download `RealtekUVCFix-<version>-RELEASE.zip` from the latest release and check it against the `.sha256` file:

   ```bash
   shasum -a 256 -c RealtekUVCFix-<version>-RELEASE.zip.sha256
   ```

2. Copy `RealtekUVCFix.kext` from the zip to `EFI/OC/Kexts`.
3. Add it to `Kernel -> Add` after `Lilu.kext`.
4. Reboot.

Required load order:

```text
Lilu.kext
RealtekUVCFix.kext
```

A wrong load order can make `UVCAssistant` crash on every launch with a code-signing "invalid page" error, so the camera never appears.

Boot arguments:

| Argument | Effect |
| --- | --- |
| `-ruvcoff` | Disable the plugin |
| `-ruvcnowire` | Disable compression-chunk wiring (patches are still applied) |
| `-ruvcdbg` | Verbose plugin logging (DEBUG builds of RealtekUVCFix and Lilu only) |
| `-ruvcbeta` | Allow loading on unsupported newer macOS versions |

Recommended debug set:

```text
-liludbgall -ruvcdbg keepsyms=1 debug=0x100
```

## Verification

Check that both kexts loaded:

```bash
kmutil showloaded | grep -iE 'Lilu|RealtekUVCFix'
```

Then test the IR camera in QuickTime, Photo Booth, FaceTime, or another AVFoundation application.

If the camera does not appear, check whether the camera service is being killed:

```bash
/usr/bin/log show --last 10m --predicate 'eventMessage CONTAINS "UVCAssistant"' --style compact
```

## Building

Every push to `main` and every pull request is built by GitHub Actions (`.github/workflows/build.yml`). The workflow runs the host-side tests, builds the Release kext, and uploads the zip and its checksum as an artifact. When a push to `main` carries a `MODULE_VERSION` that has no `v<version>` tag yet, it publishes a GitHub release for that version. To release, bump `MODULE_VERSION` in `RealtekUVCFix.xcodeproj/project.pbxproj` and push.

To build locally:

Dependencies:

- Xcode
- Lilu Debug SDK
- MacKernelSDK

Place these in the repository root:

```text
Lilu.kext
MacKernelSDK
```

Build the Release configuration:

```bash
xcodebuild \
  -project RealtekUVCFix.xcodeproj \
  -target RealtekUVCFix \
  -configuration Release \
  CODE_SIGNING_ALLOWED=NO \
  build
```

The zip is written to `build/Release/`.

Run the host-side tests from the repository root:

```bash
for t in repatch wire shutdown; do clang++ -std=c++17 -I Tests/stubs -DPRODUCT_NAME=RealtekUVCFix -DMODULE_VERSION=0.0.0 "Tests/${t}_test.cpp" -o "/tmp/${t}_test" && "/tmp/${t}_test"; done
```

## Compatibility

Currently verified only on:

- Dell Precision 5540
- Realtek IR camera `0BDA:58F4`
- macOS Tahoe 26.5 and 26.6 (25G72)
- Intel x86_64

The patch is tied to a byte pattern found in the tested macOS build. Compatibility with other Dell models, other Realtek cameras, or later macOS builds has not yet been verified.

## Safety warning

This project patches executable code loaded from the macOS dyld shared cache.

A mismatched macOS build or changed byte pattern may cause camera-service crashes, system instability, or boot failure.

Keep a working EFI backup and a reliable method to disable or remove the kext.

## Credits

- Acidanthera for Lilu and MacKernelSDK
- FeatureUnlock as a reference implementation for shared-cache patching
- libuvc developers
- USB-IF UVC specification

## License

See `LICENSE`.
