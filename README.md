![Build](https://github.com/ioquake/ioq3/workflows/Build/badge.svg)

                   ,---------------------------------------.
                   |   _                     _       ____  |
                   |  (_)___  __ _ _  _ __ _| |_____|__ /  |
                   |  | / _ \/ _` | || / _` | / / -_)|_ \  |
                   |  |_\___/\__, |\_,_\__,_|_\_\___|___/  |
                   |            |_|                        |
                   |                                       |
                   `--------- https://ioquake3.org --------'

The intent of this project is to provide a baseline engine which may be used
for further development and to play _Quake 3: Arena,_ _Team Arena,_ and mods.

Our source code is at https://github.com/ioquake/ioq3 
If you aren't there, then this isn't ioquake3, it's someone else's project.

Some of the major features currently implemented are:

  * CMake meta-build system
  * SDL 2 backend
  * OpenAL sound API support (multiple speaker support and better sound
    quality)
  * Full x86_64 support on Linux
  * VoIP support, both in-game and external support through Mumble.
  * MinGW compilation support on Windows
  * AVI video capture of demos
  * Much improved console autocompletion
  * Persistent console history
  * Colorized terminal output
  * Optional Ogg Vorbis support
  * Much improved QVM tools
  * Support for various esoteric operating systems
  * cl_guid support
  * Web server download redirection
  * Multiuser support on Windows systems (user specific game data
    is stored in "%APPDATA%\Quake3")
  * PNG support
  * Web support via Emscripten
  * console scaling with con_scale
  * Many, many bug fixes

The map editor and associated compiling tools are not included. We suggest you
use a modern copy from http://icculus.org/gtkradiant/.

The original id software readme that accompanied the Q3 source release has been
renamed to id-readme.txt so as to prevent confusion. Please refer to the
website for updated status.

## Just want to play ioquake3?
Check out our Player's Guide here:
https://ioquake3.org/help/players-guide/

## Want to run a server?
Our SysAdmin guide is here:
https://ioquake3.org/help/sys-admin-guide/

## Visit our forums
If you've got issues that you aren't sure are worth filing as bugs, or just
want to chat:
https://discourse.ioquake.org

## I'm going to fork ioquake3 and do my own thing!
Please update your fork's README.md to credit the ioquake3 project and inform users
what project they're looking at so you get credit for your work. 

Feel free to make a thread on our forums to let people know about
your project. We're looking forward to hearing about it.

## Unreal picture

This branch keeps [ioquake3](https://github.com/ioquake/ioq3) as the game. A second program, `misc/ue_spike/Ioq3Spike`, draws the view in Unreal Engine 5.9. ioquake3 still runs the match. The picture is Windows only. The idea is in `UE_REBUILD_PLAN.md`. The steps and the checked details are in `UE_REBUILD_IMPL.md`. The from-scratch model brief is in `UE_REBUILD_REMAKE.md`.

You need a legal copy of Quake III Arena. The pk3 files are not in this repo. Maps you import into Unreal are retail data. Leave them out of git. `Content/Porter` is already ignored.

Phase 7 keeps the structural shell (floors, walls, ceilings, doors) so movement and shots stay on the BSP. Ornaments, effects, surface materials, players, and weapons are remade from scratch, inspired by the retail look and not copied from it. Phase 8, not built yet, is the download for someone who does not install Visual Studio or Unreal: the two programs and those new materials. The picture builds the shell from that player's Steam `pak0` and does not ship the mesh.

### Install

1. Install [Quake III Arena](https://ioquake3.org/buy). Remember the folder that contains `baseq3\pak0.pk3`. Below, that folder is `Q3`. A Steam copy is often `D:\SteamLibrary\steamapps\common\Quake 3 Arena`.
2. Install [Visual Studio Community](https://visualstudio.microsoft.com/vs/community/), 2022 17.14 or newer, or Visual Studio 2026. Select **Game development with C++**. That brings the MSVC toolset Unreal expects (minimum 14.38, recommended 14.50), a Windows 11 SDK (minimum 10.0.22621), and the .NET runtime Unreal Build Tool uses. Leave the Visual Studio "Unreal Engine installer" checkbox off when the Epic Games Launcher is already installed. That checkbox is an old launcher package, and it fails while the launcher is running.
3. Install [Unreal Engine 5.9](https://www.unrealengine.com/) from the Epic Games Launcher. The Windows editor target is enough. Leave Android, iOS, consoles, and engine source unchecked. No marketplace packs or starter content. The launcher should record the engine root under `HKEY_CURRENT_USER\SOFTWARE\Epic Games\Unreal Engine\Builds` as the value `5.9`.
4. Install [CMake](https://cmake.org/cmake/download) 3.25 or newer, and [Ninja](https://github.com/ninja-build/ninja/releases). `ninja` must be on `PATH`. Visual Studio also ships a copy under `Common\IDE\CommonExtensions\Microsoft\CMake\Ninja`.

### Build the game

Open **x64 Native Tools Command Prompt** and run this from the repo root. The build copies `SDL2.dll` next to `ioquake3.exe`.

```
cmake -S . -B build-spike -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SERVER=OFF -DBUILD_GAME_QVMS=OFF -DBUILD_GAME_LIBRARIES=OFF -DUSE_OPENAL=OFF -DUSE_HTTP=OFF -DUSE_CODEC_VORBIS=OFF -DUSE_CODEC_OPUS=OFF -DUSE_VOIP=OFF -DUSE_MUMBLE=OFF -DBUILD_RENDERER_GL1=OFF -DBUILD_RENDERER_GL2=OFF
cmake --build build-spike --target ioquake3 renderer_unreal ue_porter
```

Quit ioquake3 before you build again. A running game locks `renderer_unreal.dll`.

### Build the picture

Close Unreal Editor and ioquake3, then build the editor module. `UE` is the engine root, the folder that contains `Engine`.

```
"%UE%\Engine\Build\BatchFiles\Build.bat" Ioq3SpikeEditor Win64 Development "-Project=%CD%\misc\ue_spike\Ioq3Spike\Ioq3Spike.uproject" -WaitMutex
```

The first build compiles the engine tools it needs and takes a while. Later builds are the `Ioq3Spike` module.

### Import one map

The repo has no textured levels. Until you import a map, the picture draws a flat colored mesh. This writes retail geometry under your temp folder and into `misc\ue_spike\Ioq3Spike\Content\Porter`. Do not commit either.

Close Unreal Editor first. A commandlet cannot open the project while the editor has it.

```
build-spike\Release\ue_porter.exe export "%Q3%\baseq3\pak0.pk3" maps/q3dm1.bsp "%TEMP%\ioq3-spike\porter"
set IOQ3_PORTER_GLTF=%TEMP%\ioq3-spike\porter\q3dm1.gltf
"%UE%\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "%CD%\misc\ue_spike\Ioq3Spike\Ioq3Spike.uproject" -ExecutePythonScript="%CD%\misc\ue_porter\import_gltf.py" -stdout -FullStdOutLogOutput -unattended -nosplash -DDC-ForceMemoryCache
```

In PowerShell, `%TEMP%` and `%Q3%` are not expanded. Use `$env:TEMP`, and set `IOQ3_PORTER_GLTF` with `$env:IOQ3_PORTER_GLTF = ...` before the commandlet. Do not pass `-NullRHI`. The importer leaves Nanite off and checks that the saved mesh still has the solid triangle count. Enabling Nanite replaces LOD 0 with a reduced fallback. Set `IOQ3_PORTER_MESH_ONLY=1` to replace the meshes and leave the picture level, including its saved lights, in place.

When it works, `%TEMP%\ioq3-spike\porter\q3dm1.import.txt` starts with `IMPORT q3dm1`. A failure prints `IMPORT FAIL` in `misc\ue_spike\Ioq3Spike\Saved\Logs\Ioq3Spike.log`. Repeat the export and the import with `maps/q3dm2.bsp` for the other checked map. A map you have not imported stays on the colored mesh.

If the commandlet adds an `AndroidFileServerRuntimeSettings` section to `misc\ue_spike\Ioq3Spike\Config\DefaultEngine.ini`, delete that whole section before you commit. It contains a generated token.

### Play

Use a separate home directory so this run does not change the config in your Quake install. Leave that home without a `q3config.cfg` on the first start. The game then uses the stock binds from `pak0`: WASD and mouse look.

```
build-spike\Release\ioquake3.exe +set fs_basepath "%Q3%" +set fs_homepath "%TEMP%\ioq3-spike\home-default" +set cl_renderer unreal +set sv_pure 0 +set s_initsound 0 +set r_fullscreen 0 +set developer 1 +set logfile 2 +devmap q3dm1
```

`fs_basepath` is the folder that contains `baseq3`, not `baseq3` itself. Run this exe from `build-spike\Release`. It finds `Ioq3Spike.uproject` two folders above itself. Start ioquake3 only. It opens the Unreal window, hides its own window, and connects to `127.0.0.1:27971`. Click the Unreal window and play there. This build leaves sound off.

`ue_picture` chooses the picture. It applies when the picture starts. `import` is the default: the porter levels under `/Game/Porter`, built from your `pak0`. `remake` loads `/Game/Remake` instead. Those are the modern maps and models made for this project. A remake map that is not built yet leaves the imported shell off. An imported model stays until a mesh exists under `/Game/Remake/Models`.

```
+set ue_picture import
+set ue_picture remake
```

The client log prints `unreal picture mode import` or `unreal picture mode remake`. The picture log prints `ioq3 spike: picture mode` with the same word.

The client log should contain `unreal picture launched`. After the level streams in, `Ioq3Spike.log` contains `porter level q3dm1 shown`. The log paths are `%TEMP%\ioq3-spike\home-default\baseq3\qconsole.log` and `misc\ue_spike\Ioq3Spike\Saved\Logs\Ioq3Spike.log`.

If the picture does not open, the engine was not in the `5.9` registry value and not at `D:\Unreal Engine\UE_5.9`. Set the two cvars to full paths and start again:

```
+set ue_editor "%UE%\Engine\Binaries\Win64\UnrealEditor.exe" +set ue_project "%CD%\misc\ue_spike\Ioq3Spike\Ioq3Spike.uproject"
```

Closing the Unreal window quits ioquake3. You can also quit from its console (`quit`). A console line needs a leading `/`, or the game treats it as chat. Slash and hyphen are both accepted. If a crash left `ioq3.pid` in the home `baseq3` folder, the next start asks about a safe video mode. Choose No, or delete that pid file while the game is not running.

`ue_spike_view` is a software checker on the same port. Leave it closed while you play.

### Packaged picture

A player does not need Unreal or Visual Studio. Package the game target, then put `Ioq3Spike.exe` and the staged engine files next to `ioquake3.exe`, `renderer_unreal.dll`, and `SDL2.dll`. ioquake3 starts that exe. Point `fs_basepath` at the Steam folder that contains `baseq3`. The pk3s stay in Steam.

Close the editor first. `UE` is the engine root.

```
"%UE%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun -project="%CD%\misc\ue_spike\Ioq3Spike\Ioq3Spike.uproject" -noP4 -platform=Win64 -clientconfig=Development -build -cook -stage -pak -archive -archivedirectory="%CD%\build-spike\picture"
```

The staged exe is `build-spike\picture\Windows\Ioq3Spike.exe`. Materials live in `Content/Spike` and are created with `misc/ue_porter/make_spike_materials.py` through `UnrealEditor-Cmd -ExecutePythonScript`. Those materials are project files and are cooked. Imported maps under `Content/Porter` are retail data and must not be cooked into a download. A map that was not imported stays the colored mesh. Phase 8 is the later step that builds that shell on the player's machine from their own `pak0`.


# Thank You:
---
<p>
<a href="https://www.discourse.org/">Discourse<br/>
<img src=
"https://user-images.githubusercontent.com/1681963/52239617-e2683480-289c-11e9-922b-5da55472e5b4.png"
 width="300px"></a>
</p>
---
<p>
<a href="https://icculus.org/">icculus dot org<br/>
<img src="http://icculus.org/icculus-org-now.png" width="300px"></a>
</p>
---
<p>
<a href="https://nuclearmonster.com/">Nuclear Monster<br/>
<img src="https://user-images.githubusercontent.com/903791/152968830-dd08737b-55c6-4ac6-9610-31121ea0e8c6.png" width="300px"></a>
</p>

# Compilation and installation
**Note that for all of these platforms, if you want to play _Quake 3: Arena_ or 
the expansion pack, _Team Arena_, you'll still need to buy a copy of the game.**
The _Quake 3_ game source code is freely available under the GPLv2, not the game data.

You can get links to buy and support the project here: https://ioquake3.org/buy/


You can make your own mod that either requires the original game data or a new game  
that does not. Please read the **Creating standalone games** section for more information
on the latter.

For *nix,
  1. `git clone git://github.com/ioquake/ioq3.git`
  2. `cd ioq3`
  3. Install dependencies according to your operating system's instructions.  
     for apt-based systems, `sudo apt install cmake libsdl2-dev`
  4. `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`
  5. `cmake --build build`
  6. The resulting files will be in the `build` directory.

For Windows,
  1. Install Visual Studio Community Edition from Microsoft.
     https://visualstudio.microsoft.com/vs/community/
  2. Install CMake https://cmake.org/cmake/download
  3. Clone our git repository either using the command-line or a GUI tool:  
      `git clone git://github.com/ioquake/ioq3.git`
  4. Compile using Visual Studio by selecting our CMakeLists.txt and clicking Build.
  5. Or using the command-line: `cmake -S . -B build -G "Visual Studio 17 2022"`
  6. `cmake --build build --config Release`

For macOS,
  1. Install XCode.
  2. Install CMake via homebrew https://brew.sh or your package manager of choice.
  3. `git clone git://github.com/ioquake/ioq3.git`
  4. `cd ioq3`
  5. `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`
  6. `cmake --build build`
  7. Copy the resulting `ioquake3.app` in `/build/`
     to your `/Applications/ioquake3` folder.

For Emscripten,
  1. Follow the installation instructions for the Emscripten SDK including
     setting up the environment with emsdk_env. https://emscripten.org/
  2. `git clone git://github.com/ioquake/ioq3.git`
  3. `cd ioq3`
  4. `emcmake cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`
  5. `cmake --build build`
  3. Copy or symlink your baseq3 pk3 files into the `build/Release/baseq3`
     directory so they can be loaded at run-time. Only game files listed in
     `client-config.json` will be loaded.
  4. Start a web server serving this directory. `python3 -m http.server`
     is an easy default that you may already have installed.
  5. Open `http://localhost:8000/build/Release/ioquake3.html`
     in a web browser. Open the developer console to see errors and warnings.
  6. Debugging the C code is possible using a Chrome extension. For details
     see https://developer.chrome.com/blog/wasm-debugging-2020

Installation, for *nix
  1. Set the CMAKE_INSTALL_PREFIX to your prefered installation directory.
     By default it will be set to /opt/quake3/.
  2. `cmake --install build`.

The following CMake variables may be set, using `-D` on the command line.

```
  BUILD_SERVER            - build the 'ioq3ded' server binary
  BUILD_CLIENT            - build the 'ioquake3' client binary
  BUILD_RENDERER_OPENGL1  - build the opengl1 client / renderer library
  BUILD_RENDERER_OPENGL2  - build the opengl2 client / renderer library
  BUILD_GAME_LIBRARIES    - build the game shared libraries
  BUILD_GAME_QVMS         - build the game qvms
  BUILD_STANDALONE        - build binaries suited for stand-alone games

  USE_RENDERER_DLOPEN     - build and use the renderer in a library
  USE_OPENAL              - use OpenAL where available
  USE_OPENAL_DLOPEN       - link with OpenAL at runtime
  USE_HTTP                - enable http download support
  USE_CODEC_VORBIS        - enable Ogg Vorbis support
  USE_CODEC_OPUS          - enable Ogg Opus support
  USE_MUMBLE              - enable Mumble support
  USE_VOIP                - enable built-in VoIP support
  USE_FREETYPE            - enable FreeType support for rendering fonts

  USE_INTERNAL_LIBS       - build internal libraries instead of dynamically
                            linking against system libraries; this just sets
                            the default for USE_INTERNAL_ZLIB etc.
  USE_INTERNAL_SDL        - link against internal SDL (if available)
  USE_INTERNAL_ZLIB       - build and link against internal zlib
  USE_INTERNAL_JPEG       - build and link against internal JPEG library
  USE_INTERNAL_OGG        - build and link against internal ogg library
  USE_INTERNAL_VORBIS     - build and link against internal Vorbis library
  USE_INTERNAL_OPUS       - build and link against internal opus/opusfile libraries

  EMSCRIPTEN_PRELOAD_FILE - set to 1 to package 'baseq3' (BASEGAME) directory
                            containing pk3s and loose files as a single
                            .data file that is loaded instead of listing
                            individual files in client-config.json

  CMAKE_BUILD_TYPE        - on single config CMake, set to Debug or Release
```

The defaults for these variables may differ depending on the target platform.


# OpenGL ES support

The opengl2 renderer (the default) supports OpenGL ES 2+. Though there
are many missing features and the performance may not be sufficient for
embedded System-on-a-Chip and mobile platforms.

The opengl1 renderer does not have OpenGL ES support.

The opengl2 renderer will try both OpenGL and OpenGL ES APIs to find one that
works. The `r_preferOpenGLES` cvar controls which API to try first.
Set it to -1 for auto (default), 0 for OpenGL, and 1 for OpenGL ES. It should be
set using command line arguments:

    ioquake3 +set cl_renderer opengl2 +set r_preferOpenGLES 1


# Filesystem

Compared to the original release, user configuration and data files are stored
in more modern locations. If you want a different behaviour a specific path
can be provided by adding `+set fs_homepath <path>` to the command line.

### Windows

`C:\Users\<username>\AppData\Roaming\Quake3`

### macOS

`/Users/<username>/Library/Application Support/Quake3`

### Linux

`/home/<username>/.config/Quake3` Configuration files.
`/home/<username>/.local/share/Quake3` Data files (pk3s etc.).
`/home/<username>/.local/state/Quake3` Other internal runtime files.

These directories correspond to the Free Desktop XDG Base Directory
Specification. The original release used `/home/.q3a`. This will be used if
present, however in this case a prompt will be shown suggesting migration to
the above locations, if desired.

# Console

## New cvars

```
  cl_autoRecordDemo                 - record a new demo on each map change
  cl_aviFrameRate                   - the framerate to use when capturing video
  cl_aviMotionJpeg                  - use the mjpeg codec when capturing video
  cl_guidServerUniq                 - makes cl_guid unique for each server
  cl_cURLLib                        - filename of cURL library to load (non-Windows)
  cl_consoleKeys                    - space delimited list of key names or
                                      characters that toggle the console
  cl_mouseAccelStyle                - Set to 1 for QuakeLive mouse acceleration
                                      behaviour, 0 for standard q3
  cl_mouseAccelOffset               - Tuning the acceleration curve, see below

  con_autochat                      - Set to 0 to disable sending console input
                                      text as chat when there is not a slash
                                      at the beginning
  con_autoclear                     - Set to 0 to disable clearing console
                                      input text when console is closed
  con_scale                         - Scales console text to make it legible at
                                      high resolutions. Defaults to 1. Maximum
                                      is 4. Accepts fractional values (1.5).
  con_notifylines                   - The number of lines to display in the
                                      notify area

  in_joystickUseAnalog              - Do not translate joystick axis events
                                      to keyboard commands

  j_forward                         - Joystick analogue to m_forward,
                                      for forward movement speed/direction.
  j_side                            - Joystick analogue to m_side,
                                      for side movement speed/direction.
  j_up                              - Joystick up movement speed/direction.
  j_pitch                           - Joystick analogue to m_pitch,
                                      for pitch rotation speed/direction.
  j_yaw                             - Joystick analogue to m_yaw,
                                      for yaw rotation speed/direction.
  j_forward_axis                    - Selects which joystick axis
                                      controls forward/back.
  j_side_axis                       - Selects which joystick axis
                                      controls left/right.
  j_up_axis                         - Selects which joystick axis
                                      controls up/down.
  j_pitch_axis                      - Selects which joystick axis
                                      controls pitch.
  j_yaw_axis                        - Selects which joystick axis
                                      controls yaw.

  s_useOpenAL                       - use the OpenAL sound backend if available
  s_alPrecache                      - cache OpenAL sounds before use
  s_alGain                          - the value of AL_GAIN for each source
  s_alSources                       - the total number of sources (memory) to
                                      allocate
  s_alDopplerFactor                 - the value passed to alDopplerFactor
  s_alDopplerSpeed                  - the value passed to alDopplerVelocity
  s_alMinDistance                   - the value of AL_REFERENCE_DISTANCE for
                                      each source
  s_alMaxDistance                   - the maximum distance before sounds start
                                      to become inaudible.
  s_alRolloff                       - the value of AL_ROLLOFF_FACTOR for each
                                      source
  s_alGraceDistance                 - after having passed MaxDistance, length
                                      until sounds are completely inaudible
  s_alDriver                        - which OpenAL library to use
  s_alDevice                        - which OpenAL device to use
  s_alAvailableDevices              - list of available OpenAL devices
  s_alInputDevice                   - which OpenAL input device to use
  s_alAvailableInputDevices         - list of available OpenAL input devices
  s_sdlBits                         - SDL bit resolution
  s_sdlSpeed                        - SDL sample rate
  s_sdlChannels                     - SDL number of channels
  s_sdlDevSamps                     - SDL DMA buffer size override
  s_sdlMixSamps                     - SDL mix buffer size override
  s_backend                         - read only, indicates the current sound
                                      backend
  s_muteWhenMinimized               - mute sound when minimized
  s_muteWhenUnfocused               - mute sound when window is unfocused
  sv_dlRate                         - bandwidth allotted to PK3 file downloads
                                      via UDP, in kbyte/s

  com_ansiColor                     - enable use of ANSI escape codes in the tty
  com_altivec                       - enable use of altivec on PowerPC systems
  com_standalone (read only)        - If set to 1, quake3 is running in
                                      standalone mode
  com_basegame                      - Use a different base than baseq3. If no
                                      original Quake3 or TeamArena pak files
                                      are found, this will enable running in
                                      standalone mode
  com_homepath                      - Specify name that is to be appended to the
                                      home path
  com_legacyprotocol                - Specify protocol version number for
                                      legacy Quake3 1.32c protocol, see
                                      "Network protocols" section below
                                      (startup only)
  com_maxfpsUnfocused               - Maximum frames per second when unfocused
  com_maxfpsMinimized               - Maximum frames per second when minimized
  com_busyWait                      - Will use a busy loop to wait for rendering
                                      next frame when set to non-zero value
  com_pipefile                      - Specify filename to create a named pipe
                                      through which other processes can control
                                      the server while it is running.
                                      Nonfunctional on Windows.
  com_gamename                      - Gamename sent to master server in
                                      getservers[Ext] query and infoResponse
                                      "gamename" infostring value. Also used
                                      for filtering local network games.
  com_protocol                      - Specify protocol version number for
                                      current ioquake3 protocol, see
                                      "Network protocols" section below
                                      (startup only)

  in_joystickNo                     - select which joystick to use
  in_availableJoysticks             - list of available Joysticks
  in_keyboardDebug                  - print keyboard debug info

  sv_dlURL                          - the base of the HTTP or FTP site that
                                      holds custom pk3 files for your server
  sv_banFile                        - Name of the file that is used for storing
                                      the server bans

  net_ip6                           - IPv6 address to bind to
  net_port6                         - port to bind to using the ipv6 address
  net_enabled                       - enable networking, bitmask. Add up
                                      number for option to enable it:
                                      enable ipv4 networking:    1
                                      enable ipv6 networking:    2
                                      prioritise ipv6 over ipv4: 4
                                      disable multicast support: 8
  net_mcast6addr                    - multicast address to use for scanning for
                                      ipv6 servers on the local network
  net_mcastiface                    - outgoing interface to use for scan

  r_allowResize                     - make window resizable
  r_ext_texture_filter_anisotropic  - anisotropic texture filtering
  r_zProj                           - distance of observer camera to projection
                                      plane in quake3 standard units
  r_greyscale                       - desaturate textures, useful for anaglyph,
                                      supports values in the range of 0 to 1
  r_stereoEnabled                   - enable stereo rendering for techniques
                                      like shutter glasses (untested)
  r_anaglyphMode                    - Enable rendering of anaglyph images
                                      red-cyan glasses:    1
                                      red-blue:            2
                                      red-green:           3
                                      green-magenta:       4
                                      To swap the colors for left and right eye
                                      just add 4 to the value for the wanted
                                      color combination. For red-blue and
                                      red-green you probably want to enable
                                      r_greyscale
  r_stereoSeparation                - Control eye separation. Resulting
                                      separation is r_zProj divided by this
                                      value in quake3 standard units.
                                      See also
                                      http://wiki.ioquake3.org/Stereo_Rendering
                                      for more information
  r_marksOnTriangleMeshes           - Support impact marks on md3 models, MOD
                                      developers should increase the mark
                                      triangle limits in cg_marks.c if they
                                      intend to use this.
  r_sdlDriver                       - read only, indicates the SDL driver
                                      backend being used
  r_noborder                        - Remove window decoration from window
                                      managers, like borders and titlebar.
  r_screenshotJpegQuality           - Controls quality of jpeg screenshots
                                      captured using screenshotJPEG
  r_aviMotionJpegQuality            - Controls quality of video capture when
                                      cl_aviMotionJpeg is enabled
  r_mode -2                         - This new video mode automatically uses the
                                      desktop resolution.
```

## New commands

```
  video [filename]        - start video capture (use with demo command)
  stopvideo               - stop video capture
  stopmusic               - stop background music
  minimize                - Minimize the game and show desktop
  togglemenu              - causes escape key event for opening/closing menu, or
                            going to a previous menu. works in binds, even in UI

  print                   - print out the contents of a cvar
  unset                   - unset a user created cvar

  banaddr <range>         - ban an ip address range from joining a game on this
                            server, valid <range> is either playernum or CIDR
                            notation address range.
  exceptaddr <range>      - exempt an ip address range from a ban.
  bandel <range>          - delete ban (either range or ban number)
  exceptdel <range>       - delete exception (either range or exception number)
  listbans                - list all currently active bans and exceptions
  rehashbans              - reload the banlist from serverbans.dat
  flushbans               - delete all bans

  net_restart             - restart network subsystem to change latched settings
  game_restart <fs_game>  - Switch to another mod

  which <filename/path>   - print out the path on disk to a loaded item

  execq <filename>        - quiet exec command, doesn't print "execing file.cfg"

  kicknum <client number> - kick a client by number, same as clientkick command
  kickall                 - kick all clients, similar to "kick all" (but kicks
                            everyone even if someone is named "all")
  kickbots                - kick all bots, similar to "kick allbots" (but kicks
                            all bots even if someone is named "allbots")

  tell <client num> <msg> - send message to a single client (new to server)

  cvar_modified [filter]  - list modified cvars, can filter results (such as "r*"
                            for renderer cvars) like cvarlist which lists all cvars

  addbot random           - the bot name "random" now selects a random bot
```


# README for Developers

## pk3dir

_ioquake3_ has a useful new feature for mappers. Paths in a game directory with
the extension ".pk3dir" are treated like pk3 files. This means you can keep
all files specific to your map in one directory tree and easily zip this
folder for distribution.

## 64bit mods

If you wish to compile external mods as shared libraries on a 64bit platform,
and the mod source is derived from the id Q3 SDK, you will need to modify the
interface code a little. Open the files ending in _syscalls.c and change
every instance of int to intptr_t in the declaration of the syscall function
pointer and the dllEntry function. Also find the vmMain function for each
module (usually in cg_main.c g_main.c etc.) and similarly replace the return
value in the prototype with intptr_t (arg0, arg1, ...stay int).

Add the following code snippet to q_shared.h:

```c
#ifdef Q3_VM
typedef int intptr_t;
#else
#include <stdint.h>
#endif
```

Note if you simply wish to run mods on a 64bit platform you do not need to
recompile anything since by default Q3 uses a virtual machine system.

## Creating mods compatible with Q3 1.32b

If you're using this package to create mods for the last official release of
Q3, it is necessary to pass the commandline option '-vq3' to your invocation
of q3asm. This is because by default q3asm outputs an updated qvm format that
is necessary to fix a bug involving the optimizing pass of the x86 vm JIT
compiler.

## Creating standalone games

Have you finished the daunting task of removing all dependencies on the Q3
game data? You probably now want to give your users the opportunity to play
the game without owning a copy of Q3, which consequently means removing cd-key
and authentication server checks. In addition to being a straightforward Q3
client, _ioquake3_ also purports to be a reliable and stable code base on which
to base your game project.

However, before you start compiling your own version of _ioquake3_, you have to
ask yourself: Have we changed or will we need to change anything of importance
in the engine?

If your answer to this question is "no", it probably makes no sense to build
your own binaries. Instead, you can just use the pre-built binaries on the
website. Just make sure the game is called with:

    +set com_basegame <yournewbase>

in any links/scripts you install for your users to start the game. The
binary must not detect any original quake3 game pak files. If this
condition is met, the game will set com_standalone to 1 and is then running
in stand alone mode.

If you want the engine to use a different directory in your homepaths than
"Quake3" then set a new name at startup by adding

    +set com_homepath <homedirname>

to the command line. You can also control which game name to use when talking
to the master server:

    +set com_gamename <gamename>

So clients requesting a server list will only receive servers that have a
matching game name.

Example line:

    +set com_basegame basefoo +set com_homepath foo
    +set com_gamename foo

If you really changed parts that would make vanilla ioquake3 incompatible with
your mod, we have included another way to conveniently build a stand-alone
binary. Edit /cmake/identity.cmake and run cmake with the option BUILD_STANDALONE=1.
Don't forget to edit the PRODUCT_NAME and subsequent #defines in qcommon/q_shared.h with
information appropriate for your project.

## Standalone game licensing

While a lot of work has been put into _ioquake3_ that you can benefit from free
of charge, it does not mean that you have no obligations to fulfill. Please be
aware that as soon as you start distributing your game with an engine based on
our sources we expect you to fully comply with the requirements as stated in
the GPL. That includes making sources and modifications you made to the
ioquake3 engine as well as the game-code used to compile the .qvm files for
the game logic freely available to everyone. Furthermore, note that the "QIIIA
Game Source License" prohibits distribution of mods that are intended to
operate on a version of Q3 not sanctioned by id software:

    "with this Agreement, ID grants to you the non-exclusive and limited right
    to distribute copies of the Software ... for operation only with the full
    version of the software game QUAKE III ARENA"

This means that if you're creating a standalone game, you cannot use said
license on any portion of the product. As the only other license this code has
been released under is the GPL, this is the only option.

This does NOT mean that you cannot market this game commercially. The GPL does
not prohibit commercial exploitation and all assets (e.g. textures, sounds,
maps) created by yourself are your property and can be sold like every other
game you find in stores.


## PNG support

ioquake3 supports the use of PNG (Portable Network Graphic) images as
textures. It should be noted that the use of such images in a map will
result in missing placeholder textures where the map is used with the id
Quake 3 client or earlier versions of ioquake3.

Recent versions of GtkRadiant and q3map2 support PNG images without
modification. However GtkRadiant is not aware that PNG textures are supported
by ioquake3. To change this behaviour open the file 'q3.game' in the 'games'
directory of the GtkRadiant base directory with an editor and change the
line:

    texturetypes="tga jpg"

to

    texturetypes="tga jpg png"

Restart GtkRadiant and PNG textures are now available.

## Building with MinGW for pre Windows XP

IPv6 support requires a header named "wspiapi.h" to abstract away from
differences in earlier versions of Windows' IPv6 stack. There is no MinGW
equivalent of this header and the Microsoft version is obviously not
redistributable, so in its absence we're forced to require Windows XP.
However if this header is acquired separately and placed in the qcommon/
directory, this restriction is lifted.


# Contributing

Please submit patches through GitHub pull requests.

The focus for ioq3 is to develop a stable base suitable for further development
and provide players with the same Quake 3 experience they've had for years.

We do have graphical improvements with the new renderer, but they are off by default.
See opengl2-readme.md for more information.

# Credits

Maintainers

  * Tim Angus <tim@ngus.net>
  * Jack "Mr. Nuclear Monster" Slater <jack@ioquake.org>

Former Maintainers

  * James Canete <use.less01@gmail.com>
  * Ludwig Nussel <ludwig.nussel@suse.de>
  * Thilo Schulz <arny@ats.s.bawue.de>
  * Tony J. White <tjw@tjw.org>
  * Zack Middleton <zturtleman@gmail.com>

Significant contributions from

  * Ryan C. Gordon <icculus@icculus.org>
  * Andreas Kohn <andreas@syndrom23.de>
  * Joerg Dietrich <Dietrich_Joerg@t-online.de>
  * Stuart Dalton <badcdev@gmail.com>
  * Vincent S. Cojot <vincent at cojot dot name>
  * optical <alex@rigbo.se>
  * Aaron Gyes <floam@aaron.gy>
  * surrealchemist


