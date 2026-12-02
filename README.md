# Ben 10: Alien Force — Windows static recompilation

This project is a Windows preview of the US Wii release (RWTEG9) using a static recompilation runtime, Aurora graphics, and Windows audio. The repository contains the runtime and launcher. It does **not** contain the copyrighted game disc.

## Quick start

1. Download the repository files, including Git LFS files.
2. Put `Ben10-Launcher.exe` and the `aurora-probe` folder together under `outputs`.
3. Start `outputs/Ben10-Launcher.exe`.
4. Click **Extract ISO/RVZ...** and select your legally owned Ben 10: Alien Force Wii image (`.iso`, `.wbfs`, or `.rvz`). The launcher uses `work/nodtool.exe` to extract it to `work/ben10-disc`.
5. Choose Vulkan and click **Play Game**.

The image must be the US RWTEG9 release. Extraction can take several minutes and needs free disk space. The original ISO/RVZ is never uploaded by this project.

## Manual launch

After extraction, double-click `outputs/ben10-boot.exe`, or run:

```powershell
.\outputs\ben10-boot.exe
```

The launcher and runtime resolve the disc, renderer, and cache relative to the repository. Vulkan is the recommended backend. Direct3D 12 and Direct3D 11 are available from the launcher when supported by the installed graphics driver.

## Legal and support

Use only a disc image made from a game you own. Do not share the ISO, WBFS, RVZ, extracted disc, or copyrighted game assets. Report runtime bugs with the backend, GPU, Windows version, and the launcher log.
