# Recipes

Use a Developer PowerShell prompt or prefix CMake and CTest commands with the checkout's tools/msvc.cmd. Work in a new directory for each example.

## Choose a dependency mode

- Local checkout. Run `./scripts/new-app.ps1 -Name Reader -Dest ../Reader -Profile Desktop -Modules tray,settings`. The client may move independently when its next build receives `-WinZeroDir`.
- SDK archive. Unpack it and run `share/WinZero/scripts/new-app.ps1 -Name Reader -Dest ../Reader -LinkMode package`. Pass `-Prefix` followed by the unpacked SDK path to the generated build.ps1.
- FetchContent. Pass `-LinkMode fetchcontent -Revision` with the full 40-character commit of a **published compatible checkout**. The first build needs Git and network access. Reuse its populated build directory with `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` when offline. This branch's development changes are local.
- Headless. Use `-Profile Headless` without Desktop modules. The program runs the fixed input and writes a JSON hash.
- Realtime. Use `-Profile Realtime` and supply the SDL3 package prefix. CMake runs DXC on the two entry points and records the model, texture, shader and output hashes. Run with `--replay 5000` for the deterministic check. The interactive example uses the arrow keys to pan and Escape to quit. The source follows the [SDL3 shader binding conventions](https://wiki.libsdl.org/SDL3/SDL_CreateGPUShader).

## Tray and hotkeys

See [Showcase](../examples/showcase/src/main.cpp). Call Add after the first frame and restore the window if registration fails. Register TaskbarCreated and call Restore when the taskbar returns. Use the low word for a version-4 event, the high word for the icon ID and the callback's wParam for coordinates. Register hotkeys once and surface conflicts. Remove icons and unregister hotkeys on exit.

## LAN and QR

Register handlers, then call Start without arguments for loopback and an OS-selected port. Use BoundPort only after success. Show the actual listener scope before generating a QR. Never include credentials in a QR by default. Stop and restart only from the owning thread when changing scope. A callback can request Stop. The owner calls Stop again to join. A handler must finish cooperatively.

The parser accepts one HTTP/1.1 GET, POST or OPTIONS request per connection. It requires the listener's IPv4 address and port in Host, with localhost accepted on loopback. Transfer-Encoding and Expect are unsupported. Header and body limits are 16 KiB and 1 MiB. The implementation uses eight workers and eight pending connections. ServeStatic reads a regular file through the checked handle and limits it to 16 MiB. SetAccess supplies an application authorization predicate and separate allowed HTTP and WebSocket origins. POST and incoming WebSocket messages require authorization. GET handlers must remain read-only. The WebSocket endpoint is /ws, version 13, with masked UTF-8 text, continuation, ping, pong and close. A long-idle connection must return the server's pong token. Binary messages and negotiated extensions are outside this subset.

## Lazy DLL

Use winzero_add_lazy_dll for an optional component. Export WinZeroPluginVersion and explicit create and release functions. Load the absolute path from a trusted directory after the first frame. Resolve returns a typed callable holding a reference to the DLL. Closing the loader rejects new lookups. Release every object through its owning module before dropping the last callable. [Test plugin](../tests/plugin.cpp) and [host](../tests/desktop.cpp) exercise this contract.

## Updates

Call CheckReleases on a worker with owner/repository, product, installed SemVer, channel and architecture. Stable uses GitHub latest. Preview scans release pages. Use a release named like `Reader-1.0.0-x64-Setup.exe` and one named digest line in SHA256SUMS or the corresponding sidecar. Notifications can link to the tag when no matching installer exists. On network failure, retain the current installation and offer retry. Automatic launch remains disabled. The user reviews and installs the file manually. A checksum detects changes to bytes. It cannot establish the expected publisher.

## Application versions

Every generated profile accepts the CMake cache entry APP_VERSION. The application version is independent of the installed SDK. Source consumers can give winzero_add_headless and winzero_add_realtime a trailing VERSION argument when the application project enables the RC language. Without that argument the original source-only call remains available. Generated version resources retain prerelease text, build metadata and the actual configuration-specific output filename. Windows numeric metadata uses the major, minor and patch fields followed by zero.
