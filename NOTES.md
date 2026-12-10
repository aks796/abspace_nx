# abspace_nx notes

abspace_nx runs the Android build of Angry Birds Space HD 2.2.14 (`com.rovio.angrybirdsspaceHD`,
armeabi-v7a) on a Switch with Atmosphère. The whole process is 32-bit (AArch32). It loads the
game's own `libAngryBirdsSpace.so` and supplies the bionic, JNI, Android, EGL/GLES and audio
services that library expects. It ships no game code or data.

The shared runtime files (loader, bionic, JNI core, GL glue, clocks, paths, setup, config
engine, crash handler, watchdog, launcher) now come from the android32 runtime at `runtime/`
(commit `81b772b`); where the notes below cite them under `source/`, they are in
`runtime/source/`. The game's own files (`abs_*`) stay in `source/`.

Below: what the 32-bit libraries need fixed, what was specific to this game, and advice for other
32-bit ports. Paths are relative to this repository unless they name a library file. "Hardware"
means runs on a Switch with Atmosphère (September 2026, from `debug.log`).

## Library updates needed

### Status (2026-09-30)

The port is built against the libnx32 fork at `05400466` (libnx 4.12.0, switchbrew master
`217f611a` merged; [github.com/aks796/libnx32](https://github.com/aks796/libnx32)) and the gfx32
Mesa with its `patches/gfx32-*.patch` ([github.com/aks796/mesa32](https://github.com/aks796/mesa32)). Commit `88ece201` fixed most
of the libnx32 entries below. The port keeps its own hardware-proven code for each of them; its
overrides still take precedence at link time (checked in the link map).

| Entry | Library status | This port |
| --- | --- | --- |
| Short enums in IPC data | Fixed, `8cb7f34b` | uses the fork |
| `svcSetThreadCoreMask` u32 mask | Fixed, `88ece201` (u64) | keeps `dcr_thread_set_cores` |
| `svcGetThreadCoreMask` stack | Fixed, `88ece201` | keeps `dcr_thread_get_cores` |
| `svcWaitForAddress` / `svcSignalToAddress` | Added, `88ece201` (int32 value in r2) | keeps its own, with the self-test |
| `svcGetThreadContext3` | Added, `88ece201` | keeps its asm in `watchdog.c` |
| AArch32 exception entry | Added, `88ece201` (weak; optional `__libnx_exception_handler32`) | keeps `exc32.S` |
| `armICacheInvalidate` | Implemented, `88ece201` (R/RX flip) | keeps `code_flush.c` |
| audout/audin descriptor, u64 tags | Fixed, `88ece201` | keeps its own IPC in `abs_audio.c` |
| virtmem bounds and search region | Fixed, `88ece201` | keeps `nx32_virtmem.c` |
| `__libnx_initheap` | Fixed, `88ece201` (clamped, retries) | keeps `nx_init.c` |
| Default window's display | `nwindowGetDefaultDisplay()`, `88ece201` | keeps its `nwindowGetDefault` override |
| Own process handle | `envAcquireOwnProcessHandle()`, `88ece201` | keeps `selfproc.c` |
| fsdev open-for-writing error | Mapped to EBUSY, `88ece201` | keeps routing `stat`/`truncate` through the open handle |
| `timespec_get` | Weak definition, `88ece201` | its own in `host_compat.c` wins |
| `.rel.dyn` in `switch32.ld` | Fixed, `88ece201` | keeps `dcr32.ld` |
| `-z text` / non-PIC target libraries, `__nx_dynamic` | Open | `crt0_reloc.c` |
| Soft-float newlib libm, `setjmp` without d8-d15 | Open | `bionic_math.c`, `bionic_setjmp.S` |
| `__appInit` aborting on a failed service | Open | `nx_init.c` |
| miniz greedy `inflate` | Open | `bionic_zlib.c` |
| Mesa `eglQuerySurface` size | Fixed in the gfx32 patches | `b_eglQuerySurface` kept (now optional) |
| Mesa pbuffers; console and EGL buffer slots | Open | window surfaces only; console retired before EGL |
| FFmpeg h264 without hevc | Open (library packaging) | stub in `abs_video.c` |

One change in behaviour: with the core mask fixed, libnx's `pthread_create` (newlib's, through
`libsysbase`) now starts threads on 32-bit, where it used to fail. This port's game threads use its
own bionic `pthread_create` (`bionic_pthread.c`), so they are unaffected. In the linked Mesa only
`u_queue` creates threads (plus the ddebug and rbug drivers, which run only when enabled), so
Mesa's work queues can now start their threads.

### The entries

Each entry gives the problem, what this port does, and what should change upstream. The libraries:
devkitARM and libnx32 from the vita2hos image (`ghcr.io/vita2hos/devcontainer/vita2hos`; its
libnx32 is vita2hos/libnx at 721c977, "AArch32 support"); the patched libnx32 fork (branch
`thirtytwo`, at 8cb7f34b when these entries were written; now `05400466`, see the status above;
installed into `prefix/` by `build_libnx32.sh`);
Mesa 20.1.0-rc3 and libdrm_nouveau 1.0.1 (`gfx32/build_gfx32.sh` installs into `gfx32/prefix`,
copied into `portlibs32/`); FFmpeg 7.1.1 (`tools/ffmpeg/`) and mbedTLS 3.6.2 (`tools/mbedtls/`),
which install into `portlibs32/`.

### Toolchain (devkitARM in the vita2hos image)

- **Enums are short.** arm-none-eabi GCC uses `-fshort-enums` by default (the ARM EABI rule).
  Horizon's services use the 64-bit layout, where an enum is 4 bytes. Any struct field or raw IPC
  argument of an enum type that reaches the system is wrong. This causes the libnx32, Mesa and
  FFmpeg entries below. Port: the patched libnx32; a Mesa patch; FFmpeg and `source/abs_video.c`
  built with `-fno-short-enums` (both enum sizes are linked, hence `-Wl,--no-enum-size-warning`).
  Upstream: pick one rule and document it: short enums with fixed-width types wherever data
  crosses IPC, shared memory or applet storage (the fork's approach), or `-fno-short-enums` for
  libnx32 and every portlib.
- **`switch32.specs` links with `-z text`.** The prebuilt devkitARM target libraries (newlib
  libc/libm, libsysbase, libstdc++) are not built `-fPIC`. Their literal pools hold absolute
  addresses, so a PIE link has `R_ARM_RELATIVE` relocations in `.text` and `.rodata`, and
  `-z text` fails. Port: `dcr32.specs` uses `-z notext` and `source/crt0_reloc.c` applies the text
  relocations (see `__nx_dynamic` below); the Mesa and FFmpeg builds pass `-Wl,-z,notext` too.
  Upstream: build the target libraries with `-fPIC`.
- **`switch32.ld` does not place `.rel.dyn`.** ARM uses SHT_REL; the script lists only `.rela.*`,
  so `.rel.dyn` lands wherever orphan placement puts it. Port: `dcr32.ld` places it in rodata.
  Upstream: add `.rel.dyn` and `.rel.plt`.

### libnx32

- **IPC data sized by an enum.** Fixed in the fork, commit 8cb7f34b ("AArch32: IPC data that
  depended on the size of an enum"):
  - `hidSetSupportedNpadIdType` (called by `padConfigureInput`) and
    `hidGetNpadOfHighestBatteryLevel` sent `HidNpadIdType` lists one byte per id, where hid reads
    u32 ids. Handheld Joy-Cons worked; wireless controllers could not connect.
  - Raw enum request data (1 byte where a u32 is read): `hidIsUsbFullKeyControllerConnected`,
    `mmuRequestFinalize`/`Get`, `ncmContentMetaDatabaseListApplication`, `setsysGetAudioVolume`,
    `setsysGetAudioOutputMode`, and the request structs of `nfcStartDetection` and
    `pcvGetPossibleClockRates`.
  - Structs the system reads or writes, enum fields now u32: swkbd arguments (`SwkbdArgCommon`,
    `SwkbdAppearArg`: every field after the type was 2 bytes early), web, pctl-auth and error-EULA
    applet arguments, `LibAppletInfo`/`AppletIdentityInfo`, audren mempool and circular-buffer sink
    info, hid Lark/Lucia npad states, btdrv event statuses, nifm network profile info, ns shell
    event info, psm battery charge info.
  - `serviceDispatchIn/InOut` and `tipcDispatchIn/InOut` now `static_assert` on raw data of an
    enum type smaller than a u32.
  - `tools32/check_short_enums.sh` compiles every header struct with both enum sizes and lists
    those whose layout differs. The ones left are client-side only: `SwkbdInline`, `Framebuffer`,
    `SfOutHandleAttrs`, `NvMap`, `TipcDispatchParams`, `SfDispatchParams`, `RingConUserCal`,
    `RingCon`, `AppletHolder`.
  - Port: `build.sh` mounts the fork over the image's libnx32; `source/abs_input.c` calls
    `padConfigureInput` unchanged. Upstream: merge the commit; rerun the script when headers change.
- **`svcSetThreadCoreMask` declares the mask `u32`** (`svc.h`; `svc32.s` `DEFINE_OUT00_SVC 0x0F`).
  The kernel reads a u64 mask from r2:r3. r3 held whatever the caller left there (the thread
  handle, after `mutexUnlock`), the kernel returned InvalidCoreId, and every thread stayed on
  core 0. Port: `dcr_thread_set_cores` (`source/dcr_sched.c`) issues `svc 0x0F` with the high word
  zeroed and reads the mask back. Upstream: declare the mask `u64`; AAPCS then passes it in r2:r3
  and the stub works unchanged.
- **The `svcGetThreadCoreMask` stub unbalances the stack** (`svc32.s`). It pushes `{r0, r1, r4}`
  (12 bytes), then runs `add sp, sp, #4; pop {r4}`: r4 comes back holding the saved r1 and sp is
  4 bytes low. Port: `dcr_thread_get_cores` (`source/dcr_sched.c`; handle in r2, out r1 = ideal
  core, r2:r3 = mask). Upstream: `add sp, sp, #8` before `pop {r4}`.
- **No `svcWaitForAddress` / `svcSignalToAddress` stubs.** `svc.h` declares them; `svc32.s` has
  only a comment.
  - Port: `arb_wait_if_equal` and `arb_signal` in `source/bionic_pthread.c` (condvars, futex).
    Two WaitForAddress layouts are possible: r0 address, r1 type, r2 value, r3:r4 timeout (int32
    value), or r2:r3 value, r4:r5 timeout (int64 value). `dcr_pthread_selftest` times a 30 ms wait
    and switches layout if it is wrong. On hardware and on Ryujinx 1.1.1098 only the int32 layout
    waited 30 ms. SignalToAddress: r0 address, r1 type, r2 value, r3 count (<= 0: all waiters).
  - Upstream: add both stubs, value in r2 and timeout in r3:r4.
- **No `svcGetThreadContext3` stub** (`svc32.s`: TODO). Port: `get_ctx` in `source/watchdog.c`
  issues `svc 0x33`. The kernel's `ThreadContext` is 0x320 bytes; for an AArch32 thread `r[0..14]`
  are r0-r14. The call returns with r1-r3 zeroed, so inline asm must list them as clobbers (the
  first watchdog report crashed on a pointer the compiler had kept in r3). Upstream: add the stub.
- **The exception entry is a TODO stub** (`source/runtime/exception32.s`): faults cannot be
  handled or reported inside the process.
  - Port: `source/exc32.S` replaces `__libnx_exception_entry`. Mesosphere saves r0-r7, sp, lr,
    pc, pstate, esr and far, re-enters the program at its entry point with r0 = type, r1 = info
    and a stack of under 448 bytes, and leaves r8-r12 and VFP/NEON untouched. The entry moves to a
    64 KiB static stack, saves r8-r12, d0-d31 and FPSCR, calls `dcr_exception_dispatch`
    (`source/exc_handler.c`) and returns with `svcReturnFromException`. The handler writes a report
    to `svcOutputDebugString` and `crash.log` (through the FS service, no newlib locks) and returns
    a failure, so the kernel ends the process and Atmosphère writes its own report.
  - Upstream: implement the entry this way; add an AArch32 `ExceptionInfo` type.
- **`armICacheInvalidate` is `(void)0`** (`arm/cache.h`, AArch32 branch). AArch32 EL0 has no cache
  maintenance instructions, so code written at run time can execute stale bytes.
  - Port: `source/code_flush.c`. The kernel invalidates every core's I-cache when a Code page gains
    or loses execute permission. A page mapped with `svcMapProcessCodeMemory` and never executed
    is flipped R/RX once per invalidation, after `svcFlushProcessDataCache` on the written range.
    `so_flush_caches` (`source/so_util.c`) uses it. Proven on hardware in the Crossy Road port.
    Upstream: implement it this way (it needs a real process handle), or document the no-op.
- **`AudioOutBuffer` has 32-bit pointers** (`audout.h`). audout's descriptor has u64 fields for
  every client (0x28 bytes). `audoutGetReleasedAudioOutBuffer` also passes a 4-byte out buffer
  (`sizeof(AudioOutBuffer*)`) for tags the service writes as u64. Port: `source/abs_audio.c`
  defines the descriptor with u64 fields and issues append (cmd 7; 3 before 3.0.0) and
  get-released (cmd 8; 5) itself; `abs_audio_selftest` checks that buffers come back. Upstream:
  u64 fields in `AudioOutBuffer` and a u64 tag array; check audin and audren too.
- **`virtmem.c` is wrong for 32-bit processes.** (1) Region ends are `start + size` in
  `uintptr_t`; the 32-bit ASLR region ends at 0x1_0000_0000, which wraps to 0. (2)
  `virtmemFindAslr` and `virtmemFindCodeMemory` search the whole ASLR region, but in a 32-bit
  address space the kernel accepts Shared, Code, AliasCode, SharedCode, GeneratedCode, Transfered
  and ThreadLocal mappings only in the code region [0x200000, 0x40000000), which svcGetInfo
  reports as the stack region. Seen as `MapSharedMemory` = InvalidCurrentMemory in
  `hidInitialize`. Port: `source/nx32_virtmem.c` defines every symbol of `virtmem.o` (so the
  library object is not linked), with u64 bounds and the stack (= code) region as the search
  region. Upstream: the same two changes.
- **`__libnx_initheap`** (`source/runtime/init.c`) stores TotalMemorySize - UsedMemorySize in a
  32-bit `size_t` and does not clamp it to the heap region, which is 1 GiB in a 32-bit address
  space. A failed `svcSetHeapSize` aborts before `main`. Port: `source/nx_init.c` clamps to
  `InfoType_HeapRegionSize`, keeps 16 MB (`GFX_RESERVE_MB`) out of the heap, rounds to 2 MiB and
  retries smaller (hardware: 972 MB of the 1024 MB region). Upstream: clamp to the region size.
- **`__nx_dynamic` cannot apply text relocations** (`source/runtime/dynamic.c` writes them in
  place). `.text` and `.rodata` are Code pages (RX, R). A Code page made writable with
  `svcSetProcessMemoryPermission` becomes CodeData and can never be executable again (a hardware
  boot died with svcBreak 0xDC03).
  - Port: `source/crt0_reloc.c` replaces `__nx_dynamic`. It gets a real handle to its own process
    (see Kernel facts), maps each kernel memory block of [image base, `__relro_start`) to a free
    range as an RW alias with `svcMapProcessMemory`, applies the relocations there and unmaps. One
    block per call is required: `.text` and `.rodata` together fail with InvalidCurrentMemory
    (0xD401). It runs before BSS, TLS and libnx exist, so it uses only raw SVCs, pc-relative code
    and hidden linker symbols; `dcr32.ld` keeps it and libnx32's crt0 alone on page 0, and the
    Makefile builds it with `-fno-builtin -fno-tree-loop-distribute-patterns`. Its raw
    `svcSetProcessMemoryPermission` (0x73) uses libnx32's layout: r0 handle, r2:r3 address, r1
    size low, r4 size high, r5 permission.
  - Upstream: unnecessary once the target libraries are PIC; otherwise adopt the alias method.
- **The default window's display handle is private** (`default_window.c`). vi allows one
  `OpenDisplay("Default")` per process (a second returns 2114-0009), and that handle gives the
  vsync event. Port: `source/nx_init.c` defines `nwindowGetDefault`, `__nx_win_init` and
  `__nx_win_exit` (same calls, same order) and keeps the handle. This port paces frames with
  `eglSwapInterval(1)`; the shared runtime's other ports use the handle. Upstream: a getter.

### newlib and the devkitARM target libraries

- **libm is soft-float.** Every double operation is an `__aeabi_d*` call: correct for softfp
  callers, only slow. Port: `source/bionic_math.c` does sqrt, fabsf, the VRINT family
  (floor/ceil/trunc/round/rint), fminf/fmaxf, lroundf and modf in VFP; transcendental functions
  pass through. Upstream: a softfp (`-mfloat-abi=softfp -mfpu=neon-fp-armv8`) multilib of newlib
  and libgcc for this target.
- **`setjmp`/`longjmp` do not save d8-d15**, which AAPCS makes callee-saved. Port:
  `source/bionic_setjmp.S` saves r4-r11, sp, lr, d8-d15 and FPSCR. Upstream: the softfp build.
- **`timespec_get` is declared but not implemented** (Mesa's `c11/threads.h` uses it). Port:
  `source/host_compat.c`; the Mesa build defines `HAVE_TIMESPEC_GET`. Upstream: implement it.
- **`access()` is unreliable over fsdev** (the code does not record how). Port: `b_access`
  (`source/bionic_io.c`) uses `stat`.
- **fsdev `stat()` opens the file.** Horizon lets one handle write a file at a time. On a file
  already open for writing, `stat` and `truncate` by name fail with fs result 2-0xE02, which libnx
  reports as EIO (hardware self-test: "sized by name alone fails (fs result 0xe02)"). Port:
  `source/bionic_io.c` tracks the paths of open files and routes `b_stat`/`b_truncate` through the
  open handle. Upstream: map 2-0xE02 to its own errno (for example EBUSY), not EIO.
- **`exit()` shuts libnx services down while other threads still run.** A thread then polled the
  touch screen after hid was gone, and libnx aborted (0x1159, hardware 2026-09-24). Port:
  `b_exit`/`b__exit` (`source/bionic_core.c`) flush the log and call `svcExitProcess`; static
  destructors never run. Upstream: nothing; multi-threaded ports should avoid newlib's `exit()`.
- **`tmpfile()` has no temporary directory.** `b_tmpfile` (`source/bionic_stdio.c`) uses the
  app's cache folder.
- **ABI differences from bionic** (not bugs; every shim converts; `source/bionic.h` pins them with
  static assertions): time_t and off_t 8 vs 4 bytes, timespec/timeval 16 vs 8, struct tm 36 vs 44,
  stat 96 vs 104, dirent 264 vs 280, pthread_mutex_t 16 vs 4, sem_t 12 vs 4, jmp_buf 160 vs 256,
  open flags (O_CREAT 0x200 vs 0x40), CLOCK_MONOTONIC 4 vs 1, errno values above 34. Also
  mbstate_t 8 vs 4 (`source/bionic_wchar.c`), LC_ALL 0 vs 6 (`source/bionic_core.c`) and bionic's
  84-byte FILE (`source/bionic_stdio.c`).

### Mesa and libdrm_nouveau (gfx32)

devkitPro ships these for AArch64 only. The 32-bit build is
[github.com/aks796/mesa32](https://github.com/aks796/mesa32). `gfx32/build_gfx32.sh` builds libdrm_nouveau 1.0.1 and
Mesa 20.1.0-rc3 with devkitPro's `switch-mesa-20.1.0-5.patch`, two generator fixes for current
Python (`getchildren()` in `gl_XML.py` and `glX_XML.py`) and `dcr-mesa-short-enums.patch`. The
port links `-lEGL -lGLESv2 -lglapi -ldrm_nouveau -lstdc++`.

- **`mesa_format` is 16 bits with short enums.** `_mesa_format_from_format_and_type` can return a
  `MESA_ARRAY_FORMAT` value (bit 31), which was truncated. The first unsized
  GL_RGBA/GL_UNSIGNED_BYTE upload crashed in `st_choose_matching_format` (hardware, in the
  Unity-based sister port). An enum-typed `opcode:10` bitfield in `tgsi_opcode_info` had the same
  issue.
  - Port: the patch keeps the value in `uint32_t` in `st_choose_matching_format` (st_format.c),
    `_mesa_tex_format_from_format_and_type` (glformats.c) and
    `_mesa_format_matches_format_and_type` (formats.c), makes the bitfield `unsigned`
    (tgsi_info.h) and fixes one prototype (tgsi_ureg.c). `texture_test` in `source/gl_mesa.c`
    checks both paths when `[debug] gl_selftest` is on.
  - Upstream: `uint32_t` for these values, or build with `-fno-short-enums`.
- **The Switch EGL platform has window surfaces only, no MSAA configs, and rejects unknown
  attributes.** Port: `b_eglCreatePbufferSurface` (`source/gl_mesa.c`) returns `EGL_NO_SURFACE`;
  `filter_attrs` forces `EGL_SURFACE_TYPE` to `EGL_WINDOW_BIT`, drops Android-only attributes and
  retries `eglChooseConfig` without samples. The game's shared contexts are made current without
  a surface (`EGL_KHR_surfaceless_context`, `source/abs_egl.c`), enough for texture uploads.
  Upstream: pbuffers, or document surfaceless contexts.
- **`eglQuerySurface(EGL_WIDTH/EGL_HEIGHT)` returns 0 for window surfaces.** The platform sizes
  the buffers from the NWindow but does not store the size. Port: `b_eglQuerySurface` answers with
  `nwindowGetDimensions`. Upstream: store the size in the surface.
- **Mesa registers 3 buffer slots on the NWindow; the libnx console uses 2.** Giving the default
  window back to the console after Mesa used it fails on the third console frame
  (`BadGfxDequeueBuffer`, 0x2B59; hardware 2026-09-23). Port: `log_console_close`
  (`source/util.c`) retires the console for good before EGL takes the window. Upstream: release
  the queue's buffer slots when an EGL window surface or a console framebuffer is destroyed.
- GPU memory comes from the process heap (libdrm_nouveau memaligns buffers and hands them to
  nvmap), so leave free heap for it (`source/config.h`).

### FFmpeg 7.1.1 (tools/ffmpeg)

Static libavformat/libavcodec/libavutil: mov, mpegts and aac demuxers, h264/mpeg4/aac/mp3
decoders, NEON, `--target-os=none`, no threads, LGPL.

- **FFmpeg needs int-sized enums.** It is built with `-fno-short-enums`, and so is
  `source/abs_video.c` (its own Makefile rule). That file's interface to the rest of the program
  has no enum types.
- **h264 without hevc does not link.** `h2645_sei.c` calls `ff_aom_uninit_film_grain_params`, but
  `aom_film_grain.o` is built only with HEVC. Port: an empty definition in `source/abs_video.c`
  (without HEVC nothing fills those sets). Upstream: build `aom_film_grain.o` with `h2645_sei.o`,
  or guard the call.
- **Threads are off** (`--disable-pthreads`). H.264 decodes on one thread with
  `skip_loop_filter = AVDISCARD_NONREF`; 720p is the target. A threaded build was not tried.

### mbedTLS 3.6.2 (tools/mbedtls)

No bugs found. `tools/mbedtls/abs_mbedtls_user_config.h`: TLS 1.2 client only; `NET_C`,
`TIMING_C`, `FS_IO`, `HAVE_TIME`, TLS 1.3 and `AESCE_C` off; `MBEDTLS_NO_PLATFORM_ENTROPY` with
`MBEDTLS_ENTROPY_HARDWARE_ALT`, served by `randomGet` in `mbedtls_hardware_poll`
(`source/abs_net.c`). A failing `psa_crypto_init` is tolerated. Certificates are not verified
(`MBEDTLS_SSL_VERIFY_NONE`); verifying would need a CA bundle and a clock.

### miniz (in the image's libnx32 folder)

- **`inflate` takes input greedily.** zlib stops taking input while output is owed; miniz can take
  all of it, trailer included, while still holding output. libpng 1.5.9 then fails with "Not
  enough image data". miniz also accepts only windowBits ±15. Port: `source/bionic_zlib.c` hands
  the last input byte back until the window is drained and parses gzip headers itself. This game
  links its own zlib; the shim matters for games that import libz.

## Getting Angry Birds Space running

### The engine

- One library, `libAngryBirdsSpace.so` (7.3 MB): Rovio's Fusion engine, NDK GCC 4.9, gnustl, ARM
  and Thumb-2, NEON, softfp. Statically linked: Lua 5.1 (float `lua_Number`), Box2D, libpng, zlib,
  libjpeg, libwebp, mpg123, libcurl, BoringSSL, LZMA. `libjs.so` and `libadcolony.so` (ads) are
  not loaded.
- Imports: bionic libc/libm/pthread, 68 GLES2 functions, five AAssetManager calls, liblog, dl*. No
  EGL and no OpenSL. Relocations: `R_ARM_RELATIVE`, `JUMP_SLOT`, `GLOB_DAT`, `ABS32`. No raw
  syscalls.
- Data is under `assets/data/` in the APK. Lua scripts are AES-256-CBC (fixed key, zero IV) around
  an LZMA stream (`\x89LZMA\r\n\x1a\n` header) of Lua 5.1 bytecode; the engine decrypts them.

### Loading

- `source/so_util.c`: the so-loader lineage ported to Elf32 REL (the addend is the word already at
  the target). The image is staged in heap memory, relocated and resolved, then mapped with
  `svcMapProcessCodeMemory` into a 32 MB `virtmemFindCodeMemory` reservation (`SO_REGION_BYTES`),
  RX pages first, then RW. `source/abs_loader.c` drives it and calls `abs_lua_install` last.
- `source/imports.c` is generated by `tools/gen_imports.py`: a `b_<name>` shim, else a data shim,
  else newlib directly where the bionic and newlib ABIs agree; weak imports without one are bound
  to NULL; anything else is an error. gl* names resolve through `dcr_gl_lookup` (Mesa's
  `eglGetProcAddress`).
- C++ exceptions inside the engine need `__gnu_Unwind_Find_exidx` (`source/bionic_dl.c`).
  `source/abs_bionic.c` adds what the shared runtime lacked: rwlocks, condattr,
  `pthread_cond_timedwait_monotonic`, `readdir_r`, `memrchr`, `dup`, and `getauxval` (a Cortex-A57
  in AArch32 state, for BoringSSL's CPU probe).

### Boot contract and JNI

- `source/abs_boot.c` plays `com.rovio.fusion.App` and its GLSurfaceView: constructors and
  `JNI_OnLoad`, `nativeConfig`, `nativeGetPossibleOrientations`, `nativeRenderThread()` (single-
  or multi-threaded), `EGLWrapper.init`, `nativeInit`, `nativeResume`, `nativeResize`, then
  `nativeUpdate` once per frame. Hardware runs single-threaded; the multi-threaded path is
  implemented but not used there.
- HOME: `nativePause`/`nativeResume` with monotonic clocks frozen (`source/bionic_time.c`). Quit:
  `nativeFrameClear`, `nativeDeinit`. Close from HOME: pause (the game saves), exit, 5 s backstop.
- `source/jni_core.c` fills all 233 JNINativeInterface slots by name. Every Call*/NewObject goes
  through one `invoke()` that decodes arguments by the signature.
- Fusion builds method signatures at run time, so handlers in `source/abs_java.c` match by class
  and name (NULL signature: any). Classes are found through
  `Globals.getActivity().getClassLoader().findClass()`, answered from `classes.txt`, the class
  names in the APK's dex files (written by `source/dcr_setup.c`). Unhandled calls are logged once.
  Rovio's cloud SDK (`com.rovio.rcs.*`) and Flurry get neutral answers.

### Android services, graphics, audio, input

- `source/android_ndk.c`: `ANativeWindow` is libnx's default NWindow.
- `source/abs_assets.c`: `AAssetManager` over the APK. The central directory is indexed once;
  `AAsset_getBuffer` returns whole files, inflated with miniz. Reads go through
  `source/dcr_apkcache.c` (128 KiB blocks in RAM, at most 128 MB, only while 256 MB of heap stay
  free). Files in `mods/` replace APK files at the same path.
- `source/bionic_net.c`: the engine's libcurl sees a device without connectivity (sockets never
  connect, lookups fail), so its requests to Rovio's servers fail cleanly.
- `source/abs_egl.c` creates what the GLSurfaceView created (ES 2, RGBA8888, depth 24, stencil 8,
  swap interval 1) and the EGLWrapper context table: [0] blank, [1] the GL thread's, [2..] shared
  contexts, surfaceless. `source/abs_overlay.c` draws the port's UI before each present and
  restores the GL state it touches.
- Audio: the engine creates `AudioOutput(mixer, 16000 Hz, 1 ch, 16 bit, 8192 bytes)` and expects
  its mixer to be pulled with `nativeMixData`. `source/abs_audio.c` pulls 512 frames at a time on
  a thread (priority 0x28, core 2), resamples to 48 kHz stereo (4-point Hermite) and queues
  1024-frame buffers, blocking at three queued (about 64 ms).
- Input: touches go to `MyInputHandler.nativeInput(action, x, y, id)`, keys to `nativeKeyInput`
  (BACK = 4). `source/abs_input.c` turns the controller into synthesized touches placed with what
  the Lua script reports; `source/abs_cursor.c` is a hand cursor (stick, USB mouse, gyro).

### The Lua bridge

- The game has no gamepad code; aiming, camera and menus are touch-driven Lua. `source/abs_lua.c`
  runs `source/abs_ctl.lua` (built in by `source/abs_res.S`) in the game's Lua state and thread.
- Lua's C API is inside the stripped engine. 2.2.14 offsets, found through the base library's
  `luaL_Reg` table at 0x6ea7b8: `luaL_loadbuffer` 0x3f2c28, `lua_pcall` 0x3ffe94, `lua_gettop`
  0x3fc8a8, `lua_settop` 0x3fc8bc, `lua_tolstring` 0x3fdf94. The first two instruction words of
  each are checked at run time; on a mismatch the bridge stays off and touch and the cursor still
  work.
- Only data changes. Before any Lua state exists, nine entries of the math library's `luaL_Reg`
  table (0x6ea650, RW segment) point at wrappers: floor, min, max, abs, sqrt, sin, cos, atan2,
  frexp. The first call after each update request runs `__abs.frame()`, then the real function.
  `math.frexp` with two string arguments is the script's channel to the port.
- The script returns one line of numbers per update (the snapshot `abs_input.c` reads) and carries
  out camera, pause, paging and carousel requests. It also makes the shop free, shows Froot Loops
  Bloopers, opens the links' popups and raises the texture budget.
- `tools/verify_lua_api.py <apk>` runs the same checks on a PC; `luajit tools/test_ctl_mock.lua
  source/abs_ctl.lua` runs the script against a mock game.

### Threads, memory, setup

- The main thread (the GL thread) and every `pthread_create` thread run at priority 59 on cores
  0-2, new threads started round-robin (`source/dcr_sched.c`, `source/bionic_pthread.c`). Hardware
  self-test: the main thread got a core back within 10 ms with one core free and 20 ms with none.
- Port threads: audio 0x28; video loader 0x3B and downloads 0x2C; Orbital Escapade index and prune
  0x3B (`idx_start` in `source/abs_orbital.c`); watchdog and exit backstop 0x2B. The NPDM
  (`abspace_nx.json`) allows priorities 28-59 and cores 0-2; 0x3C is refused.
- Memory: heap 972 MB (hardware), GPU buffers included; 32 MB reserved for the library; APK cache
  up to 128 MB. The game sets a 60 MB texture budget on Android; the script calls
  `native.ResourceManager.setMemoryLimit` with `[performance] texture_memory_mb` (default 200)
  every 10 s.
- First launch: `source/dcr_setup.c` unpacks `lib/armeabi-v7a/libAngryBirdsSpace.so` and writes
  `classes.txt`, with a progress bar. `.setup` records the CRC-32 of each source entry. Assets stay
  in the APK, which may have any name ending in `.apk` (`source/dcr_apkfind.h`).
- Updates: the launcher NRO carries `abspace_nx.nsp` and `abspace_nx.build` (a build number in UTC
  minutes) in its romfs. If the NRO in the game folder has a higher build than `DCR_BUILD`, the
  program rewrites its ExeFS override (`source/dcr_exefs.h`) and restarts. Never a downgrade.
- The game folder was `/switch/abspace` up to build 202609280910. `source/dcr_migrate.c` (no libnx,
  so the 64-bit launcher builds it too) moves an old folder's contents into `/switch/abspace_nx` by
  rename at the first start: folders present in both are merged, existing files are kept, and an
  NRO moves only if it carries this build or a newer one.

### Orbital Escapade (optional)

- The two new worlds of ShadowBird81's PC mod
  ([Game Jolt](https://gamejolt.com/games/OrbitalEscapade/1016788)) become two more planets.
  Nothing of the mod ships; the player copies its `data` folder into the game folder, where it is
  found by its contents (`find_mod_data` in `source/abs_orbital.c`).
- `source/abs_orbital.c` serves the mod's files through `abs_assets.c`. Its Lua (plain, bytecode,
  or under the PC key) is put into the game's container: AES-256-CBC over a literal-only LZMA
  stream. Levels are served under prefixed names, with their `filename` string set to the name
  asked for (the engine aborts otherwise). Sheets are cut to the sprites the game lacks. A missing
  picture or sheet is served empty, because any missing file aborts the engine. A thread builds
  the sprite index; another trims the mod folder to what the worlds use (137 MB to about 22 MB).
- `source/abs_orbital.lua` registers episodes 19 and 20, clones Danger Zone's carousel entity into
  the two places after the last, swaps in the mod's bird and block definitions only inside its worlds, and runs
  the prototype birds' powers through a `fireAction` wrapper.

### Video streaming (the links' popups)

- `source/abs_net.c`: bsd:u sockets (`socketInitialize` with larger TCP buffers), nifm for the
  online check, mbedTLS TLS 1.2, HTTP/1.1 (one connection per request, chunked bodies, redirects).
- `source/abs_yt.c`: YouTube's player API asked as the Android app; 720p H.264 (itag 136) and AAC
  (itag 140) in 1 MiB ranges (whole requests are throttled), 360p itag 18 as fallback, new links
  after a 403.
- `source/abs_video.c`: FFmpeg on a loader thread; pictures stay YUV 4:2:0 in three textures
  converted by a shader; the sound replaces the game's in the mix. Offline, `videos/<topic>.mp4`
  on the SD card plays instead.

## Porting other 32-bit games

### Toolchain setup

- Build in the vita2hos image with `--platform linux/amd64`. It has devkitARM and libnx32 at
  `/opt/devkitpro/libnx32`.
- Mount the patched libnx32 ([github.com/aks796/libnx32](https://github.com/aks796/libnx32)) over
  the image's file by file, read-only, as `build.sh` does:
  `include/switch`, `include/switch.h`, `lib/libnx.a`, `lib/libnxd.a`. Do not mount the whole
  folder: the image keeps miniz, deko3d and other libraries there.
- Use the same flags for the program and every library linked into it: `-march=armv8-a+crc+crypto
  -mtune=cortex-a57 -mfloat-abi=softfp -mfpu=neon-fp-armv8 -mtp=soft -fPIE
  -ftls-model=local-exec`. libnx32 reads the thread pointer through `__aeabi_read_tp`, hence
  `-mtp=soft`.
- softfp is the ABI, not a tuning choice (Makefile comment): armeabi-v7a passes float and double
  in core registers, and so do libnx32 and newlib, which are soft-float. softfp still emits
  VFP/NEON code. A hard-float host would need `pcs("aapcs")` on every function that crosses to the
  game or to newlib.
- Link with `dcr32.specs` and `dcr32.ld`. Package with `elf2nso` (main), `npdmtool` (main.npdm)
  and `build_pfs0` (the ExeFS NSP). Check new IPC structs with `tools32/check_short_enums.sh`.

### Address space and packaging

- The NPDM sets `is_64_bit: false` and `address_space_type: 0` (32-bit). Layout measured under
  Ryujinx: code region 0x200000 + ~1 GiB, alias 0x40000000 + 1 GiB, heap 0x80000000 + 1 GiB.
- hbloader is 64-bit and cannot run a 32-bit NRO. This port is an ExeFS NSP installed as
  `/atmosphere/contents/<title id>/exefs.nsp` for a sphaira forwarder. The loader requires
  main.npdm's program id (ACI0 and the ACID range) to match the title; `source/dcr_exefs.h` and
  `tools/make_exefs_override.py` rewrite it. The NPDM's own address space type then applies.
- The 64-bit launcher (`launcher/`, devkitA64) carries the NSP in its romfs, writes the override
  only for the forwarder it runs as (title id 05xx...), and calls `appletRestartProgram`.
- For testing, the NSP can also run through Atmosphère's hbl override with
  `override_any_app_address_space=32_bit`; without it hbl overrides get a 39-bit address space.
  Emulators load the NSP directly.

### Kernel facts (Mesosphere)

- Started as an NSO, the program has no hbloader environment (no process handle, argv or heap
  override). `svcMapProcessCodeMemory` and `svcMapProcessMemory` reject `CUR_PROCESS_HANDLE`;
  `svcSetProcessMemoryPermission` accepts it. A real handle comes from sending
  `CUR_PROCESS_HANDLE` as a copy handle over a session to yourself, as hbloader does
  (`source/selfproc.c`, `source/crt0_reloc.c`).
- Code mapped with `svcMapProcessCodeMemory` comes from page-aligned heap, which is donated and
  must never be freed. Set RX first; W to X is refused. One `svcMapProcessMemory` call must cover
  blocks that share state, permission and attributes.
- The main thread and threads from `threadCreate(..., -2)` run only on their ideal core until the
  mask is widened.
- Horizon does not preempt at game priorities: a runnable thread keeps its core. Mesosphere
  rotates the priority-59 queue of cores 0-2 (63 on core 3) every 10 ms. Engines that spin-wait on
  another thread need their threads at 59 on several cores (`source/dcr_sched.c`).
- libnx's `CondVar` forgets a signal sent while nobody waits. bionic's condvar is a sequence
  counter, and engines signal without the mutex. `source/bionic_pthread.c` builds bionic's
  semantics on WaitForAddress, with 250 ms waits as a backstop.
- The system tick runs during sleep and the HOME menu; `source/bionic_time.c` subtracts suspended
  time from `CLOCK_MONOTONIC`.
- libnx's default focus mode (`AppletFocusHandlingMode_SuspendHomeSleep`) freezes the process for
  the HOME menu and sleep and sends no focus messages, so the focus hook never ran on hardware.
  `source/abs_boot.c` sets `SuspendHomeSleepNotify` before `appletHook`. The clocks also remove a
  freeze without the messages: a watch thread (priority 0x2C) reads the monotonic clock every
  100 ms, and any reading over 2 s after the previous one drops the gap (less 100 ms) before
  returning. REALTIME stays wall-clock time. The watchdog ignores a 1 s sleep that took over 3 s.
  Found by the Asphalt 8 Retry port (a first frame after waking that "took" 79 minutes). Horizon has no signals; `source/bionic_signal.c` records handlers
  and delivers nothing.

### Debugging

- `debug.log` in the game folder. During play lines go to a RAM ring that the watchdog writes out
  every 5 s. `[debug] boot_log_on_screen` shows the boot log until EGL takes the window.
  `[jni] unhandled ...` lines list the Java calls the engine makes that have no handler.
- Boot self-tests log `[sched]` (core masks, time slicing), `[pthread]` (WaitForAddress layout),
  `[audio]` (descriptor layout), `[io]` (files open for writing) and, with `[debug] gl_selftest`,
  `[gl-test]`.
- `crash.log`: registers, pc/lr as module+offset, a stack scan (`source/exc_handler.c`).
  Atmosphère's own report is in `sd:/atmosphere/crash_reports/`.
- `source/watchdog.c`: after 10 s without a frame (in focus), every thread is paused briefly and
  reported with priority, core mask, pc, lr and return addresses; again at 40 s and 100 s.
- `CRT0_EXTRA=-DDCR_TEST_ALIAS_RELOC` (after deleting `build/crt0_reloc.o`) builds the hardware
  relocation path for testing under an emulator.
- Host harnesses in `tools/`: `test_net.c` (`abs_net.c`, `abs_json.c`, `abs_yt.c` against
  YouTube); `test_video.c` (the real `abs_video.c` with `tools/host_shim/` and a host FFmpeg in
  `build-ffmpeg-host/`); `test_orbital.c` (`abs_orbital.c` against the mod and the APK's assets);
  `tools/orbital/` (`setup.sh` builds Lua 5.1.5 with float numbers and 32-bit `size_t` bytecode
  plus `orbhost` around the real `abs_orbital.c`; `orbtest.lua` checks registration, the carousel
  and the powers; `loadtest.lua` runs the game's own level loader over every level of the two
  worlds and each level's first seconds).

### Emulator caveats (Ryujinx 1.1.1098)

- It refuses `CUR_PROCESS_HANDLE` in `svcSetProcessMemoryPermission` and does not enforce guest
  page permissions. `source/crt0_reloc.c` detects the emulator that way (`dcr_is_emulator()`);
  relocation, loading and permission changes then take direct paths.
- It maps `svcMapProcessCodeMemory` destinations with permission None and refuses the permission
  change, so the library runs from its heap staging buffer there (`source/so_util.c`).
- Its T32 decoder has no DMB/DSB/ISB; `emu_strip_thumb_barriers` (`source/so_util.c`) replaces
  them with NOP.W under the emulator only.
- Its T32 decoder has no LDREX/STREX either. This game's `__cxa_guard_acquire` (the engine's
  statically linked C++ runtime, Thumb) uses them, and the library's static constructors call it,
  so the boot stops there with an undefined-instruction exception (opcode `e855 3f00`,
  `LDREX r3, [r5]`). The engine has about 170 Thumb LDREX and 210 STREX sites. Under Ryujinx the
  port can be checked up to that point only: setup, the self-tests and the GL test.
- Its A32 decoder lacks VSWP, VADDHN, VSRI, VSLI, VACGT/VACGE, VPADAL, VSHLL by the element size
  (for example VSHLL.I8 #8) and fixed-point VCVT. Mesa's `nv50_sampler_state_create` has a
  fixed-point VCVT, so the GL self-test skips its textured draw there (`source/gl_mesa.c`). This
  port does not rewrite these instructions.
- It invalidates JIT translations only when guest memory is unmapped; no AArch32 cache maintenance
  reaches its translator. `dcr_icache_invalidate` (`source/code_flush.c`) does nothing under the
  emulator, which is harmless here because no code changes after it first runs. A port that
  patches code at run time has to unmap and remap those pages under Ryujinx.
- The time service's shared memory fails to map for 32-bit processes, and libnx's `__appInit`
  aborts on that; `source/nx_init.c` records service failures instead and the clocks fall back to
  the system tick. It declares WaitForAddress with an int32 value (`source/bionic_pthread.c`).
- Priority 59 is time-sliced only intermittently, and after the scheduler self-test its GPU
  emulation stopped presenting frames, so the self-test is skipped there (`source/dcr_sched.c`).
- On Apple silicon (16 KiB host pages) it can alias pages only at the same offset within a host
  page; `find_free_range` (`source/crt0_reloc.c`) keeps aliases congruent modulo 64 KiB.

### October 2026 update (from abforever_nx)

- **Finger swipes on level-selection pages.** The controller's focus id went
  to the script while the touchscreen was in use, and `reveal()` turned the
  page back to the focused level after every swipe. The focus is no longer
  sent while the touchscreen is in use; the first button press after it puts
  the focus on the button on the screen nearest where it was
  (`nearest_visible`), and the page stays where the finger left it.
  `screen_changed` also drops a page turn left waiting by a push past the old
  screen's last button (abforever_nx found that one on its Golden Eggs).
- **Eggsteroid S (Bonus279).** `game.lua`'s `initializeGame` stores it unlocked
  when `deviceModel == 'android'` and the lower-cased `deviceManufacturer`
  holds "samsung"; levelOrder's `deviceRestrictions = {'samsung'}` and the
  Eggsteroids level selection's `supportedManufacturer` compare it exactly.
  The engine sets `deviceManufacturer` from `Build.MANUFACTURER`, now
  "samsung" (`abs_java.c`; BRAND too). MODEL stays "Switch": no script reads
  it. `settingsWrapper.isSamsungContentUnlocked` is never called. The
  level's next button opens SAMSUNG_URL, already one of the link popups.
- **Full power from the stick.** The pull is clamped to `max_length` (5.4)
  and the impulse scales with it, so full power needs a pull of at least one
  stretch. The stick's travel ran up to 1.02 stretches only at a reading of
  1.0, which sticks seldom give (a Joy-Con tops out near 0.9, less on the
  diagonals): a full push fired a few percent short, plain in the gravity
  fields. Past `AIM_FULL` (0.85 of the travel beyond the dead zone) it is now
  1.04 stretches. Also: on phones `slingshot.lua`'s aiming aid launches from
  where the finger was at least 0.1 s before it lifted
  (`g_aimingAidCursor.lastFramesPositions`), so a pull that moved in that time
  fired short. A releases at once when the pull has stood still for
  `AIM_STILL_NS` (0.13 s), else holds it there until it has.
- **Videos.** YouTube now serves the separate streams (every video size and
  every audio format; the ANDROID and IOS clients alike) only for about the
  first minute of a video: past that, every range is HTTP 403. Playing on, or
  seeking past it, broke the video off ("the download broke off"); the
  "fast-forwarded too much" report. FFmpeg was not involved. The 360p file
  (itag 18) is still served whole, so YouTube videos now play from it, fetched
  in ranges (its size from a HEAD request: the player answer leaves it out).
  The split streams are kept for a video without it. `tools/test_video.c` has
  a run of 25 pushes to the end and back; both test videos pass it on the Mac.
- **One Joy-Con.** The pad is read through the runtime's `rt_pad_read` (the
  sideways hold's buttons and stick), as in the other ports.
- **game.apk.** The APK role adopts the file (`RT_APK_ADOPT`), as the other
  ports do.

### October 2026 update, second round (hardware report)

- **Still short in gravity fields.** `calculateImpulseVectorForBird` clamps
  the pull at 10 (2.5 / 0.25), not at the band's 5.4: the aiming cursor is
  never clamped (only the band's picture is), so a phone's finger drawn on
  past the band's end keeps adding power, to 1.85 band lengths. The stick's
  full push went to 1.04 band lengths, 54% of full power; open space only
  slows such a shot, a gravity field bends it down short. The stick's travel
  now runs from the cancel limit to `PULL_FULL` (10 / 5.4 x 1.02), and the
  D-pad's power steps reach it too. The touch can land off the screen then;
  each launch logs the pull, its share of full power and the touch.
- **Launched without A.** `slingshot.lua`'s release cancels by the aiming
  cursor (at least 0.1 s old), not by where the finger is. Letting go of the
  stick (or B) brought the pull back to the slingshot in about six updates
  and lifted at once: the cursor 0.1 s back was still far out, and the bird
  flew. Back at the slingshot the finger now stays `AIM_STILL_NS` before it
  lifts.
- **The time bar flickered.** `abs_ov_yuv` with the picture already up bound
  the planes on units 0, 1, 2 and left unit 2 active; the bar's text then
  bound its texture to unit 2 and was drawn with the Y plane from unit 0:
  garbled, flickering with the pictures. Unit 0 is made active after it.
- **Sound and pictures apart.** One file with both (the 360p file) was read
  in its order and decoded only while there was room for a picture (six,
  0.2 s): its sound, a little behind its pictures in the file, ran dry, and
  the mixer's silence put it further and further behind (-196, -274 ms on
  the Mac). Now its sound is decoded as it is read and its pictures' packets
  wait in a queue (`step_one`, `VQ_MAX`). And the pictures' clock follows the
  sound as heard (`follow_sound`: the ring's first sample time + samples
  taken + time since, less audout's 64 ms queue) instead of the console's
  clock alone; `[video] a/v:` lines every 10 s say how far apart they were
  (on the Mac: about -60 ms at each start, then within a few ms).
- **720p, then 360p.** The player starts on the split 720p streams and keeps
  the 360p file ready (`src[2]`, fetched once the 720p plays). A seek, or the
  reader coming to the pieces YouTube refuses (`refused_from`: a 403 after
  fresh links, or a download that will not come), goes over to the 360p file
  at that time (`switch_to_prog`): the decoders and formats are opened anew,
  the picture on screen stays until the first 360p one (pictures carry their
  own size), and the clock starts again with it. On the Mac (PLAY_ON=1)
  720p played to 57 s of a 267 s video and went on in 360p by itself.
  `tools/test_video.c` now pulls sound by the time gone, as audout does.

### October 2026 update, third round (hardware report)

- **10 fps after the switch to 360p.** The pictures' buffers are sized for
  the 720p stream, and the 360p pictures went in with its 1280-wide rows.
  `abs_overlay.c` sends rows wider than the picture to the texture one at a
  time: 360 + 180 + 180 `glTexSubImage2D` calls a picture, each waiting on
  the GPU, and every frame of the game took about 185 ms. `put_picture` now
  packs the rows at the picture's own width (one call a plane), and
  `tools/test_video.c` checks it. The sound ring is also published once per
  decoded frame instead of once per sample.
- **Launches: not as smooth as Forever, and a light push cancelled.** In
  that level the band was 25 pixels long on the screen (`[level]` lines), so
  the cancel limit (3 units) and the stick's lightest shot (3.15) were less
  than a pixel apart, and the camera moved under the finger between the
  port's look and the game's. `slingshot.lua` shoots from
  `g_aimingAidCursor.cursorToUse`, made each update by
  `slingshot.update_aiming_aid_cursor`, and `DefaultMode.handleInputLogic`
  calls that before `update_drag` and `release`. `abs_ctl.lua` wraps it:
  while the controller holds the bird, the stick's pull (sent each update,
  `abs_lua_set_aim`, in stretches of the band on the screen's axes) becomes
  the cursor in physics units, through `physicsToScreenTransform`'s axes, so
  mirrored levels work too. The pull is kept until the release takes it.
  The report's `aiming` is 2 when it was applied; A then lets go at once,
  and a let-go lifts as soon as the bird is back. Without the hook, the old
  path (wait for the aiming aid) stays.
- **The camera crept toward the slingshot.** `update_drag` calls
  `moveToBirdCamera(300)` each update. The camera does not move during a
  drag (`ignoreCameraMovement`), but the sweep shows once the bird is let
  go, so every cancel moved the view a little. While the controller holds
  a bird, `moveToBirdCamera` does nothing. A finger's grab is unchanged.
- **The Lazer bird's hand did not come.** After a launch the stick was
  still pushed and the report still showed the bird on the slingshot, so
  the port took it again: a touch while a bird flies is its power. As in
  Forever (`launched`), no grab until the stick rests, and not for 0.4 s.
- **Y: the game's camera** (from Forever): a bird in the air is followed,
  else the slingshot's view, and at the slingshot the starting zoom
  (`currentZoomedScale` at the larger of the two ends' scales, as the
  level's start sets it). The power-ups bar moved to -, and holding -
  calls the Space Eagle.
- **The Eggsteroids opened on page 2.** Two things can do that. The game
  opens a level selection at `SettingsWrapper:getLastLevelPage(folder)`,
  the page of the last level started there. The port also kept one focus
  memory for every level selection (the screen's name was the same), put
  the focus near where it had been in another episode, possibly on another
  page, and turned to it. Level selections are now named per episode
  (`L<folder>`), a focus brought back from memory stays on the screen, and
  the focused button is brought into view only after the player has moved
  it. The Eggsteroids open on their first page when come to from the
  planets (back from one of their levels, on its page). `debug.log` says
  which page each level selection opened at and why each page turned.
- **Popups.** Deep Impact now has url.lua's own picture,
  `BLOCK_MINER_NASAGEAR2` (EGGSTEROID_INGAME_ROVERS, like the rovers').
  Eggsteroid S's level-end button (`SAMSUNG_URL`, "Visit Samsung GALAXY Note
  site!", the galaxyvideo link) got the generic link popup. It now has its
  own, with the Galaxy Note video (e1D34AIuXiY). The rovers' and Deep
  Impact's links went to NASA web pages, not videos; their popups now play
  NASA's own: Phoenix yfokc0xdKJU, Spirit F1bfawJoPJ8, Opportunity
  1Ll-VHYxWXU (NASA JPL), Viking uhpQ670XGaM (NASA), Pathfinder 3E9BcdFYENg
  (JPLraw's animation reel), Deep Impact 62ViFp5R_CE (NASA Video's
  encounter animation), Dawn a3NF-r98y1M and Orion jrDv0OdMt5s (NASA),
  OSIRIS-REx O8R2hsoIgTc (NASA Goddard). Each was checked with
  `tools/test_video.c`.
- **From Forever, in the menus:** A holds the button down while it is held
  and the game acts on the release. The D-pad repeats too, and holding the
  stick or D-pad gets quicker (300 ms, then 130 ms down to 50 ms; the
  planets keep their own pace). R is the next page. B on the pause page
  goes back to the level.

### October 2026 update, fourth round (hardware report)

- **Buttons that took two presses.** The A press was dropped when the
  screen could not take it yet. The script reports a level-selection page as
  turning until its camera rests, and the menus then held still and ignored
  A. A focused level on a page still sliding in was not visible, and a busy
  screen (`allowInput` off during a transition) answered nothing. A push
  onto the next page and a quick A did nothing. On the planets, a press
  while they still turned stopped them between two planets
  (`EpisodeSelection`: the press stops the animator, the release picks what
  is under the finger), so it picked nothing. Such a press now waits
  (`press_wait`): on the same screen, once the focused button is on it, the
  page or planets at rest, up to 1.5 s, as a tap if A was let go meanwhile.
  It is dropped if another screen comes. The game's own two-press case
  stays: at a level's end, the first press after a completed mission runs
  the mission check (`MissionSystem.blockInput`), and the buttons wait for
  the mission panel to close.
- **Popups without the ring.** A popup counts as covering the screen when
  its handler answers every touch (asked with one far off the screen).
  Popups whose handler is `ui.Frame`'s only pass touches on, and were not
  seen: New Horizons' network popup among the game's. The screen under them
  kept the focus, and A pressed a button the popup hid. Now any child of the
  menu manager's `notificationsFrame` (the popups' frame) with buttons of
  its own hides what is under it. One without buttons (a toast) does not.
- **debug.log** now names each screen by its frame (`name:address`, the
  name or the game's class), with its button count and where the focus went,
  and logs each A press (the button's id and place), each wait or drop, and
  B. The next report can name the screen that misbehaves.
- **The aimed power's hand** (the Lazer bird) ran off to the left the moment
  it came out: the stick that pulled the bird back was still pushed. It now
  stays at the bird until the stick has come back to the middle
  (`pcur_wait`), and is drawn at 0.7 of the cursor's size
  (`AIM_HAND_SCALE`), as in Angry Birds Forever's port.

### October 2026 update, fifth round (hardware report)

- **The rating prompt** ("If you like Angry Birds Space, please rate it.
  Thanks!": Remind me later / No, thanks / Rate now, the engine's Apprater
  through AlertDialogWrapper) is the one dialog with three buttons:
  `abs_dialog_show` answers it with the neutral button, "No, thanks" (the
  game stops asking), without showing it. The dialogs' left / right went
  the wrong way (the buttons stand right to left, Android's order), and the
  stick did nothing (`stick_lr`): "the controller couldn't get to No,
  thanks".
- **The skip button at a level's end.** SkipButton shows the moment
  `levelCompleted` is set, and the script then reports the level's end:
  but with a bird still held the controls stayed the level's until the
  stick was let go. Now a bird held when the level ends (or a popup or the
  pause page comes) goes back at once -- the pull to nothing, the finger
  lifted the update after (`end_drop`) -- and the ring goes to the skip
  button as it appears.
- **X held did not restart.** The command tapped the HUD's restart button,
  and Space HD 2.2.14 has none (only the pause page's, `RESTART_LEVEL`).
  Now, without one on the screen, the script queues what that button
  queues, `EID_LEVEL_RESTART_CLICKED` (from 'Pause'): GameScene restarts the
  level from anywhere in it (`setLevelLoadingAfterRestartFromPauseMenu`).
- **A flick let go still moved the camera.** Two moves, both the game's own
  sweeps to the slingshot. (1) DefaultMode counts a touch let go within
  15/480 of the screen's width of where it came down as a tap, and a single
  tap (after 0.25 s, the view at the target, no power waiting) runs
  `moveToBirdCamera` from GameScene -- with the bird no longer selected, so
  the wrapper that keeps the camera still while the controller aims let it
  through. A flick under the cancel limit is just that: the finger goes back
  to the grab point and lifts. Now, while the controller holds a bird, the
  `update_aiming_aid_cursor` wrapper clears `tapStarted` / `tapCount`
  (DefaultMode sets them first in the update, then calls it, then checks on
  the release). (2) `update_drag` calls `moveToBirdCamera(300)` from the
  touch's first update, and the script heard of the controller's aim only
  after the touch: now `abs_input` tells it an update before the finger
  comes down (`grab_ready`).
