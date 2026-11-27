# Ben 10: Alien Force static recompilation

This workspace targets the US Wii disc RWTEG9, revision 0, using WiiCompiled commit
`ffbde831317c2a3fc7841f53e7244db83f024ff2`.

## Reproduce the translation

The workspace is D:\File\Codex\2026-11-12\d-file-game-wii-ben-10-2. Run these commands in PowerShell from that directory. The extracted data
partition is already in `work/ben10-disc`. If you need to extract it again, use
`work/nodtool.exe extract <path-to-rvz> work/ben10-disc`. Use Python 3 and the
.NET 8 SDK for a fresh translator build.

```powershell
.\outputs\translate-ben10.ps1
```

To reuse the translator built in this workspace with Visual Studio's C# compiler:

```powershell
.\outputs\translate-ben10.ps1 -Translator work/translator-cli/Translator.Cli.dll
```

The profile checks the SHA-256 of `sys/main.dol`. The map generator verifies
that the executable sections in the disc's `files/Game.elf` match the DOL
before reading its function symbols. The DOL entry point is `0x8000403C`.
Startup initializes r13 to `0x8051AC80` and r2 to `0x8051D7C0`.

Generated C++ files, the DOL data initializer and CMake shards are in
`work/ben10-recomp`. The strict translation generated 11,680 C++ functions
from 11,640 unique function symbols and additional discovered starts.

## Compile the translated code

From a Visual Studio x64 developer shell with CMake, Ninja and Clang on PATH:

```powershell
cmake -S outputs -B work/ben10-native-build-d -G Ninja -DCMAKE_CXX_COMPILER=clang++
cmake --build work/ben10-native-build-d --parallel 4
```

This target compiles the translated code as a static library. A playable
Windows executable requires Ben 10 runtime bindings for Wii OS, disc access,
graphics, audio and input. For example, Ben 10's DVDInit is at `0x8037A06C`,
whereas WiiCompiled's existing DVDInit override targets Mario Kart Wii and
also writes to Mario Kart-specific guest globals. The translation and
shard generation use zero Mario Kart native registrations.

The verified x86-64-v3 build is available as `ben10-translated.lib` in this folder. It contains 72 native object files.

## Run the Windows boot diagnostic

The same CMake build also produces `work/ben10-native-build-d/ben10-boot.exe`.
The verified executable is available in this folder. Run it from PowerShell
to keep the startup log visible.

```powershell
.\outputs\ben10-boot.exe
```

The executable loads the translated DOL sections and enters Ben 10's native
boot code at `0x8000403C`. Full boot passes the STM event registration and
reads an in-memory US `SYSCONF` and `setting.txt`. The native IOS layer
handles those requests at the translated SDK submission function. It
delivers configuration callbacks when the SDK polls their status. The
STM event request stays pending, and WiiConnect24 is treated as unavailable.

The diagnostic reads the extracted `RWTEG9` revision 0 data partition from
`work/ben10-disc`. It mounts the original filesystem table and indexes 3,682
nonempty data extents. Use `--disc-dir "PATH"` to select another extracted
copy. Partition reads are served from the original extracted files when the
whole read fits within a file extent. For 32-byte-aligned DMA that extends
past a file, the diagnostic reads any adjacent file bytes and zero-fills
gaps where extraction did not preserve the original disc padding.

The verified Windows boot delivers the disc callbacks, initializes GX and VI,
completes two idle draw-done waits, and runs the game's VI interrupt handler
for four retraces. It stops at the first embedded framebuffer copy (BP register
`0x52`, value `0x004803`). The boot diagnostic dispatches IOS and graphics
interrupts at specific SDK checkpoints. Live rendering, framebuffer copies
into guest RAM, and general interrupt delivery are still pending for gameplay.

Run the live GX check from the workspace root.

```powershell
.\outputs\ben10-boot.exe --live-gx outputs\aurora-probe\ben10-aurora.dll work\ben10-aurora-cache
```

This mode routes the translated game's FIFO directly to Aurora in a hidden
window and checks two display copies to Aurora's host texture. It defers
guest vertex-array bindings and leaves guest framebuffer RAM untouched.
After Aurora shuts down, the check ends the Windows process directly to
work around a hang during DLL detach.

To continue past the two-copy checkpoint, use `--extended-gx` with the same
DLL and cache arguments. The extended boot delivers the game's draw-done
callback when its video flip waits on the semaphore and pumps IOS replies
at DVD status polls. It reaches four display copies, 12 retraces, and the
first game configuration file read and completion callback. The translated
Wii SDK `AIInit` then completes using an emulated sample counter driven by
the PowerPC timebase. The build bypasses the Wii's hardware sample-rate
converter settling calibration. `AXInit` now completes the first DSP task's
mailbox exchange and runs the translated DSP interrupt handler and AX startup
callback. AX configures a validated 12-block DMA buffer at guest physical
address `0x004B4B80`. This boot model retains the DMA register state without
draining the buffer, delivering recurring DMA interrupts, or playing audio.
The game continues through additional disc reads and Wii Remote initialization.
The host marks WUD ready with no paired remotes and lets the translated WPAD
code initialize the channels. The extended boot submits direct vertex data to
Aurora and exits successfully after its first display copy containing geometry.
The verified run submitted two draws before display copy five. The first draw
was a format-7 quad (`0x87`) with four 20-byte vertices. Indexed vertices,
and guest framebuffer writeback remain pending.

Double-click ben10-boot.exe in the outputs folder to launch the Windows
preview. It uses the bundled renderer in outputs/aurora-probe, the
extracted game in work/ben10-disc, and saves under work/ben10-aurora-cache.
The launcher resolves these paths relative to the executable.

To specify a different cache folder, run the preview from the workspace root.

```powershell
.\outputs\ben10-boot.exe --run-gx outputs\aurora-probe\ben10-aurora.dll work\ben10-aurora-cache
```

Close the window to exit while the game is presenting frames. Use `--gx-soak`
with the same arguments for a hidden check that exits after 300 display
copies. These modes use the bundled version of `ben10-aurora.dll`.
The hidden run completed all 300 copies and submitted 311 draw packets on Vulkan.
An optional positive integer after the cache directory sets the copy count.
The windowed preview was also verified through 60 copies, then closed normally.
The windowed mode exposes a basic keyboard-backed Wii Remote on channel 0.
With the preview focused, arrows map to the D-pad, Enter to A, Backspace to B,
Space to Plus, and 1 and 2 to the matching remote buttons. WASD maps to the Nunchuk stick, and Z and C map to the matching Nunchuk buttons. The mapping covers
buttons only. The windowed test verified that Enter, Space, and 2 arrived in
the game's input poll as A, Plus, and 2. Menu navigation and gameplay have
yet to be verified.
The live FIFO also binds supported non-paletted textures from guest RAM after
checking their size against the mapped region. A window capture still showed
a black game area, so texture binding alone did not establish visible output.
The runtime treats the game's save-data directory as empty when IOS queries
file attributes. This lets the boot continue past its `banner.bin` check.
The longer Vulkan check passed that lookup and exited successfully after
1,200 display copies and 660 draw packets. Save persistence remains pending.
A 3,000-copy run also exited successfully with 660 draw packets. The unchanged
draw count after 1,200 copies indicates that the display loop kept running
without submitting additional geometry. Gameplay was not verified.

Capture and replay the GX startup state from the workspace root.

```powershell
.\outputs\ben10-boot.exe --gx-trace work\ben10-gx.bin
.\outputs\aurora-probe\ben10-aurora-probe.exe work\ben10-gx.bin work\ben10-aurora-cache
```

The boot command saves 364 complete state packets before stopping at the
framebuffer copy. The standalone probe replayed 348 packets on D3D12/Vulkan and
deferred 16 guest vertex-array bindings, which require host pointers and
lengths. The probe uses a hidden window and exercises the renderer separately
from the game. `dxil.dll` and `dxcompiler.dll` are bundled in `outputs/aurora-probe`,
enabling native Direct3D 12 execution alongside Vulkan. Set `BEN10_BACKEND=D3D12`
or `BEN10_BACKEND=VULKAN` to select the backend explicitly.

To verify the disc read path independently:

```powershell
.\outputs\ben10-boot.exe --disc-check
```

This compares the first 32 bytes read through disc ioctl `0x71` against the
same bytes from the extracted `banner.tpl`.

The EXI model uses an in-memory SRAM image and synchronous transfers. The
serial debug probe has no external accessory attached, and all four SI
channels report no controller. The boot information uses the US disc ID
and IOS33, the IOS slot requested by the disc TMD.

Run the translated audio initialization independently:

```powershell
.\outputs\ben10-boot.exe --audio-init
```

This diagnostic supplies the SDK's stack, SDA registers and arena-high pointer,
runs Ben 10's translated `__OSInitAudioSystem`, and verifies that the routine
restores the RAM scratch word. The DSP model completes polled ARAM transfers
synchronously and provides the SDK initialization mailbox reply. It has no
audio playback or DSP microcode execution.

Hardware references: [PI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/ProcessorInterface.cpp),
[IPC](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/WII_IPC.cpp),
[MI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/MemoryInterface.cpp),
[DSP](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/DSP.cpp),
[DSP startup mailbox](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/DSPHLE/UCodes/INIT.cpp),
[AI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/AudioInterface.cpp),
[EXI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/EXI/EXI_Channel.cpp),
[IPL/SRAM](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/EXI/EXI_DeviceIPL.cpp),
[SI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/SI/SI.cpp),
[DI](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/DVD/DVDInterface.cpp),
[IOS disc commands](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/IOS/DI/DI.h),
[IOS STM](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/IOS/STM/STM.cpp),
[SYSCONF](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/SysConf.cpp),
[setting.txt](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Common/SettingsHandler.cpp),
and [IOS version and memory layout](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/IOS/VersionInfo.cpp).

Set the PowerShell environment variable `BEN10_GX_READBACK` to `1` before
running `--gx-soak` with a limit of 660 to log GPU pixel counts for display
copies 5, 300, and 660. The Vulkan test found 0, 290,290, and 0 non-black
pixels, respectively, out of 291,840 per copy. The late black frame is
already black in the display-copy texture before window presentation.

In a 700-copy run, the guest requested a thread from gcBackgroundLoader::LoadGame.
The last draw was at copy 634. The guest call chain at copy 664 was still in
the background loader's render loop. A trial that pumped IOS replies at each
retrace reached 780 copies with the same draw count and black sample at copy
660. The current build retains thread and frame diagnostics for this stall.
The loader running flag was still set at copy 664. The game clears it only after the worker returns from its load routine.

The extended boot runs both startup loader phases synchronously on the
guest main thread. It calls the translated loader routine and its completion
callback. The verified run passed the loading loop and stopped at GX opcode
0x40 (display-list call) after 638 display copies and 660 draw packets.
General guest thread scheduling remains pending.

The live GX bridge now validates and expands aligned guest display lists
through the same decoder used for the live FIFO. The first list contained
128 bytes at guest address 0x80E054C0. The Vulkan soak passed 700 display
copies with 908 draw submissions. Nested lists and unsupported commands
still stop with a diagnostic.
With display-list support, copy 660 contained 1,497 non-black pixels on Vulkan.

A Vulkan run with both startup loader phases enabled reached 750 display copies and 2,452 draw submissions.

The windowed build reports a keyboard-backed Nunchuk on channel 0.
The game advanced past its Nunchuk connection prompt, but the next screen
showed severe color and texture corruption. Menu navigation remains unverified.
The two map-loader phases also return with the synchronous loader path. The windowed test bypassed the Nunchuk prompt and stopped at GX opcode 0x99 (indexed triangle strip, format 1) after 381 display copies and 797 draws.

Live GX supports indexed vertex draws by binding bounded guest arrays. The
windowed run completed the first indexed draw with four arrays and reached
723 display copies and 8,617 draw submissions. Aurora uses a 32 MiB frame
storage buffer and reuses array bindings until a larger range is needed.
The next stop is a GX EFB-to-texture copy (BP 0x52, value 0x010263).

The windowed build reached the Profiles menu and opened the profile-creation
confirmation with keyboard input. Aurora handles the observed EFB color and
depth copies as host textures. IOS lists the game's save-data directory as
empty. Profile creation, persistent saves, and playable levels remain unverified.

After confirming profile creation, the game now passes IOS GetUsage for
the title save directory and the system directories it checks. This
save-space check uses zero blocks and inodes for the synthetic NAND.
The next request is ISFS CreateDir (ioctl 3). No profile has been written.

Profile 1 creation now writes 2,080 bytes to Ben101/Ben101 and 29,344
bytes to banner.bin in the simulated IOS filesystem. The files are kept
in memory and disappear when the process exits. Persistent save storage
and profile reload remain pending.

The windowed build now saves profiles and banner data to ben10-saves.bin in
the CACHE_DIR passed to --run-gx. Reuse that directory to reload profiles.
The image is replaced on file close after a write. Use one windowed instance
per cache directory. A restart test restored both files, listed Profile 1,
and read its 2,080 bytes through the game's IOS calls. The game reached an
in-game loading tip. Gameplay beyond loading remains unverified.

The saved-profile level test reached the loading tip and later failed in
gcBackgroundLoader::WaitForFinish. The original guest caller return address
was still intact, but the active stack pointer and loader register changed
before the routine returned. Loader-wait checks now stop on that mismatch.
No level controls were verified.

During level loading the preview services queued IOS completions at the
loader's yield points on the current guest stack. In the saved-profile test
this avoided the earlier stack mismatch. After five seconds the diagnostic
stopped at gcMap::WaitForBackgroundLoad (return address 0x80193E68), with
the loader running flag still set. The first playable level remains pending.

The current windowed build also runs later gcBackgroundLoader jobs
synchronously, identified by their translated Run method. The saved-profile
test reached the first carnival level, showed Ben in combat, received keyboard
movement and A-button input, rendered through at least 960 display copies,
and closed with exit code 0. Full guest scheduling, audio playback, later
levels, and campaign completion remain unverified.

Set BEN10_PROBE_AUDIO_DMA=1 to opt into the startup DMA diagnostic. It
inspects up to 64 buffers and invokes the translated DMA completion handler.
The captured DSP microcode is 8192 bytes with Ector hash 347112ba, which
matches WiiCompiled's AX parameter-block layout with no per-millisecond
update fields. The game submitted a 128-word list on each completion and
acknowledged each DSP yield with a task-continue response. Each command
list linked 96 voice parameter blocks with zero active voices in the
startup sample. AX wrote its requested PCM output address into the command
list for the buffer opposite the one just completed. Each completed buffer
held 192 zero samples in the unmodified startup run. The diagnostic now
runs WiiCompiled's mixer inline and uses the bundled dsp_coef.bin beside
ben10-boot.exe for resampling coefficients. In a temporary controlled
test, feeding the game command list a nonzero input produced all 192
expected PCM samples in the next DMA buffer.

Movie audio and its DMA timing run automatically in the windowed preview.
The translated movie player uses that timing to drain its audio buffers
and continue advancing the picture. To enable experimental gameplay audio
as well, run:

```powershell
$env:BEN10_AUDIO = '1'
.\outputs\ben10-boot.exe --run-gx outputs\aurora-probe\ben10-aurora.dll work\ben10-aurora-cache
```

Audio DMA uses elapsed host time and is serviced during the preview's
retrace wait, after the retrace handler, and after queued IOS replies are
delivered during disc polling and loader waits. Each completed IOS reply
provides a service point, including replies delivered in a batch. Catch-up is capped at 96 ms
after a render or load stall. The preview submits stereo PCM to the
default Windows playback device. The prebuffer starts at 36 ms and grows
by 12 ms per empty-queue event, up to 96 ms. The shutdown log counts queued
buffers, empty-queue events, full-queue drops, catch-up limits, and the
longest interval between audio service calls. Long-gap log entries report
the previous and current service points and the guest caller and stack
when service resumed. The original diagnostic remains available on its own with BEN10_PROBE_AUDIO_DMA=1.

The windowed saved-profile test verified that Windows accepted both
intro movie PCM and AX-mixed PCM after the intro. The AX trace identifies
the actual mixer output address when the following DMA buffer is queued.

With continuous audio enabled, the runtime also services DMA at frame-flip
entry, between map update and draw, at the start and end of loader drawing, between loader phases, and at
the map cinematic-skip and profile minimum-load-time yield points. Audio
is also serviced at the start of safety-screen frames and after the
warning draw, and before movie decode, before movie draw, and after that
draw. The saved-profile test no longer showed two one-second
audio service gaps after profile reads. The latest startup run reported its longest gap before frame flip in the
fullscreen loading-screen loop.

The Windows renderer requests Vulkan first and lets Aurora fall back when
the requested backend is unavailable. The FIFO bridge applies the guest's
one-write BP mask to texture addresses and EFB copy state, in step with
Aurora's BP decoder.

The startup THP decoder now transfers its tiled video planes from Wii
locked cache into guest RAM before the renderer samples them. This fixes
the full-screen magenta corruption reproduced during the legal intro.

The preview schedules each video retrace from the previous one, so time
spent rendering counts toward the 60 Hz field interval. The Windows
build uses a high-resolution waitable timer for the remaining wait and
continues servicing audio during it.

Consecutive disc reads reuse the open file stream. The log reports movie
opens and disc errors by default. Set BEN10_TRACE_DISC=1 to trace every
movie read and disc callback.
