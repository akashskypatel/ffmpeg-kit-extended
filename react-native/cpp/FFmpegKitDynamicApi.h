#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ffmpegkit::bridge {

using LogCallback = void (*)(std::int64_t sessionId,
                             std::int64_t sequence,
                             std::int32_t level,
                             char *ownedMessage,
                             void *userData);

/** Test-only symbol seam; production callers should not install a resolver. */
using DynamicSymbolResolverForTesting = void *(*)(const char *name);

namespace testing {
void setDynamicSymbolResolver(DynamicSymbolResolverForTesting resolver);
void resetDynamicSymbolResolver();
bool isRetainedSessionReleasing(std::int64_t sessionId);
bool isSessionClearInProgress();
} // namespace testing

void initialize();
std::string getBuildStamp();

double createFFmpegSession(const std::string &command);
double createFFmpegSessionFromArguments(const std::vector<std::string> &arguments);
double createFFprobeSession(const std::string &command);
double createFFplaySession(const std::string &command);
double createFFplaySessionFromArguments(const std::vector<std::string> &arguments);
double createMediaInformationSession(const std::string &command);
double createMediaInformationSessionFromPath(const std::string &path);
void executeSessionAsync(double sessionId, double timeoutMs);
void cancelSession(double sessionId);

/** Installs the frozen structured callback at the native module boundary. */
void enableLogCallback(LogCallback callback, void *userData);
/** Frees one owned callback message exactly once. */
void releaseOwnedLogMessage(char *message);

std::string getSessionJson(double sessionId);
std::int32_t getSessionState(double sessionId);
double getLogsCount(double sessionId);
void releaseSessionHandle(double sessionId);
void abandonCreatedSession(double sessionId);
std::string getSessionsJson(const std::string &kind);
std::string getLastSessionJson(const std::string &kind);
std::string getLogsJson(double sessionId, double fromIndex);
std::string getStatisticsJson(double sessionId, double fromIndex);
std::string getMediaInformationJson(double sessionId);

void ffplayStart(double sessionId);
void ffplayPause(double sessionId);
void ffplayResume(double sessionId);
void ffplayStop(double sessionId);
void ffplaySeek(double sessionId, double seconds);
double ffplayGetPosition(double sessionId);
void ffplaySetPosition(double sessionId, double seconds);
double ffplayGetDuration(double sessionId);
std::int32_t ffplayGetVideoWidth(double sessionId);
std::int32_t ffplayGetVideoHeight(double sessionId);
bool ffplayIsPlaying(double sessionId);
bool ffplayIsPaused(double sessionId);
void ffplaySetVolume(double sessionId, double volume);
double ffplayGetVolume(double sessionId);
void ffplayShowChapters(double sessionId);
void ffplayShowFiles(double sessionId, const std::string &directory);
void ffplayHideList(double sessionId);
void ffplayMoveList(double sessionId, std::int32_t delta);
void ffplayChooseListItem(double sessionId);
void ffplaySearchList(double sessionId, const std::string &text);
void ffplayTapList(double sessionId, std::int32_t x, std::int32_t y);
bool ffplayIsListVisible(double sessionId);
std::string ffplayGetCurrentInput(double sessionId);
bool ffplayHasVideoStream(const std::string &path);

void enableRedirection();
void disableRedirection();
void setLogLevel(std::int32_t level);
std::int32_t getLogLevel();
std::string logLevelToString(std::int32_t level);
void setFontDirectory(const std::string &path, const std::string &mappingJson);
void setEnvironmentVariable(const std::string &name, const std::string &value);
void ignoreSignal(std::int32_t signal);
void setAudioOutputDevice(const std::string &deviceName);
std::string listAudioOutputDevices();

std::string getFFmpegVersion();
std::string getFFmpegArchitecture();
std::string getVersion();
std::string getPackageName();
std::string getExternalLibraries();
std::string getBundleType();
bool isGpl();
bool isNonfree();
std::string getRegisteredCodecs();
std::string getRegisteredEncoders();
std::string getRegisteredDecoders();
std::string getRegisteredMuxers();
std::string getRegisteredDemuxers();
std::string getRegisteredFilters();
std::string getRegisteredProtocols();
std::string getRegisteredBitstreamFilters();
std::string getBuildConfiguration();
std::string getBuildDate();

void setSessionHistorySize(double size);
double getSessionHistorySize();
void clearSessions();
std::string registerNewFFmpegPipe();
void closeFFmpegPipe(const std::string &path);
double messagesInTransmit(double sessionId);

void enableDebugLog(double sessionId);
void disableDebugLog(double sessionId);
bool isDebugLogEnabled(double sessionId);
std::string getDebugLog(double sessionId);
void clearDebugLog(double sessionId);

} // namespace ffmpegkit::bridge
