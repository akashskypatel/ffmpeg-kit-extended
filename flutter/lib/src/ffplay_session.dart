/// FFmpegKit Flutter Extended Plugin - A wrapper library for FFmpeg
/// Copyright (C) 2026 Akash Patel
///
/// This library is free software; you can redistribute it and/or
/// modify it under the terms of the GNU Lesser General Public
/// License as published by the Free Software Foundation; either
/// version 2.1 of the License, or (at your option) any later version.
///
/// This library is distributed in the hope that it will be useful,
/// but WITHOUT ANY WARRANTY; without even the implied warranty of
/// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
/// Lesser General Public License for more details.
///
/// You should have received a copy of the GNU Lesser General Public
/// License along with this library; if not, write to the Free Software
/// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
library;

import 'dart:async';
import 'dart:developer';

import 'package:meta/meta.dart';

import '../ffmpeg_kit_extended_flutter.dart';
import 'callback_manager.dart';
import 'platform/backend.dart';
import 'platform/backend_selector.dart';

/// Message for the rejected synchronous FFplay path (AUTH-FFPLAY-SYNC).
const _synchronousFFplayRejectedMessage =
    'FFplaySession.execute() is not supported on any platform because it '
    'blocks the calling thread for the whole playback. Use '
    'FFplayKit.executeAsync() or FFplaySession.executeAsync() instead.';

/// Thrown when a native FFplay list command fails.
class FFplayListException implements Exception {
  const FFplayListException(this.operation, this.code);

  /// The native command that failed, for example `ffplay_kit_session_list_tap`.
  final String operation;

  /// The negative AVERROR code. `AVERROR(ENOSYS)` means the bundle has no
  /// libass, so the list cannot be shown; its value is platform specific.
  /// `AVERROR(EAGAIN)` means too many list commands are pending; retry later.
  final int code;

  @override
  String toString() => 'FFplayListException: $operation failed with code $code';
}

/// Session for playing media using FFplay.
///
/// Provides methods to control playback (start, pause, resume, stop, seek)
/// and query/playback properties such as position and volume.
/// Playback commands enable FFplay's auto-exit behavior on every platform.
///
/// ### Lifecycle
/// Use [FFplayKit] to create and execute sessions for global tracking.
/// Deprecated static helpers still work but bypass tracking.
/// The direct [execute] method is not supported on any platform and always
/// throws [UnsupportedError]. Use [FFplayKit.executeAsync] for long-running
/// playback from the Flutter UI isolate and for queue-managed execution.
class FFplaySession extends Session {
  FFplaySessionCompleteCallback? _completeCallback;
  FFmpegLogCallback? _logCallback;
  StreamController<List<Log>>? _logBatchStreamController;
  Stream<Log>? _logStream;

  bool _registered = false;

  int _timeout;

  StreamController<double>? _positionController;
  Timer? _positionTimer;
  Timer? _positionSyncTimer;
  bool _telemetryExecutionActive = false;
  double _syncedPos = 0.0;
  double _cachedDuration = 0.0;
  bool _locallyPlaying = false;
  final Stopwatch _positionStopwatch = Stopwatch();

  // Set by seek() so the sync timer knows the next backwards move is
  // intentional and should be accepted rather than treated as jitter.
  bool _seekPending = false;

  // High-water mark for emitted positions — prevents apparent backwards
  // motion when the sync timer reanchors _syncedPos to a value that the
  // clamp had previously hidden from the output.  Reset on seek and stream start.
  double _lastEmittedPos = 0.0;

  // Last known valid volume (0.0–1.0).  Seeded to 1.0 because FFplay's
  // default startup_volume is 100 %.  Updated on every successful native
  // read and on every setVolume call so that getVolume() returns a
  // meaningful value even before the native context is ready (or after it
  // has been torn down).
  double _cachedVolume = 1.0;

  // Adaptive emit-rate state
  static const int _emitMinMs = 16; // ~60 fps ceiling
  static const int _emitMaxMs = 100; // 10 fps floor
  static const int _emitStepMs = 16; // step size when adapting
  int _currentEmitMs = _emitMinMs;
  int _lateCount = 0;
  int _onTimeCount = 0;
  // Separate stopwatch for emit lateness measurement so it is not disturbed
  // by the sync timer resetting _positionStopwatch.
  final Stopwatch _emitStopwatch = Stopwatch();

  StreamController<(int, int)>? _videoSizeController;
  Timer? _videoSizeTimer;
  int _lastVideoWidth = 0;
  int _lastVideoHeight = 0;
  Future<void>? _executionFutureForTracking;

  // ---------------------------------------------------------------------------
  // Constructors
  // ---------------------------------------------------------------------------

  /// Creates an in-memory session for package lifecycle tests.
  @visibleForTesting
  FFplaySession.test({
    int sessionId = 1,
    FFplaySessionCompleteCallback? completeCallback,
    FFmpegLogCallback? logCallback,
  }) : _timeout = 500,
       super.noFinalizer() {
    handle = const SessionHandle(Object());
    this.sessionId = sessionId;
    command = 'test';
    _completeCallback = completeCallback;
    _logCallback = logCallback;
  }

  /// Restores an [FFplaySession] from existing native [handle].
  /// Used internally when wrapping handles from session-history API.
  /// No callbacks registered; call [setCompleteCallback] if needed.
  FFplaySession.fromHandle(Object handle, String command) : _timeout = 500 {
    FFmpegKitExtended.requireInitialized();
    final ownedHandle = handle is SessionHandle
        ? handle
        : SessionHandle(handle);
    this.command = command;
    try {
      adoptOwnedHandle(
        ownedHandle,
        readSessionId: ffmpegKitBackend.getSessionId,
        restoredSession: true,
      );
    } catch (e, st) {
      log(
        'FFplaySession: error adopting a history session handle',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Creates a new [FFplaySession] for [command].
  /// **Prefer [FFplayKit.createSession]** for proper global tracking.
  /// - [completeCallback]: Invoked once when playback ends.
  /// - [_timeout]: Connection timeout in milliseconds (default 500).
  FFplaySession(
    String command, {
    FFplaySessionCompleteCallback? completeCallback,
    this._timeout = 500,
  }) {
    FFmpegKitExtended.requireInitialized();
    try {
      final effectiveCommand = _addAutoExit(command);
      final ownedHandle = ffmpegKitBackend.createFFplaySession(
        effectiveCommand,
      );
      this.command = effectiveCommand;
      adoptOwnedHandle(
        ownedHandle,
        readSessionId: ffmpegKitBackend.getSessionId,
      );
    } catch (e, st) {
      log(
        'FFplaySession: error creating FFplay session',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    _completeCallback = completeCallback;
    FFmpegKitExtended.registerCreatedSession(this);

    if (completeCallback != null) {
      _ensureRegisteredForSinkDemand();
    }
  }

  /// Creates a new [FFplaySession] from pre-tokenized [arguments].
  ///
  /// Arguments are passed to the native layer verbatim, so paths and values
  /// containing whitespace or literal quotes require no caller-side escaping.
  FFplaySession.fromArguments(
    List<String> arguments, {
    FFplaySessionCompleteCallback? completeCallback,
    this._timeout = 500,
  }) {
    FFmpegKitExtended.requireInitialized();
    if (arguments.isEmpty) {
      throw ArgumentError.value(arguments, 'arguments', 'must not be empty');
    }

    final effectiveArguments = _addAutoExitArgument(arguments);
    final displayCommand = FFmpegKitExtended.argumentsToString(
      effectiveArguments,
    );
    final ownedHandle = ffmpegKitBackend.createFFplaySessionFromArguments(
      effectiveArguments,
    );
    command = displayCommand;
    adoptOwnedHandle(ownedHandle, readSessionId: ffmpegKitBackend.getSessionId);

    _completeCallback = completeCallback;
    FFmpegKitExtended.registerCreatedSession(this);
    if (completeCallback != null) {
      _ensureRegisteredForSinkDemand();
    }
  }

  static String _addAutoExit(String command) {
    if (RegExp(r'(^|\s)-autoexit(?=\s|$)').hasMatch(command)) {
      return command;
    }
    return '-autoexit $command';
  }

  static List<String> _addAutoExitArgument(List<String> arguments) {
    if (arguments.contains('-autoexit')) return arguments;
    return <String>['-autoexit', ...arguments];
  }

  // ---------------------------------------------------------------------------
  // Static helpers (deprecated wrappers for API compatibility)
  // ---------------------------------------------------------------------------

  /// @deprecated Use [FFplayKit.createSession] for proper global tracking.
  @Deprecated(
    'Use FFplayKit.createSession for proper global session management',
  )
  static FFplaySession create(
    String command, {
    FFplaySessionCompleteCallback? completeCallback,
    int timeout = 500,
  }) => FFplaySession(
    command,
    timeout: timeout,
    completeCallback: completeCallback,
  );

  /// Internal factory used by [FFplayKit] — not part of the public API.
  static FFplaySession createGlobal(
    String command, {
    FFplaySessionCompleteCallback? completeCallback,
    int timeout = 500,
  }) => FFplaySession(
    command,
    timeout: timeout,
    completeCallback: completeCallback,
  );

  /// Creates an FFplay session from pre-tokenized arguments.
  static FFplaySession createFromArguments(
    List<String> arguments, {
    FFplaySessionCompleteCallback? completeCallback,
    int timeout = 500,
  }) => FFplaySession.fromArguments(
    arguments,
    timeout: timeout,
    completeCallback: completeCallback,
  );

  /// Internal argv factory used by [FFplayKit] for global tracking.
  static FFplaySession createGlobalFromArguments(
    List<String> arguments, {
    FFplaySessionCompleteCallback? completeCallback,
    int timeout = 500,
  }) => FFplaySession.fromArguments(
    arguments,
    timeout: timeout,
    completeCallback: completeCallback,
  );

  // ---------------------------------------------------------------------------
  // Callback accessors / mutators
  // ---------------------------------------------------------------------------

  /// The callback invoked once when playback ends.
  FFplaySessionCompleteCallback? get completeCallback => _completeCallback;

  /// The callback invoked for each log line produced by FFplay.
  FFmpegLogCallback? get logCallback => _logCallback;

  /// A batched stream of buffered logs drained from the native session.
  Stream<List<Log>> get logBatchStream {
    final controller = _logBatchStreamController ??=
        StreamController<List<Log>>.broadcast(
          onListen: () {
            _ensureRegisteredForSinkDemand();
            _syncLogBridgeLease();
            dispatchPendingLogs();
          },
          onCancel: () {
            _syncLogBridgeLease();
            _unregisterIfIdle();
          },
        );
    return controller.stream;
  }

  /// A per-log view over [logBatchStream].
  Stream<Log> get logStream =>
      _logStream ??= logBatchStream.expand((batch) => batch);

  /// Sets or replaces the completion callback.
  void setCompleteCallback(FFplaySessionCompleteCallback? completeCallback) {
    final previous = _completeCallback;
    final hadBridgeLease = hasBridgeLease(CallbackBridgeKind.ffplayCompletion);
    _completeCallback = completeCallback;
    if (completeCallback == null) {
      _syncCompletionBridgeLease();
      _unregisterIfIdle();
    } else {
      try {
        _ensureRegisteredForSinkDemand();
        _syncCompletionBridgeLease();
      } catch (_) {
        _completeCallback = previous;
        if (!hadBridgeLease) {
          releaseBridgeLease(CallbackBridgeKind.ffplayCompletion);
        }
        _unregisterIfIdle();
        rethrow;
      }
    }
  }

  /// Sets or replaces the log callback.
  void setLogCallback(FFmpegLogCallback? logCallback) {
    final previous = _logCallback;
    final hadBridgeLease = hasBridgeLease(CallbackBridgeKind.log);
    _logCallback = logCallback;
    if (logCallback == null) {
      _syncLogBridgeLease();
      _unregisterIfIdle();
    } else {
      try {
        _ensureRegisteredForSinkDemand();
        _syncLogBridgeLease();
      } catch (_) {
        _logCallback = previous;
        if (!hadBridgeLease) {
          releaseBridgeLease(CallbackBridgeKind.log);
        }
        _unregisterIfIdle();
        rethrow;
      }
    }
  }

  /// Clears completion callback and unregisters session from
  /// [CallbackManager] if no other callbacks remain.
  void removeCompleteCallback() {
    _completeCallback = null;
    _syncCompletionBridgeLease();
    _unregisterIfIdle();
  }

  /// Clears the log callback.
  void removeLogCallback() {
    _logCallback = null;
    _syncLogBridgeLease();
    _unregisterIfIdle();
  }

  // ---------------------------------------------------------------------------
  // Playback configuration
  // ---------------------------------------------------------------------------

  /// The connection timeout in milliseconds.
  int get timeout => _timeout;

  /// Sets the connection [timeout] in milliseconds.
  void setTimeout(int timeout) => _timeout = timeout;

  // ---------------------------------------------------------------------------
  // Playback controls
  // ---------------------------------------------------------------------------

  /// Starts playback.
  void start() {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.startFFplaySession(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_start',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Pauses playback.
  void pause() {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.pauseFFplaySession(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_pause',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    try {
      final pausePos = ffmpegKitBackend.getFFplayPosition(handle);
      _syncedPos = pausePos.isNaN ? _lastEmittedPos : pausePos;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_position',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    _positionStopwatch.reset();
    _locallyPlaying = false;
  }

  /// Resumes paused playback.
  void resume() {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.resumeFFplaySession(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_resume',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    try {
      final resumePos = ffmpegKitBackend.getFFplayPosition(handle);
      _syncedPos = resumePos.isNaN ? _lastEmittedPos : resumePos;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_position',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    _positionStopwatch.reset();
    _locallyPlaying = true;
  }

  /// Stops playback.
  void stop() {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.stopFFplaySession(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_stop',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Closes the session and releases native resources.
  void close() {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.closeFFplaySession(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_close',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Cancels the session and stops playback after cancellation is recorded.
  ///
  /// [Session.cancel] records intent before it performs fallible state or
  /// native work. The playback-specific stop is only relevant after the queue
  /// has handed the session to its executor; a stop failure never erases the
  /// cancellation request or replaces an earlier cancellation failure.
  @override
  void cancel() {
    Object? primaryError;
    StackTrace? primaryStackTrace;

    try {
      super.cancel();
    } catch (error, stackTrace) {
      primaryError = error;
      primaryStackTrace = stackTrace;
    }

    if (hasExecutionStarted) {
      try {
        stop();
      } catch (error, stackTrace) {
        if (primaryError == null) {
          primaryError = error;
          primaryStackTrace = stackTrace;
        } else {
          log(
            'FFplaySession.cancel: stop failed after cancellation error',
            error: error,
            stackTrace: stackTrace,
          );
        }
      }
    }

    if (primaryError != null) {
      Error.throwWithStackTrace(primaryError, primaryStackTrace!);
    }
  }

  /// Seeks to [seconds] from the start of the media.
  void seek(double seconds) {
    if (seconds.isNaN || seconds.isInfinite) return;
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.seekFFplaySession(handle, seconds);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_seek',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
    // Optimistically update local position so interpolation restarts from the
    // seek target immediately, before the next native sync fires.
    _syncedPos = seconds.clamp(
      0.0,
      _cachedDuration > 0 ? _cachedDuration : seconds,
    );
    _lastEmittedPos = _syncedPos;
    _positionStopwatch.reset();
    // Allow the next sync tick to accept a lower native value if the seek
    // target is earlier than the current position.
    _seekPending = true;
  }

  // ---------------------------------------------------------------------------
  // Execution
  // ---------------------------------------------------------------------------

  /// Synchronous execution is rejected on every platform.
  ///
  /// Playback blocks the calling thread until it ends. On Web that is the
  /// browser main thread, so frames, audio, network callbacks and controls
  /// cannot run. On native platforms the Dart isolate is blocked, so pause,
  /// stop, seek, callbacks and streams cannot reach Dart.
  ///
  /// This method throws [UnsupportedError] before any backend call and changes
  /// no session state. The session stays created, unregistered and
  /// unsubmitted, so it can still be started with [executeAsync]. The
  /// rejection does not use the synchronous cleanup path because that path
  /// calls `FFplaySurface.endPlayback`, which would stop frame copying for a
  /// Web playback that is already running.
  @Deprecated(
    'Synchronous FFplay execution is not supported on any platform. '
    'Use FFplayKit.executeAsync or FFplaySession.executeAsync instead.',
  )
  FFplaySession execute() {
    throw UnsupportedError(_synchronousFFplayRejectedMessage);
  }

  /// @deprecated Use [FFplayKit.execute] for proper global session management.
  /// Synchronous execution is rejected, so this helper always throws
  /// [UnsupportedError].
  @Deprecated('Use FFplayKit.execute for proper global session management')
  static FFplaySession executeCommand(
    String command, {
    FFplaySessionCompleteCallback? completeCallback,
    int timeout = 500,
  }) => FFplaySession.create(
    command,
    timeout: timeout,
    completeCallback: completeCallback,
  ).execute();

  /// @deprecated Use [FFplayKit.executeAsync] for proper global session management.
  @Deprecated('Use FFplayKit.executeAsync for proper global session management')
  static Future<FFplaySession> executeCommandAsync(
    String command, {
    FFplaySessionCompleteCallback? completeCallback,
    FFmpegLogCallback? logCallback,
    int timeout = 500,
  }) => FFplaySession.create(
    command,
    timeout: timeout,
    completeCallback: completeCallback,
  ).executeAsync(logCallback: logCallback);

  /// Executes this session asynchronously and completes after playback ends.
  ///
  /// [FFplayKit.executeAsync] uses the startup handoff internally so callers
  /// that need the global playback session can continue without waiting for
  /// terminal playback completion.
  Future<FFplaySession> executeAsync({
    int? timeout,
    FFplaySessionCompleteCallback? completeCallback,
    FFmpegLogCallback? logCallback,
  }) async {
    claimExecutionSubmission();
    if (timeout != null) _timeout = timeout;
    if (completeCallback != null) _completeCallback = completeCallback;
    if (logCallback != null) _logCallback = logCallback;

    final startup = Completer<void>();
    final execution = SessionQueueManager().executeSession(
      this,
      () => _runAsync(startup),
    );
    _executionFutureForTracking = execution;
    _startupFutureForTracking = startup.future;
    unawaited(_observeQueuedExecution(execution, startup));
    await startup.future;
    await execution;
    return this;
  }

  Future<void>? _startupFutureForTracking;

  /// The startup future used by [FFplayKit] to return after native handoff.
  Future<void>? get startupFutureForTracking => _startupFutureForTracking;

  /// The queue-owned completion future used by [FFplayKit] to retain global
  /// ownership after the startup handoff returned from [executeAsync].
  Future<void>? get executionFutureForTracking => _executionFutureForTracking;

  // ---------------------------------------------------------------------------
  // Playback properties
  // ---------------------------------------------------------------------------

  /// Returns the total duration of the media in seconds.
  double getMediaDuration() {
    FFmpegKitExtended.requireInitialized();
    try {
      final d = ffmpegKitBackend.getFFplayDuration(handle);
      return d;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_duration',
        error: e,
        stackTrace: st,
      );
      return 0.0;
    }
  }

  /// Returns the current playback position in seconds.
  double getPosition() {
    FFmpegKitExtended.requireInitialized();
    try {
      final p = ffmpegKitBackend.getFFplayPosition(handle);
      return p;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_position',
        error: e,
        stackTrace: st,
      );
      return 0.0;
    }
  }

  /// Seeks to [seconds] from the start of the media.
  void setPosition(double seconds) {
    FFmpegKitExtended.requireInitialized();
    try {
      ffmpegKitBackend.setFFplayPosition(handle, seconds);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_set_position',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Returns current playback volume in range [0.0, 1.0].
  /// Falls back to the last known value (default 1.0) when the native
  /// context is not yet ready or has already been torn down.
  double getVolume() {
    FFmpegKitExtended.requireInitialized();
    // ffplay_get_volume already normalizes to 0.0–1.0 by dividing by
    // SDL_MIX_MAXVOLUME internally — do NOT divide again here.
    // Native returns -1.0 as a sentinel when the context is not yet ready
    // (or has been torn down); any value >= 0 is a real reading, including 0.0
    // for a legitimately muted session.
    try {
      final v = ffmpegKitBackend.getFFplayVolume(handle);
      if (v >= 0) _cachedVolume = v;
      return _cachedVolume;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_volume',
        error: e,
        stackTrace: st,
      );
      return _cachedVolume;
    }
  }

  /// Sets playback [volume] in range [0.0, 1.0].
  /// Values outside range are clamped to prevent SDL audio distortion.
  void setVolume(double volume) {
    FFmpegKitExtended.requireInitialized();
    final clamped = volume.clamp(0.0, 1.0);
    _cachedVolume = clamped;
    // The FF_PLAY_VOLUME_EVENT handler in ffplay_lib.c interprets the value
    // as a 0.0–1.0 fraction (multiplies by 100 to get a percentage).
    // Do NOT pre-scale to SDL_MIX_MAXVOLUME (0–128) here.
    try {
      ffmpegKitBackend.setFFplayVolume(handle, clamped);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_set_volume',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  /// Shows the chapters of the media in the list, with the chapter that is
  /// playing selected. Does nothing when the media has no chapters.
  ///
  /// Throws [FFplayListException] when the native command fails. An
  /// `AVERROR(ENOSYS)` code means this bundle has no libass.
  void showChapters() => _listCommand(
    'ffplay_kit_session_list_show_chapters',
    () => ffmpegKitBackend.showFFplayListChapters(handle),
  );

  /// Shows the files of [directory], or of the media directory when omitted.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void showFiles([String? directory]) => _listCommand(
    'ffplay_kit_session_list_show_files',
    () => ffmpegKitBackend.showFFplayListFiles(handle, directory),
  );

  /// Hides the list.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void hideList() => _listCommand(
    'ffplay_kit_session_list_hide',
    () => ffmpegKitBackend.hideFFplayList(handle),
  );

  /// Moves the list selection by [delta] rows; negative values move upwards.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void moveList(int delta) => _listCommand(
    'ffplay_kit_session_list_move',
    () => ffmpegKitBackend.moveFFplayList(handle, delta),
  );

  /// Chooses the selected row: seeks to a chapter, plays a file or lists a
  /// directory.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void chooseListItem() => _listCommand(
    'ffplay_kit_session_list_choose',
    () => ffmpegKitBackend.chooseFFplayListItem(handle),
  );

  /// Appends [text] to the list search. The list must be shown and pinned.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void searchList(String text) => _listCommand(
    'ffplay_kit_session_list_search',
    () => ffmpegKitBackend.searchFFplayList(handle, text),
  );

  /// Handles a tap at ([x], [y]), in pixels of the rendered video frame. A tap
  /// on a row chooses it.
  ///
  /// Throws [FFplayListException] when the native command fails.
  void tapList(int x, int y) => _listCommand(
    'ffplay_kit_session_list_tap',
    () => ffmpegKitBackend.tapFFplayList(handle, x, y),
  );

  /// Whether the list is currently visible.
  bool isListVisible() {
    FFmpegKitExtended.requireInitialized();
    return ffmpegKitBackend.isFFplayListVisible(handle);
  }

  /// The name of the input being played, or `null` when the session has not
  /// started. The name changes when the list replaces the input.
  String? getCurrentInput() {
    FFmpegKitExtended.requireInitialized();
    return ffmpegKitBackend.getFFplayCurrentInput(handle);
  }

  void _listCommand(String operation, int Function() command) {
    FFmpegKitExtended.requireInitialized();
    final result = command();
    if (result < 0) throw FFplayListException(operation, result);
  }

  /// Returns `true` if the media is currently playing.
  bool isPlaying() {
    FFmpegKitExtended.requireInitialized();
    try {
      final playing = ffmpegKitBackend.isFFplayPlaying(handle);
      return playing;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_is_playing',
        error: e,
        stackTrace: st,
      );
      return false;
    }
  }

  /// Returns the current video width in pixels, or 0 if not yet known.
  int getVideoWidth() {
    FFmpegKitExtended.requireInitialized();
    try {
      return ffmpegKitBackend.getFFplayVideoWidth(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_video_width',
        error: e,
        stackTrace: st,
      );
      return 0;
    }
  }

  /// Returns the current video height in pixels, or 0 if not yet known.
  int getVideoHeight() {
    FFmpegKitExtended.requireInitialized();
    try {
      return ffmpegKitBackend.getFFplayVideoHeight(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_get_video_height',
        error: e,
        stackTrace: st,
      );
      return 0;
    }
  }

  /// Returns `true` if the media is currently paused.
  bool isPaused() {
    FFmpegKitExtended.requireInitialized();
    try {
      final paused = ffmpegKitBackend.isFFplayPaused(handle);
      return paused;
    } catch (e, st) {
      log(
        'FFplaySession: error in native function ffplay_kit_session_is_paused',
        error: e,
        stackTrace: st,
      );
      return false;
    }
  }

  // ---------------------------------------------------------------------------
  // Session type identity
  // ---------------------------------------------------------------------------

  /// Returns true if this is an FFmpeg session.
  @override
  bool isFFmpegSession() => false;

  /// Returns true if this is an FFplay session.
  @override
  bool isFFplaySession() => true;

  /// Returns true if this is an FFprobe session.
  @override
  bool isFFprobeSession() => false;

  /// Returns true if this is a media information session.
  @override
  bool isMediaInformationSession() => false;

  // ---------------------------------------------------------------------------
  // Position stream
  // ---------------------------------------------------------------------------

  /// Stream of playback positions in seconds, polled every 200 ms by default.
  /// Timers run only while this stream has a listener and playback is active;
  /// the stream closes automatically when playback ends.
  Stream<double> get positionStream {
    final controller = _positionController;
    if (controller == null || controller.isClosed) {
      _positionController = _createPositionController();
    }
    return _positionController!.stream;
  }

  /// Stream of `(width, height)` video dimension records, polled every 500 ms.
  /// Emits new value only when dimensions change (e.g., when first frame
  /// is decoded and video size becomes known). Closes when playback ends.
  /// Subscriptions may be attached before or after startup; each new listener
  /// receives the current dimensions on the next listener-owned poll.
  Stream<(int, int)> get videoSizeStream {
    final controller = _videoSizeController;
    if (controller == null || controller.isClosed) {
      _videoSizeController = _createVideoSizeController();
    }
    return _videoSizeController!.stream;
  }

  StreamController<double> _createPositionController() =>
      StreamController<double>.broadcast(
        onListen: () {
          if (_telemetryExecutionActive) _startPositionStream();
        },
        onCancel: () {
          if (!(_positionController?.hasListener ?? false)) {
            _stopPositionTimers();
          }
        },
      );

  StreamController<(int, int)> _createVideoSizeController() =>
      StreamController<(int, int)>.broadcast(
        onListen: () {
          if (_telemetryExecutionActive) _startVideoSizeStream();
        },
        onCancel: () {
          if (!(_videoSizeController?.hasListener ?? false)) {
            _stopVideoSizeTimer();
          }
        },
      );

  // ---------------------------------------------------------------------------
  // Private implementation
  // ---------------------------------------------------------------------------

  /// Core async execution body, called by [executeAsync] through the queue.
  Future<void> _runAsync(Completer<void> startup) async {
    try {
      validateExecutionHandoff();
    } catch (error, stackTrace) {
      if (!startup.isCompleted) startup.completeError(error, stackTrace);
      rethrow;
    }
    _ensureRegistered();
    final sessionCompleter = Completer<void>();
    trackExecution(sessionCompleter);
    final userCompleteCallback = _completeCallback;

    var completionHandled = false;
    void handleExecutionError(Object error, StackTrace stackTrace) {
      if (completionHandled) return;
      completionHandled = true;
      clearExecutionErrorHandler();
      _completeCallback = userCompleteCallback;
      completeExecutionWithError(
        completer: sessionCompleter,
        error: error,
        stackTrace: stackTrace,
        cleanup: () {
          try {
            _closeLogStreams();
          } finally {
            try {
              _unregister();
            } finally {
              releaseAllBridgeLeases();
              FFplaySurface.endPlayback();
              _telemetryExecutionActive = false;
              _stopPositionStream();
              _stopVideoSizeStream();
            }
          }
        },
      );
    }

    registerExecutionErrorHandler(handleExecutionError);
    _completeCallback = (FFplaySession s) {
      if (completionHandled) return;
      completionHandled = true;
      clearExecutionErrorHandler();

      try {
        if (_hasLogDemand) dispatchPendingLogs();
      } catch (e, st) {
        log(
          'FFplaySession: error flushing logs for session $sessionId',
          error: e,
          stackTrace: st,
        );
      } finally {
        _completeCallback = userCompleteCallback;
        _telemetryExecutionActive = false;
        try {
          _closeLogStreams();
        } finally {
          try {
            _unregister();
          } finally {
            releaseAllBridgeLeases();
            FFplaySurface.endPlayback();
            _stopPositionStream();
            _stopVideoSizeStream();
            commitTerminalHistory();
            CallbackManager().invokeSafely(
              'FFplay completion callback',
              sessionId,
              () => userCompleteCallback?.call(s),
            );
            // Complete last — callback failures are reported separately and
            // never prevent the execution future from settling.
            if (!sessionCompleter.isCompleted) sessionCompleter.complete();
          }
        }
      }
    };

    try {
      _acquireExecutionBridgeLeases();
      executeAsynchronously();
      notifyPlaybackStarted();
      // Start polling only after the native session is executing so timers
      // never fire against a not-yet-started session during queue delays.
      _telemetryExecutionActive = true;
      _startPositionStream();
      _startVideoSizeStream();
      if (!startup.isCompleted) startup.complete();
    } catch (e, st) {
      log(
        'FFplaySession: error starting async session ffplay_kit_session_execute_async $sessionId',
        error: e,
        stackTrace: st,
      );
      clearExecutionErrorHandler();
      _completeCallback = userCompleteCallback;
      _telemetryExecutionActive = false;
      _closeLogStreams();
      try {
        _unregister();
      } finally {
        releaseAllBridgeLeases();
      }
      _stopPositionStream();
      _stopVideoSizeStream();
      FFplaySurface.endPlayback();
      if (!startup.isCompleted) startup.completeError(e, st);
      if (!sessionCompleter.isCompleted) sessionCompleter.complete();
      rethrow;
    }

    await sessionCompleter.future;
  }

  Future<void> _observeQueuedExecution(
    Future<void> execution,
    Completer<void> startup,
  ) async {
    try {
      await execution;
    } catch (error, stackTrace) {
      if (!startup.isCompleted) {
        startup.completeError(error, stackTrace);
      }
    }
  }

  /// Ensures session is registered with the callback manager.
  void _ensureRegistered() {
    if (isDisposed) return;
    if (_registered) return;
    CallbackManager().registerFFplaySession(this);
    _registered = true;
  }

  void _ensureRegisteredForSinkDemand() {
    if (isDisposed || _registered) return;
    ensureRoutingForSinkDemand(_ensureRegistered);
  }

  @override
  void onLogsDispatched(List<Log> batch) {
    if (batch.isEmpty) {
      return;
    }

    final controller = _logBatchStreamController;
    if (controller != null && !controller.isClosed && controller.hasListener) {
      controller.add(batch);
    }

    for (final logObj in batch) {
      CallbackManager().invokeSafely(
        'FFplay global log callback',
        sessionId,
        () => CallbackManager().globalLogCallback?.call(logObj),
      );
      CallbackManager().invokeSafely(
        'FFplay session log callback',
        sessionId,
        () => _logCallback?.call(logObj),
      );
    }
  }

  /// Configures the native FFplay completion callback for sync execution.
  @protected
  void configureSynchronousNativeCallbacks() {
    // Synchronous completion is dispatched by the blocking return path and
    // does not need a process-global native completion callback.
  }

  /// Rejected synchronous playback hook, kept with its protected signature.
  ///
  /// [execute] does not call this method; it throws [UnsupportedError] itself.
  /// This override point therefore cannot re-enable blocking playback.
  @protected
  void executeSynchronously() {
    throw UnsupportedError(_synchronousFFplayRejectedMessage);
  }

  /// Submits the non-blocking native playback handoff.
  ///
  /// Kept as a protected seam so lifecycle tests can exercise the public
  /// direct-session path without starting a real decoder.
  @protected
  void executeAsynchronously() {
    ffmpegKitBackend.executeFFplaySessionAsync(handle, _timeout);
  }

  /// Commits the rendering identity after the native playback handoff has
  /// succeeded. The Web surface uses this to accept a reused native frame
  /// generation on every public FFplay execution path.
  @protected
  void notifyPlaybackStarted() {
    FFplaySurface.beginPlayback(
      isReady: () => ffmpegKitBackend.getFFplayVolume(handle) >= 0,
    );
  }

  @protected
  void enableNativeLogCallback() {
    try {
      ffmpegKitBackend.enableFFmpegLogCallback();
    } catch (e, st) {
      log(
        'FFplaySession: error enabling ffmpeg log callback for session $sessionId',
        error: e,
        stackTrace: st,
      );
      rethrow;
    }
  }

  bool get _hasLocalLogDemand =>
      _logCallback != null || (_logBatchStreamController?.hasListener ?? false);

  bool get _hasLogDemand =>
      _hasLocalLogDemand || CallbackManager().globalLogCallback != null;

  void _acquireOptionalBridgeLeases() {
    if (_hasLocalLogDemand) {
      acquireBridgeLease(
        CallbackBridgeKind.log,
        install: ffmpegKitBackend.configureLogCallback,
        uninstall: ffmpegKitBackend.disableLogCallback,
      );
    }
  }

  void _acquireExecutionBridgeLeases() {
    _acquireOptionalBridgeLeases();
    acquireBridgeLease(
      CallbackBridgeKind.ffplayCompletion,
      install: ffmpegKitBackend.configureFFplaySessionCompleteCallback,
      uninstall: ffmpegKitBackend.disableFFplaySessionCompleteCallback,
    );
  }

  void _syncCompletionBridgeLease() {
    final needsLease =
        _completeCallback != null &&
        ((hasExecutionStarted && !hasExecutionSettled) ||
            isRestoredObserverRunning);
    if (needsLease) {
      acquireBridgeLease(
        CallbackBridgeKind.ffplayCompletion,
        install: ffmpegKitBackend.configureFFplaySessionCompleteCallback,
        uninstall: ffmpegKitBackend.disableFFplaySessionCompleteCallback,
      );
    } else if (_completeCallback == null ||
        (isRestoredSession && hasTerminalCompletionBeenObserved)) {
      releaseBridgeLease(CallbackBridgeKind.ffplayCompletion);
    }
  }

  void _syncLogBridgeLease() {
    final needsLease =
        _hasLocalLogDemand &&
        ((hasExecutionStarted && !hasExecutionSettled) ||
            isRestoredObserverRunning);
    if (needsLease) {
      _acquireOptionalBridgeLeases();
    } else if (!_hasLocalLogDemand ||
        (isRestoredSession && hasTerminalCompletionBeenObserved)) {
      releaseBridgeLease(CallbackBridgeKind.log);
    }
  }

  void _closeLogStreams() {
    final controller = _logBatchStreamController;
    if (controller != null && !controller.isClosed) {
      controller.close();
    }
  }

  @override
  void onDispose() {
    _completeCallback = null;
    _logCallback = null;
    _telemetryExecutionActive = false;
    _stopPositionStream();
    _stopVideoSizeStream();
    _closeLogStreams();
    _unregister();
  }

  @override
  @protected
  void onRestoredCompletionSettled() {
    removeCompleteCallback();
    releaseBridgeLease(CallbackBridgeKind.ffplayCompletion);
    releaseBridgeLease(CallbackBridgeKind.log);
  }

  @override
  void onCancelledBeforeStart() {
    _telemetryExecutionActive = false;
    _stopPositionStream();
    _stopVideoSizeStream();
    _closeLogStreams();
    _unregister();
  }

  /// Unregisters session from the callback manager.
  void _unregister() {
    if (!_registered) return;
    _registered = false;
    CallbackManager().unregisterFFplaySession(sessionId);
  }

  void _unregisterIfIdle() {
    if (_completeCallback == null &&
        _logCallback == null &&
        !(_logBatchStreamController?.hasListener ?? false) &&
        !hasPendingExecutionRouting) {
      _unregister();
    }
  }

  /// Starts the position stream.
  ///
  /// Emits interpolated position at an adaptive rate (starting at ~60 fps,
  /// backing off toward 10 fps if the event loop is saturated) by advancing a
  /// local [Stopwatch] since the last native sync.  A separate
  /// [Timer.periodic] calls the native layer every [syncMs] milliseconds
  /// (default 200 ms) to correct for drift from buffering stalls or seeks.
  ///
  /// The emit timer is a recursive [Timer] (not [Timer.periodic]) so its
  /// interval can be adjusted without cancelling and recreating from outside.
  /// Lateness is measured by comparing the wall-clock gap between consecutive
  /// fires against the scheduled interval.  Three consecutive late fires step
  /// the interval up by [_emitStepMs]; five consecutive on-time fires step it
  /// back down, with hysteresis to prevent thrashing.
  void _startPositionStream({int syncMs = 200}) {
    final controller = _positionController;
    if (!_telemetryExecutionActive ||
        controller == null ||
        controller.isClosed ||
        !controller.hasListener) {
      return;
    }
    _positionTimer?.cancel();
    _positionSyncTimer?.cancel();

    // Initial ground truth.  Guard NaN in case the native context isn't ready
    // yet (e.g., called before the first frame is decoded).  A NaN here would
    // poison _lastEmittedPos and cause ArgumentError inside .clamp() later.
    try {
      _syncedPos = ffmpegKitBackend.getFFplayPosition(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error getting position ffplay_kit_session_get_position $sessionId',
        error: e,
        stackTrace: st,
      );
      _syncedPos = 0.0;
    }
    if (_syncedPos.isNaN) _syncedPos = 0.0;
    try {
      _cachedDuration = ffmpegKitBackend.getFFplayDuration(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error getting duration ffplay_kit_session_get_duration $sessionId',
        error: e,
        stackTrace: st,
      );
      _cachedDuration = 0;
    }
    try {
      _locallyPlaying = ffmpegKitBackend.isFFplayPlaying(handle);
    } catch (e, st) {
      log(
        'FFplaySession: error checking playing state ffplay_kit_session_is_playing $sessionId',
        error: e,
        stackTrace: st,
      );
      _locallyPlaying = false;
    }
    _lastEmittedPos = _syncedPos;
    _positionStopwatch
      ..reset()
      ..start();
    _emitStopwatch
      ..reset()
      ..start();
    _currentEmitMs = _emitMinMs;
    _lateCount = 0;
    _onTimeCount = 0;

    // Periodic native sync — corrects drift at low, fixed overhead.
    _positionSyncTimer = Timer.periodic(Duration(milliseconds: syncMs), (_) {
      if (!_telemetryExecutionActive || !controller.hasListener) {
        _stopPositionTimers();
        return;
      }
      final prevPos = _syncedPos;
      final prevPlaying = _locallyPlaying;
      double newPos;
      bool newPlaying;
      try {
        newPos = ffmpegKitBackend.getFFplayPosition(handle);
        newPlaying = ffmpegKitBackend.isFFplayPlaying(handle);
      } catch (e, st) {
        log(
          'FFplaySession: error getting position or playing state ffplay_kit_session_get_position/ffplay_kit_session_is_playing $sessionId',
          error: e,
          stackTrace: st,
        );
        return;
      }

      // Duration is unavailable until the file is opened by the native layer.
      // Keep retrying until we get a valid value so the Dart clamp activates.
      if (_cachedDuration <= 0.0 || _cachedDuration.isNaN) {
        try {
          _cachedDuration = ffmpegKitBackend.getFFplayDuration(handle);
        } catch (e, st) {
          log(
            'FFplaySession: error getting duration ffplay_kit_session_get_duration $sessionId',
            error: e,
            stackTrace: st,
          );
          _cachedDuration = 0.0;
        }
      }

      // During seek the native clock is undefined; FFplay reports nan.
      // Skip the entire update to avoid poisoning _syncedPos.
      if (newPos.isNaN) return;

      _locallyPlaying = newPlaying;

      if (prevPlaying && !newPlaying) {
        // Playback just ended. The native context may already have reset to 0;
        // freeze at duration so the UI lands on the final frame, not the start.
        _syncedPos = _cachedDuration > 0.0 ? _cachedDuration : prevPos;
      } else if (_seekPending || newPos >= _syncedPos) {
        // Normal forward progress, or a user seek allows backwards movement.
        _syncedPos = newPos;
        _seekPending = false;
      } else {
        // Native position went backwards without a seek — clock jitter near
        // EOF or a buffer stall. Ignore and keep the last good position.
      }

      _positionStopwatch.reset();
    });

    // Adaptive recursive emit timer.
    void scheduleEmit() {
      if (!_telemetryExecutionActive ||
          controller.isClosed ||
          !controller.hasListener) {
        _stopPositionTimers();
        return;
      }
      _emitStopwatch.reset();
      _positionTimer = Timer(Duration(milliseconds: _currentEmitMs), () {
        if (!_telemetryExecutionActive ||
            controller.isClosed ||
            !controller.hasListener) {
          _stopPositionTimers();
          return;
        }

        // Measure lateness against _emitStopwatch, which is independent of
        // the sync timer and only reset at the start of each emit tick.
        final actualMs = _emitStopwatch.elapsedMilliseconds;
        final thresholdMs = (_currentEmitMs * 1.5).round();

        if (actualMs > thresholdMs) {
          _lateCount++;
          _onTimeCount = 0;
          if (_lateCount >= 3) {
            // Event loop is struggling — step down emit rate.
            _currentEmitMs = (_currentEmitMs + _emitStepMs).clamp(
              _emitMinMs,
              _emitMaxMs,
            );
            _lateCount = 0;
          }
        } else {
          _onTimeCount++;
          _lateCount = 0;
          if (_onTimeCount >= 5 && _currentEmitMs > _emitMinMs) {
            // Event loop recovered — step back up, with hysteresis.
            _currentEmitMs = (_currentEmitMs - _emitStepMs).clamp(
              _emitMinMs,
              _emitMaxMs,
            );
            _onTimeCount = 0;
          }
        }

        // Interpolate position locally between native syncs.
        final rawPos =
            _syncedPos +
            (_locallyPlaying
                ? _positionStopwatch.elapsed.inMicroseconds / 1e6
                : 0.0);
        // Skip emit if rawPos is NaN (defensive guard — sync timer normally
        // catches nan from the native layer, but guard here as a safety net).
        if (rawPos.isNaN) {
          scheduleEmit();
          return;
        }
        final clamped = _cachedDuration > 0.0 && rawPos > _cachedDuration;
        // Apply high-water mark: never emit a value lower than what was
        // previously emitted.  This prevents apparent backwards jitter when
        // the sync timer reanchors _syncedPos to a native value that the
        // duration clamp had already masked from the output.
        final pos = (clamped ? _cachedDuration : rawPos).clamp(
          _lastEmittedPos,
          double.infinity,
        );
        _lastEmittedPos = pos;

        controller.add(pos);

        scheduleEmit();
      });
    }

    scheduleEmit();
  }

  /// Cancels position timers while keeping the controller reusable.
  void _stopPositionTimers() {
    _positionTimer?.cancel();
    _positionTimer = null;
    _positionSyncTimer?.cancel();
    _positionSyncTimer = null;
    _positionStopwatch.stop();
    _emitStopwatch.stop();
  }

  /// Cancels position timers and closes [positionStream] at terminal cleanup.
  void _stopPositionStream() {
    _stopPositionTimers();
    final controller = _positionController;
    if (controller != null && !controller.isClosed) controller.close();
  }

  /// Starts polling [getVideoWidth]/[getVideoHeight] every 500 ms and pushes
  /// `(width, height)` onto [videoSizeStream] whenever dimensions change.
  void _startVideoSizeStream({int intervalMs = 500}) {
    final controller = _videoSizeController;
    if (!_telemetryExecutionActive ||
        controller == null ||
        controller.isClosed ||
        !controller.hasListener) {
      return;
    }
    _videoSizeTimer?.cancel();
    _lastVideoWidth = 0;
    _lastVideoHeight = 0;

    void pollVideoSize() {
      if (!_telemetryExecutionActive ||
          controller.isClosed ||
          !controller.hasListener) {
        _stopVideoSizeTimer();
        return;
      }
      int w;
      int h;
      try {
        w = ffmpegKitBackend.getFFplayVideoWidth(handle);
        h = ffmpegKitBackend.getFFplayVideoHeight(handle);
      } catch (e, st) {
        log(
          'FFplaySession: error getting video width or height ffplay_kit_session_get_video_width/ffplay_kit_session_get_video_height $sessionId',
          error: e,
          stackTrace: st,
        );
        return;
      }
      if ((w != _lastVideoWidth || h != _lastVideoHeight) && w > 0 && h > 0) {
        _lastVideoWidth = w;
        _lastVideoHeight = h;
        controller.add((w, h));
      }
    }

    // Poll once on each listener-owned start so a late subscriber receives the
    // current dimensions even when they were already emitted to an earlier
    // subscriber.
    pollVideoSize();
    if (!_telemetryExecutionActive ||
        controller.isClosed ||
        !controller.hasListener) {
      return;
    }
    _videoSizeTimer = Timer.periodic(
      Duration(milliseconds: intervalMs),
      (_) => pollVideoSize(),
    );
  }

  /// Cancels video-size polling while keeping the controller reusable.
  void _stopVideoSizeTimer() {
    _videoSizeTimer?.cancel();
    _videoSizeTimer = null;
  }

  /// Cancels video-size polling and closes [videoSizeStream] at terminal
  /// cleanup.
  void _stopVideoSizeStream() {
    _stopVideoSizeTimer();
    final controller = _videoSizeController;
    if (controller != null && !controller.isClosed) controller.close();
  }
}
