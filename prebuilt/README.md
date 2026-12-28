# Prebuilt Android binaries (fallback only)

These exist for one reason: a Termux install whose package manager cannot install
`clang` (broken mirror list, half-upgraded libcurl, no space) still needs *some*
way to run PRISM. They are the same sources, compiled with **NDK r27c** for
Android **API 24** (Android 7.0, Termux's minimum):

| file | ABI | for |
|---|---|---|
| `prism-aarch64` | arm64-v8a | essentially every phone since ~2016 |
| `prism-armv7` | armeabi-v7a | old 32-bit devices |
| `prism-x86_64` | x86_64 | emulators, Chromebooks, WSA |

They link only `libc.so`, `libm.so` and `libdl.so` — no NDK runtime, no
`libc++`. `install.sh` uses the matching one automatically *only* when there is
no compiler and you are on Termux, or when you pass `--prebuilt`.

**Caveats, stated plainly:**

* Built and linked here, never executed on a physical Android device. Treat them
  as a convenience, not as verified hardware support. Building from source on the
  device (`bash install.sh`) is the path that gets tested.
* Downloaded files live on `/sdcard`, which is mounted `noexec`. Copy into
  `$HOME` before running, or the kernel will refuse with "Permission denied":
  `cp ~/storage/downloads/prism-aarch64 ~/ && chmod +x ~/prism-aarch64`.
* They are PIE executables using `/system/bin/linker64`, which is what Android
  requires; a *static* build is not possible against bionic without the NDK's
  static libc, and it would be a bigger binary anyway.

Rebuild them yourself on any machine with an NDK:

```bash
ANDROID_NDK_HOME=~/android-ndk-r27c make -C native android   # writes native/prism-*
cp native/prism-*linux-android* prebuilt/                    # then rename to the names above
```
