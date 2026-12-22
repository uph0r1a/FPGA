# Windows

**Status, honestly:** the camera programs (`sender`, `tune_thresholds`, `make_synthetic_video`, `test_sender`) now have a Windows
version of everything that was Linux/macOS-only (serial port and sockets through the Win32 API / Winsock, sleeping, local time,
Ctrl+C). It has been **compiled and linked with the MinGW Windows compiler on Linux, but never run on Windows**: I had no Windows
machine, and the Windows emulator I tried would not start in my sandbox. Treat the first run on your machine as the real test, and
start with `windows_smoke_test.exe` (below).

What is **not** available on Windows: the virtual board (`virtual_board`, `test_e2e`) and `capture_trace`. They use Verilator, `fork`,
pseudo terminals and Linux file locking. Use WSL2 (Ubuntu) for them, see the end.

## Build

1. Install **CMake** and a C++ compiler: *Visual Studio Build Tools* (workload "Desktop development with C++"), or MinGW-w64.
2. Install **OpenCV**: either the prebuilt package from opencv.org (unzip, e.g. to `C:\opencv`), or `vcpkg install opencv4`.
3. From the project folder, in a "Developer Command Prompt" (or any prompt with CMake and the compiler on the PATH):

   ```bat
   build_windows.bat -DOpenCV_DIR=C:\opencv\build
   ```

   (with vcpkg: `build_windows.bat -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake`).
   The programs end up in `camera\bin\`.
4. Windows must find OpenCV's DLLs when a program starts: add OpenCV's `bin` folder (e.g. `C:\opencv\build\x64\vc16\bin`) to the PATH,
   or copy the `opencv_world*.dll` next to `sender.exe`.

## Check that it works

```bat
camera\bin\windows_smoke_test.exe      :: serial/socket code: must end with SMOKE OK
camera\bin\test_sender.exe             :: the camera tests (some need a few seconds)
camera\bin\sender.exe --fake --dry-run :: type 3 1 and Enter: prints the byte, nothing is sent
```

## Use the camera program on Windows

```bat
camera\bin\sender.exe --fake --dry-run          :: type levels by hand: 3 1, ped, night on, em ns ... (nothing is sent)
camera\bin\sender.exe --dry-run                 :: laptop camera, just print the levels
```

To send to the virtual board, see the next section: the virtual board runs in WSL2 and the Windows `sender.exe` connects to it
with `--port socket://localhost:7777`.

`--list-cameras` only exists on Linux; on Windows use `--camera 0`, `--camera 1`, ... The preview window works the same on all systems:
`q` quits, and so does closing it with its X button.

## The virtual board on Windows (WSL2)

Install WSL2 with Ubuntu, then follow the Linux instructions in the README inside Ubuntu (`./build_cpp.sh`,
`virtual_board/bin/virtual_board`). Open `http://localhost:8080` in your Windows browser. A Windows `sender.exe` should be able to
feed it with `--port socket://localhost:7777` (WSL2 normally forwards localhost); that combination is untested.

## Presenting from a Windows machine

The virtual board needs Verilator, so it cannot run natively on Windows. Three ways to present on a Windows PC, from most to least safe.
**Rehearse the one you pick on that exact PC before the presentation**: the Windows camera programs have never been run on Windows.

1. **Your Linux laptop does the work, the Windows PC only shows the page.** On the Linux laptop run `virtual_board/bin/virtual_board --listen-all`
   and the camera program as usual. On the Windows PC open `http://<laptop-ip>:8080` in a browser and project that. Both machines must be on the
   same network (a phone hotspot works). The camera stays on the Linux laptop. Nothing has to be installed on the Windows PC.
2. **Everything on the Windows PC.** Virtual board inside WSL2 (see above), camera program `sender.exe` on Windows
   (`camera\bin\sender.exe --port socket://localhost:7777`), page in the Windows browser. This is the untested combination. The laptop camera is
   used by Windows, not WSL2, which is why `sender.exe` runs on Windows.
3. **Safe fallback: a recording.** Record the screen while the demo runs on the Linux laptop and play the video on the Windows PC. For a live
   version without a camera use the page's own level buttons, which need only the virtual board (options 1 or 2).

## Re-checking the port on Linux

`./check_windows_port.sh` cross-compiles everything for Windows (needs `sudo apt install g++-mingw-w64-x86-64-posix`). It is part of the
GitHub Actions workflow. It proves the code compiles and links, not that it behaves.
