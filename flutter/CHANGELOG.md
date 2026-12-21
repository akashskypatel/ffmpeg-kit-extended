# FFmpegKit Extended Flutter Plugin CHANGELOG

## Version 1.1.0

- Build against FFmpeg 9.1.
- Add the FFplay chapter and file list API to `FFplaySession`: `showChapters()`, `showFiles()`, `hideList()`, `moveList()`, `chooseListItem()`, `searchList()`, `tapList()`, `isListVisible()`, and `getCurrentInput()`. A failed list command throws `FFplayListException`; `AVERROR(ENOSYS)` means the list cannot be shown: the bundle has no libass, or the session was started with `-nodisp`. On Windows, `showFiles()` lists local directories.
- The native library no longer installs or changes process signal handlers (`SIGINT`, `SIGTERM`, `SIGPIPE` and the Windows console control handler), so the app's own signal handling is no longer replaced. A write to a closed pipe made by FFmpeg now fails the session with an error instead of raising `SIGPIPE` in the app. `FFmpegKitConfig.ignoreSignal()` has no effect.
- The native library no longer reads an overwrite prompt from the app's stdin and no longer resets the `SIGINT` handler for it.
- An internal assertion failure in FFmpeg tool code now fails the session instead of aborting or crashing the app, including on worker threads.
- `FFplaySession.stop()` called right after `executeAsync()`, before playback starts, now stops the session instead of being ignored.
- Asynchronous sessions no longer occasionally deliver their completion callback about 5 s late.
- FFplay applies `-af` audio filters, and a stop request is no longer lost while the list replaces the input.
- Linux video, hardware and full bundles no longer select the Rockchip MPP encoders (`h264_rkmpp`, `hevc_rkmpp`) by default, which made H.264 and HEVC encoding fail on x86_64.
- FFmpeg no longer reports success when an output file exists and neither `-y` nor `-n` is passed. The command now fails with `AVERROR(EEXIST)`.
- ffprobe omits `level` when the value is unknown (it previously reported `-99`). Side data now includes `components` arrays.
- `-thread_queue_size` is now an output-only option.

## Version 1.0.3

- Fix Windows Native ABI pthread_join always returning ESRCH

## Version 1.0.2

- Add material_ui dependency, remove deprecated flutter/material.dart imports

## Version 1.0.1

- Fix #48 - WebAssembly being built by build hook when no web directory in app
- Fix #47 - Add backoff delay to rename operations to prevent FileSystemException on Windows due to Windows Defender or anti-virus holding lock on file

## Version 1.0.0

### Added
- **Flutter Web / WebAssembly support:** Added a browser backend for executing FFmpeg, FFprobe, and FFplay commands using the Emscripten/Wasm runtime, with session management, callbacks, logging, and playback controls.
- **Web filesystem API:** Added `FFmpegKitWebFiles` with `writeFile()`, `readFile()`, `deleteFile()`, and `exists()` for managing temporary binary files in the browser's WebAssembly filesystem.
- **Web video playback:** Added canvas-based FFplay video rendering, including decoded RGBA frame delivery, playback lifecycle handling, and frame resource management.
- **Web media streaming:** Added asynchronous Web execution support for direct HTTP(S) and HLS inputs when using compatible WebAssembly runtime bundles.
- **Platform-specific bundle configuration:** Expanded build-hook support for selecting native and WebAssembly bundles, including platform-specific local or remote artifact overrides.

### Improved
- **Session lifecycle management:** Improved execution, cancellation, completion, disposal, and native handle ownership across FFmpeg, FFprobe, and FFplay sessions.
- **Session queue management:** Improved cancellation of queued, starting, and running sessions, including cancellation propagation and error handling.
- **Callback reliability:** Improved session completion, log, and statistics callback registration, delivery ordering, cleanup, and resource ownership.
- **Session history:** Improved retained-session lookup, reconciliation, history cleanup, and native handle management.
- **FFplay playback lifecycle:** Improved asynchronous startup, playback controls, session tracking, cancellation, and completion handling.
- **Cross-platform FFplay rendering:** Improved native video frame delivery and texture lifecycle management across Android, iOS, macOS, Linux, and Windows.
- **FFplayView:** Improved fullscreen transitions, cleanup, aspect-ratio handling, and video sizing.
- **Native artifact handling:** Improved bundle extraction, caching, architecture validation, and Apple framework preparation.
- **Documentation and examples:** Expanded API references, platform installation instructions, WebAssembly integration guidance, and FFmpeg/FFprobe/FFplay usage examples.

### Breaking Changes
- **Minimum SDK requirements:** Requires Dart `>=3.12.0` and Flutter `>=3.47.0`.
- **Synchronous FFplay execution:** `FFplaySession.execute()` is no longer supported and throws `UnsupportedError`. Use `FFplaySession.executeAsync()` or `FFplayKit.executeAsync()` instead.
- **Web execution constraints:** Synchronous FFmpeg and FFprobe operations cannot open network inputs on Web. Use asynchronous execution for remote media.
- **Web runtime requirements:** WebAssembly execution requires compatible runtime assets and browser cross-origin isolation with `SharedArrayBuffer` support.

## Version 0.6.2

- Preserve FFmpeg, FFprobe, and FFplay session arguments as argv all the way into their embedded CLI runtimes to fix argument parsing bug exposed by quotes in commands.
- Fix `debug` build for macOS, iOS, Windows and Linux.

## Version 0.6.0

- Upgrade FFmpeg version to v9.0.1
- Fix media-information sessions for paths containing whitespace or literal
  quote characters by passing file/URI values as native argv entries.
- Add `MediaInformationSession.fromArguments` and `createWithArguments` for
  quote-safe custom ffprobe arguments.
- Add `FFplaySession.fromArguments` / `createFromArguments` and an FFplayKit
  argv factory; FFmpeg and FFplay argv sessions now remain tokenized natively.

## Version 0.5.13

- Update documentation

## Version 0.5.12

- Fix android SHA verification

## Version 0.5.11

- Fix iOS static analysis issue during publishing
- Add additional supported libraries:
  - libOpenColorIO (video bundle)
  - libsvtjpegxs (video bundle)
- Fix build hook extraction and download cleanup logic

## Version 0.5.10

- Remove non-ascii chars from c source, bump dependencies, fix android and windows example app builds,

## Version 0.5.9

- Updated FFmpeg to v8.1.2
  - Fixes critical FFmpeg vulnerability CVE-2026-8461

## Version 0.5.8

- **Android** Fix Android dummy library to force C++ linking to 16kb page size instead of 4kb.

## Version 0.5.7

- **iOS**: Fix iOS-Simulator vs device build hook slice selection.

## Version 0.5.6

- **Android**: Fix Android app-bundle build from scratch. FFplayKitAndroid is integrated into native code and no longer needs to be added as a separate dependency via classes.jar staging.

## Version 0.5.5

- Cleanup unnecessary imports

## Version 0.5.4

- Export chapter and stream information
- Add build hook guard when not building code assets
- Update binary version to 0.10.3 to fix statistics callback issues

## Version 0.5.3

- Updates minimum supported SDK version to Flutter 3.44/Dart 3.12.
- Migrates Android Gradle configuration for built-in Kotlin (AGP 9+) with an AGP 8 fallback.
- Removes Java 17 toolchain requirement that blocked builds with only Java 21 installed.

## Version 0.5.2

- Fix Apple Swift Package Manager configuration

## Version 0.5.1

- Update `hooks` package to latest version: 2.0.0

## Version 0.5.0

- **Breaking changes:**
  - FFmpeg, FFprobe, and FFplay log delivery now drains through a Dart-managed session buffer instead of the previous per-line callback dispatch path. Code that implicitly relied on one callback invocation per native log notification should migrate to `logBatchStream` / `logStream` or tolerate batched delivery timing.
  - `FFprobeKit.executeAsync`, `FFprobeKit.createSession`, `FFplayKit.executeAsync`, and `FFplayKit.createSession` now accept `onLog`, and those callbacks follow the same buffered drain semantics as direct session listeners. Existing consumers may observe different callback grouping and timing under heavy log output.
  - Added `timeElapsed`, `dupFrames`, `dropFrames`, and `transcodingProgress` fields to `Statistics` class for enhanced statistics information

- Updated statistics callback signatures to include elapsed time parameter
- Added `ffmpeg_kit_statistics_get_time_elapsed` native binding
- Enhanced test callbacks to support new timeElapsed parameter
- Refactored FFmpeg log delivery to a Dart-managed stream over the existing native session log buffer instead of relying on per-line callback dispatch.
- Added `logBatchStream` and `logStream` to `FFmpegSession`, `FFprobeSession`, and `FFplaySession` for buffered and per-line log consumption.
- Extended `FFprobeSession` and `FFplaySession` with session-level log callbacks and wired `FFprobeKit` / `FFplayKit` convenience APIs to accept `onLog`.
- Unified log draining across FFmpeg, FFprobe, FFplay, and MediaInformation sessions through the shared Dart callback manager while preserving the existing native buffering model.
- Reduced example-app UI stalls during remote recording scenarios by batching log rendering and file writes, throttling stats-driven repainting, and avoiding high-volume debug log mirroring into the visible console.
- Fix Windows and Android stability issues.

## Version 0.4.6

- Fix binary version

## Version 0.4.5

- Fix build hook to correctly download remote files from URL.

## Version 0.4.4

- Fix build hook to skip SHA verification when override path is provided.

## Version 0.4.3

- Added release file SHA verification for added security
- Updated installation instructions to clarify bundle config changes and re-build requirements

## Version 0.4.2

- Change default package to base-lgpl-small if no configuration is provided

## Version 0.4.1

- Added Swift Package Manager support for iOS and macOS

## Version 0.4.0

- Added iOS and macOS support
- Updated FFplay playback to use OpenGL for Linux, and direct frame rendering instead of SDL passthrough.

## Version 0.3.4

- Updated README with demo link

## Version 0.3.0

- **Feature**: Complete video playback support with unified cross-platform surface API
  - New `FFplaySurface` class providing platform-agnostic video output
  - Android support via `FFplayAndroidSurface` with native Surface binding
  - Desktop support via `FFplayDesktopTexture` for Linux/Windows frame delivery
  - Real-time video dimension tracking via `videoSizeStream`
  - Enhanced position tracking with `positionStream` for playback progress
- **Feature**: Native C++ plugins for desktop video rendering
  - Linux plugin with pixel buffer texture support and frame callback handling
  - Windows plugin with double-buffered texture delivery and runtime symbol resolution
  - Thread-safe frame delivery from FFplay decoder to Flutter render thread
- **Feature**: FFmpegKit packages introspection API
  - Runtime detection of available FFmpeg packages and capabilities
  - Bundle type, version, and build configuration access
  - License detection (GPL, non-free enabled status)
  - Complete component registration queries:
    - Registered codecs, encoders, and decoders
    - Registered muxers, demuxers, and protocols
    - Registered filters and bitstream filters
- **Feature**: Enhanced audio control and test content generation
  - Volume control functionality for media playback
  - Improved test video generation with audio track support
- **Enhancement**: Extended FFmpeg bindings for video functionality
  - Video dimension accessors: `ffplay_kit_session_get_video_width/height`
  - Android surface binding: `ffplay_kit_set_android_surface_ptr`
  - Desktop frame callbacks: `ffplay_kit_register/unregister_frame_callback`
  - Build stamp verification: `ffmpeg_kit_get_build_stamp`
- **Enhancement**: Android platform integration
  - AAR extraction improvements with classes.jar handling for library modules
  - Native method channel for surface lifecycle management
  - ANativeWindow pointer management for SDL2 video output
- **Enhancement**: Example application with video playback UI
  - Real-time video display with proper aspect ratio handling
  - Playback controls with position slider and state indicators
  - Audio-only content handling with graceful UI fallback
- **Enhancement**: Adaptive position streaming and performance optimization
  - Hysteresis-based emit rate adjustment (60fps ceiling, 10fps floor)
  - Optimistic position updates on seek operations
  - Local stopwatch interpolation for smooth position tracking
  - Event loop performance improvements
- **Improvement**: Enhanced library loading with symbol verification
  - Runtime probing of critical FFmpeg symbols at initialization
  - Detailed logging for DLL/SO loading and symbol resolution
  - Graceful degradation for missing or outdated native libraries
- **Fix**: Critical thread safety and memory management improvements
  - Windows desktop texture double-buffering for stable pixel data delivery
  - Android native window pointer storage and proper cleanup on plugin detachment
  - Texture release validation to prevent invalid texture ID operations
  - Frame callback race condition prevention during texture cleanup
  - Stream controller lifecycle management to prevent closure conflicts
- **Fix**: Robust numerical handling for media playback
  - NaN and infinite value guards in FFplaySession seek operations
  - Position and duration validation to prevent mathematical errors
  - Statistics time conversion fixes (removed incorrect 1000x multiplication)
- **Fix**: Platform-specific build and runtime issues
  - Linux build API usage corrections
  - Windows runtime symbol resolution improvements
  - Frame callback guard fixes to prevent blocking initial video frames
- **Documentation**: Comprehensive video playback guides
  - Complete video playback documentation with platform-specific implementations
  - Detailed video surface API reference with usage examples
  - Enhanced quick-start guide with video player integration
  - Platform support matrix and real-time streaming examples

## Version 0.2.1

- Misc fixes to session handeling on error.

## Version 0.2.0

- Feature: Added Android support.
- Fix: Fixed lgpl package resolution.
- Feature: Automatic version detection from GitHub API for Flutter configure script with fallback to pubspec version
- Feature: New `ffmpeg_kit_initialize()` binding for proper library initialization
- Feature: Enhanced FFI bindings generation for improved native integration
- Feature: Comprehensive MediaInformationSession implementation
- Feature: Documentation comments to native callback typedefs
- Improvement: Refactor core session classes (FFmpegSession, FFplaySession, FFprobeSession, MediaInformationSession) for better async handling and state management
- Improvement: Simplify FFplayKit callback wrapper and session management
- Improvement: Improve callback management and error handling across all session types
- Improvement: Update build configuration with CMake external native build support for Android
- Improvement: Update example application with enhanced functionality
- Fix: Memory safety issues - fix unsafe handle releases in callbacks that could cause use-after-free bugs
- Fix: Replace manual handle release calls with NativeFinalizer-based cleanup
- Fix: Improve build configuration and library bundling across platforms (Android, Linux, Windows)
- Fix: Add WSL path handling in URI detection for cross-platform development
- Fix: Remove redundant await in executeAsync

## Version 0.1.2

- Feature: Add `flutter_lints` and improve static analysis configuration
- Feature: Add `logging` package for enhanced configuration script output
- Improvement: Refactor `configure.dart` to use `dart:developer.log` and `logging` package
- Improvement: Deprecate `streaming` bundle type in favor of `video` (streaming is now included in all bundles)
- Documentation: Update `installation.md` with modern installation steps and options
- Testing: Suppress verbose print statements in integration tests during non-debug modes
- Chore: Add LGPL license headers to configuration scripts

- Refactor: Improve configuration script logging syntax
- Fix: Disable unsupported mobile and macOS platforms in pubspec.yaml

## Version 0.1.0

- Feature release based on native FFmpeg v8.0 API
- Implemented windows support
- Updated linux support
- Complete refactoring of the codebase to ffi instead of native implementation

## Version 0.0.0

- Repository created
