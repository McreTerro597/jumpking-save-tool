# Jump King Save Point Tool

A custom save point tool for **Jump King (Steam, 64-bit)**. Press **F1** to record your current position and **F2** to teleport back instantly — no game restart required. Written in native Win32 C++ with no third-party dependencies.

## Features

- **F1** — Save the current position as a checkpoint (up to 2 points; adding a third removes the oldest point)
- **F2** — Return to a checkpoint; toggles between the two points, prioritizing the most recent one
- **F3** — Manually re-locate the coordinate addresses
- Automatic prompt sound and coordinate detection when the game starts, with automatic re-location after a game restart
- Administrator privilege check with UAC elevation, single-instance protection, system tray icon, and a dark DEBUG window

## Usage

1. Build `JumpKingSavePoint_native.exe` (see below) and run it (accept the UAC prompt)
2. Enter the game screen — the tool automatically locks onto the coordinates and plays a confirmation sound
3. In game, press **F1** to save a point, move away, then press **F2** to return to it

> On first run, `jumpking_exe_cfg.json` is created next to the executable to store the coordinate addresses and checkpoints. No manual setup is needed.

## Build

Requires MinGW-w64 GCC (C++17):

```bash
g++ -O3 -std=c++17 -mwindows -municode -static -s -o JumpKingSavePoint_native.exe jumpking_native.cpp -luser32 -lgdi32 -lshell32 -lkernel32 -lwinmm -lpsapi
```

The resulting executable is ~344 KB, statically linked, and depends only on standard Windows system DLLs.

## Note

For single-player personal backup and convenience only. Please do not use it in online play or in ways that violate the game's terms of service.
