/*
 * React Native Windows TurboModule contract for ffmpeg-kit-extended.
 *
 * This is the native implementation of the TypeScript API. Application code
 * should use FFmpegKit, FFprobeKit, FFplayKit, FFmpegKitConfig, and Session
 * wrappers rather than calling these scalar/JSON bridge methods directly.
 */

#pragma once

#include "pch.h"
#include "resource.h"

#include "codegen/NativeFFmpegKitExtendedDataTypes.g.h"
#include "codegen/NativeFFmpegKitExtendedSpec.g.h"
#include "NativeModules.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace winrt::FFmpegKitExtended {

struct LogBridgeState;

/**
 * Codegen-backed Windows native module.
 *
 * Session IDs cross the bridge as JavaScript numbers, and structured native
 * data crosses as JSON. The TypeScript layer converts those values into typed
 * sessions and releases owning native handles after terminal callback delivery.
 */
REACT_TURBO_MODULE(FFmpegKitExtended)
struct FFmpegKitExtended {
  using ModuleSpec = FFmpegKitExtendedCodegen::FFmpegKitExtendedSpec;
  using LogEvent = FFmpegKitExtendedCodegen::FFmpegKitExtendedSpec_LogEvent;
  using Completion = winrt::Microsoft::ReactNative::ReactPromise<void>;

  ~FFmpegKitExtended() noexcept;

  // The v2 event is a TurboModule EventEmitter. Its payload is the same
  // structured scalar shape used by Android Cxx and the Web Wasm bridge.
  REACT_EVENT(onLogEvent)
  std::function<void(LogEvent)> onLogEvent;

  // Native bundle lifecycle and diagnostics.
  REACT_METHOD(initialize)
  void initialize(Completion &&result) noexcept;

  // Synchronous scalar results retain a same-call diagnostic channel. Actions
  // use the invocation-bound Completion parameter below instead.
  REACT_SYNC_METHOD(consumeSynchronousError)
  std::string consumeSynchronousError() noexcept;

  REACT_SYNC_METHOD(getBuildStamp)
  std::string getBuildStamp() noexcept;

  // Session creation, execution, cancellation, and buffered results.
  REACT_SYNC_METHOD(createFFmpegSession)
  double createFFmpegSession(std::string command) noexcept;

  REACT_SYNC_METHOD(createFFmpegSessionFromArguments)
  double createFFmpegSessionFromArguments(std::vector<std::string> arguments) noexcept;

  REACT_SYNC_METHOD(createFFprobeSession)
  double createFFprobeSession(std::string command) noexcept;

  REACT_SYNC_METHOD(createFFplaySession)
  double createFFplaySession(std::string command) noexcept;

  REACT_SYNC_METHOD(createFFplaySessionFromArguments)
  double createFFplaySessionFromArguments(std::vector<std::string> arguments) noexcept;

  REACT_SYNC_METHOD(createMediaInformationSession)
  double createMediaInformationSession(std::string command) noexcept;

  REACT_SYNC_METHOD(createMediaInformationSessionFromPath)
  double createMediaInformationSessionFromPath(std::string path) noexcept;

  REACT_METHOD(executeSessionAsync)
  void executeSessionAsync(double sessionId, double timeoutMs,
                           Completion &&result) noexcept;

  REACT_METHOD(cancelSession)
  void cancelSession(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(installLogBridge)
  void installLogBridge(Completion &&result) noexcept;

  REACT_METHOD(uninstallLogBridge)
  void uninstallLogBridge(Completion &&result) noexcept;

  REACT_SYNC_METHOD(getSessionJson)
  std::string getSessionJson(double sessionId) noexcept;

  REACT_SYNC_METHOD(getSessionState)
  std::int32_t getSessionState(double sessionId) noexcept;

  REACT_SYNC_METHOD(getLogsCount)
  double getLogsCount(double sessionId) noexcept;

  REACT_METHOD(releaseSessionHandle)
  void releaseSessionHandle(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(abandonCreatedSession)
  void abandonCreatedSession(double sessionId, Completion &&result) noexcept;

  REACT_SYNC_METHOD(getSessionsJson)
  std::string getSessionsJson(std::string kind) noexcept;

  REACT_SYNC_METHOD(getLastSessionJson)
  std::string getLastSessionJson(std::string kind) noexcept;

  REACT_SYNC_METHOD(getLogsJson)
  std::string getLogsJson(double sessionId, double fromIndex) noexcept;

  REACT_SYNC_METHOD(getStatisticsJson)
  std::string getStatisticsJson(double sessionId, double fromIndex) noexcept;

  REACT_SYNC_METHOD(getMediaInformationJson)
  std::string getMediaInformationJson(double sessionId) noexcept;

  // Session-scoped playback controls; position/duration values are seconds.
  REACT_METHOD(ffplayStart)
  void ffplayStart(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplayPause)
  void ffplayPause(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplayResume)
  void ffplayResume(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplayStop)
  void ffplayStop(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplaySeek)
  void ffplaySeek(double sessionId, double seconds, Completion &&result) noexcept;

  REACT_SYNC_METHOD(ffplayGetPosition)
  double ffplayGetPosition(double sessionId) noexcept;

  REACT_METHOD(ffplaySetPosition)
  void ffplaySetPosition(double sessionId, double seconds,
                         Completion &&result) noexcept;

  REACT_SYNC_METHOD(ffplayGetDuration)
  double ffplayGetDuration(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayGetVideoWidth)
  std::int32_t ffplayGetVideoWidth(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayGetVideoHeight)
  std::int32_t ffplayGetVideoHeight(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayIsPlaying)
  bool ffplayIsPlaying(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayIsPaused)
  bool ffplayIsPaused(double sessionId) noexcept;

  REACT_METHOD(ffplaySetVolume)
  void ffplaySetVolume(double sessionId, double volume,
                       Completion &&result) noexcept;

  REACT_SYNC_METHOD(ffplayGetVolume)
  double ffplayGetVolume(double sessionId) noexcept;

  REACT_METHOD(ffplayShowChapters)
  void ffplayShowChapters(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplayShowFiles)
  void ffplayShowFiles(double sessionId, std::string directory,
                       Completion &&result) noexcept;

  REACT_METHOD(ffplayHideList)
  void ffplayHideList(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplayMoveList)
  void ffplayMoveList(double sessionId, std::int32_t delta,
                      Completion &&result) noexcept;

  REACT_METHOD(ffplayChooseListItem)
  void ffplayChooseListItem(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(ffplaySearchList)
  void ffplaySearchList(double sessionId, std::string text,
                        Completion &&result) noexcept;

  REACT_METHOD(ffplayTapList)
  void ffplayTapList(double sessionId, std::int32_t x, std::int32_t y,
                     Completion &&result) noexcept;

  REACT_SYNC_METHOD(ffplayIsListVisible)
  bool ffplayIsListVisible(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayGetCurrentInput)
  std::string ffplayGetCurrentInput(double sessionId) noexcept;

  REACT_SYNC_METHOD(ffplayHasVideoStream)
  bool ffplayHasVideoStream(std::string path) noexcept;

  // Process-wide logging, fonts, environment, signals, and audio output.
  REACT_METHOD(enableRedirection)
  void enableRedirection(Completion &&result) noexcept;

  REACT_METHOD(disableRedirection)
  void disableRedirection(Completion &&result) noexcept;

  REACT_METHOD(setLogLevel)
  void setLogLevel(std::int32_t level, Completion &&result) noexcept;

  REACT_SYNC_METHOD(getLogLevel)
  std::int32_t getLogLevel() noexcept;

  REACT_SYNC_METHOD(logLevelToString)
  std::string logLevelToString(std::int32_t level) noexcept;

  REACT_METHOD(setFontDirectory)
  void setFontDirectory(std::string path, std::string mappingJson,
                        Completion &&result) noexcept;

  REACT_METHOD(setEnvironmentVariable)
  void setEnvironmentVariable(std::string name, std::string value,
                              Completion &&result) noexcept;

  REACT_METHOD(ignoreSignal)
  void ignoreSignal(std::int32_t signal, Completion &&result) noexcept;

  REACT_METHOD(setAudioOutputDevice)
  void setAudioOutputDevice(std::string deviceName, Completion &&result) noexcept;

  REACT_SYNC_METHOD(listAudioOutputDevices)
  std::string listAudioOutputDevices() noexcept;

  // Native build, license, and registered-feature introspection.
  REACT_SYNC_METHOD(getFFmpegVersion)
  std::string getFFmpegVersion() noexcept;

  REACT_SYNC_METHOD(getFFmpegArchitecture)
  std::string getFFmpegArchitecture() noexcept;

  REACT_SYNC_METHOD(getVersion)
  std::string getVersion() noexcept;

  REACT_SYNC_METHOD(getPackageName)
  std::string getPackageName() noexcept;

  REACT_SYNC_METHOD(getExternalLibraries)
  std::string getExternalLibraries() noexcept;

  REACT_SYNC_METHOD(getBundleType)
  std::string getBundleType() noexcept;

  REACT_SYNC_METHOD(isGpl)
  bool isGpl() noexcept;

  REACT_SYNC_METHOD(isNonfree)
  bool isNonfree() noexcept;

  REACT_SYNC_METHOD(getRegisteredCodecs)
  std::string getRegisteredCodecs() noexcept;

  REACT_SYNC_METHOD(getRegisteredEncoders)
  std::string getRegisteredEncoders() noexcept;

  REACT_SYNC_METHOD(getRegisteredDecoders)
  std::string getRegisteredDecoders() noexcept;

  REACT_SYNC_METHOD(getRegisteredMuxers)
  std::string getRegisteredMuxers() noexcept;

  REACT_SYNC_METHOD(getRegisteredDemuxers)
  std::string getRegisteredDemuxers() noexcept;

  REACT_SYNC_METHOD(getRegisteredFilters)
  std::string getRegisteredFilters() noexcept;

  REACT_SYNC_METHOD(getRegisteredProtocols)
  std::string getRegisteredProtocols() noexcept;

  REACT_SYNC_METHOD(getRegisteredBitstreamFilters)
  std::string getRegisteredBitstreamFilters() noexcept;

  REACT_SYNC_METHOD(getBuildConfiguration)
  std::string getBuildConfiguration() noexcept;

  REACT_SYNC_METHOD(getBuildDate)
  std::string getBuildDate() noexcept;

  // Session history, pipes, callback diagnostics, and debug logs.
  REACT_METHOD(setSessionHistorySize)
  void setSessionHistorySize(double size, Completion &&result) noexcept;

  REACT_SYNC_METHOD(getSessionHistorySize)
  double getSessionHistorySize() noexcept;

  REACT_METHOD(clearSessions)
  void clearSessions(Completion &&result) noexcept;

  REACT_SYNC_METHOD(registerNewFFmpegPipe)
  std::string registerNewFFmpegPipe() noexcept;

  REACT_METHOD(closeFFmpegPipe)
  void closeFFmpegPipe(std::string path, Completion &&result) noexcept;

  REACT_SYNC_METHOD(messagesInTransmit)
  double messagesInTransmit(double sessionId) noexcept;

  REACT_METHOD(enableDebugLog)
  void enableDebugLog(double sessionId, Completion &&result) noexcept;

  REACT_METHOD(disableDebugLog)
  void disableDebugLog(double sessionId, Completion &&result) noexcept;

  REACT_SYNC_METHOD(isDebugLogEnabled)
  bool isDebugLogEnabled(double sessionId) noexcept;

  REACT_SYNC_METHOD(getDebugLog)
  std::string getDebugLog(double sessionId) noexcept;

  REACT_METHOD(clearDebugLog)
  void clearDebugLog(double sessionId, Completion &&result) noexcept;

 private:
  // Kept alive after unregistering because the frozen native callback may be
  // completing concurrently with the module teardown.
  std::shared_ptr<LogBridgeState> activeLogBridge_;
};

} // namespace winrt::FFmpegKitExtended
