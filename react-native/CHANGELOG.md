# FFmpegKit Extended React Native Changelog

## Version 1.1.0

- Build against FFmpeg 9.1.
- Add the FFplay chapter and file list API to `FFplaySession`: `showChapters()`, `showFiles()`, `hideList()`, `moveList()`, `chooseListItem()`, `searchList()`, `tapList()`, `isListVisible()`, and `getCurrentInput()`. A failed list command rejects with an error that includes the AVERROR code; `-ENOSYS` means the list cannot be shown: the bundle has no libass, or the session was started with `-nodisp`. On Windows, `showFiles()` lists local directories.
- The native library no longer installs or changes process signal handlers (`SIGINT`, `SIGTERM`, `SIGPIPE` and the Windows console control handler), so the app's own signal handling is no longer replaced. A write to a closed pipe made by FFmpeg now fails the session with an error instead of raising `SIGPIPE` in the app.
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

- Fix FFmpeg version in docs to 9.0.3

## Version 1.0.0

### Added
- **React Native Web / WebAssembly support:** Added browser execution of FFmpeg, FFprobe, and FFplay commands using an Emscripten/Wasm backend with shared session, callback, and configuration APIs.
- **Web video playback:** Added canvas-based `FFplayView` rendering for browser playback, with decoded video frame delivery, playback lifecycle tracking, and resource cleanup.
- **Web media streaming:** Added asynchronous FFmpeg, FFprobe, and FFplay support for HTTP(S) and HLS inputs when using compatible streaming-enabled WebAssembly bundles.
- **Web filesystem API:** Added `FFmpegKitWebFiles` with `writeFile()`, `readFile()`, `deleteFile()`, and `exists()` for temporary files in the browser's Wasm filesystem, exported through `ffmpeg-kit-extended/web-files`.
- **Web runtime configuration:** Added WebAssembly asset loading, configurable `assetBaseUrl`, browser-specific package exports, and runtime asset preparation through the `prepare-web` command.
- **Platform-specific runtime packaging:** Expanded artifact selection and packaging support for WebAssembly and Windows, including configurable bundle overrides and local runtime preparation.

### Improved
- **Session lifecycle management:** Improved asynchronous execution, cancellation, completion observation, session restoration, and native handle ownership.
- **Session queue management:** Improved cancellation of created, queued, starting, and running sessions, with more reliable cleanup and propagation of native operation errors.
- **Callback reliability:** Improved session completion, log, and statistics callback registration, event delivery, ordering, and cleanup. Added structured native log event handling with retained-history reconciliation.
- **Session history:** Improved retained-session retrieval, restored-session observation, callback handling, and cleanup of abandoned or completed sessions.
- **FFprobe integration:** Improved media-information execution, session lifecycle handling, and retrieval of structured media information.
- **FFplay playback lifecycle:** Improved playback startup, cancellation, session tracking, and playback control ownership. Global playback control now tracks unsettled executions more reliably.
- **Cross-platform FFplay rendering:** Improved native video frame delivery, surface ownership, and texture lifecycle management across Android, iOS, macOS, Windows, and Apple TV platforms.
- **Windows integration:** Improved packaged native library loading, runtime discovery, native error propagation, and example application build support.
- **Native bridge reliability:** Improved error handling and lifecycle coordination across TurboModule, C++, Java/Kotlin, Objective-C++, Windows, and Web backends.
- **Documentation and examples:** Expanded generated TypeScript API references, installation and platform guidance, WebAssembly usage documentation, and FFmpeg/FFprobe/FFplay example scenarios.

### Breaking Changes
- **Asynchronous initialization:** `FFmpegKitExtended.initialize()` now returns `Promise<void>` and must be awaited before invoking package APIs. Initialization failures can be retried.
- **Asynchronous cancellation:** Session cancellation methods, including `session.cancel()`, `FFmpegKit.cancel()`, `FFprobeKit.cancel()`, `FFplayKit.cancel()`, `FFmpegKitExtended.cancelSession()`, and `cancelAllSessions()`, now return Promises that callers should await.
- **Asynchronous configuration operations:** Mutating APIs such as log configuration, environment settings, session history configuration, debug-log management, and `clearSessions()` now return Promises.
- **Web synchronous API limitations:** On Web, synchronous video-stream detection does not support network URLs. Use asynchronous FFprobe media-information APIs for remote media.
- **Web runtime requirements:** WebAssembly execution requires compatible runtime assets and browser cross-origin isolation with `SharedArrayBuffer` support.

## Version 0.6.2

- Preserve FFmpeg, FFprobe, and FFplay session arguments as argv all the way into their embedded CLI runtimes to fix argument parsing bug exposed by quotes in commands.
- Fix `debug` build for macOS, iOS, Windows and Linux.

## Version 0.6.1

- Update documentation

## Version 0.6.0

- Upgrade FFmpeg version to v9.0.1
- Fix media-information probing for paths containing whitespace or literal quote characters by passing the input path as a native argv entry.
- Preserve pre-tokenized FFmpeg and FFplay arguments across the TurboModule boundary instead of serializing them back into command strings.
- Align command-string parsing with native compatibility semantics, including empty arguments and Windows/UNC backslash preservation.

## Version 0.5.13

- Update documentation

## Version 0.5.12

- Update documentation

## Version 0.5.11

- Initial release
