#include "FFmpegKitDynamicApi.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <condition_variable>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ffmpegkit::bridge {
namespace {

using Handle = void *;

using HandleReleaseFn = void (*)(Handle);
using FreeMemoryFn = void (*)(void *);

struct RuntimeLifetimeApi {
  HandleReleaseFn releaseHandle = nullptr;
  FreeMemoryFn freeMemory = nullptr;
};

RuntimeLifetimeApi runtimeLifetimeApi;
DynamicSymbolResolverForTesting dynamicSymbolResolverForTesting = nullptr;

std::once_flag initFlag;
#if defined(_WIN32)
HMODULE libraryHandle = nullptr;
#else
void *libraryHandle = nullptr;
#endif

// C API session handles are owning handles. Releasing a handle for a running
// session requests cancellation, so React Native must retain the handle created
// for each session until execution has actually completed. A retained entry is
// the per-session lifetime authority, while a registry operation lease covers
// every native call and history projection that must not overlap clear.
//
// The semantic state machine is:
//   Retained  -> Releasing -> Released (removed from retainedSessionHandles).
// A Retained entry admits leases and counts each active native borrow. Release
// first changes the entry to Releasing, then waits for those leases to drain;
// new leases are rejected while that state is visible. Clear is a registry-wide
// barrier: it stops new acquisition/release transactions, waits for all leases
// and release transactions, calls the native clear entrypoint, and only then
// discards the retained map and history projection. No registry mutex is held
// while a lease-protected operation is running in native code. The clear flag
// blocks new top-level admission only; already-admitted work drains naturally.
// Nested helpers reuse the same shared operation token and never re-enter the
// clear gate, so clear waits for the final token holder instead of suspending
// an admitted transaction.
std::mutex sessionHandlesMutex;
std::condition_variable sessionHandlesCondition;

struct RetainedSessionEntry {
  std::int64_t id;
  Handle handle;
  bool releasing = false;
  std::size_t activeBorrows = 0;
};

std::unordered_map<std::int64_t, std::shared_ptr<RetainedSessionEntry>>
    retainedSessionHandles;
std::size_t activeSessionOperations = 0;
std::size_t activeRetainedBorrows = 0;
std::size_t activeRetainedReleases = 0;
bool clearSessionsInProgress = false;

struct HistoryRecord {
  std::int64_t sessionId;
  std::string type;
  std::uint64_t creationOrder;
  bool visible = true;
  bool terminal = false;
};

constexpr std::int32_t kCreatedSessionState = 0;
constexpr std::int32_t kCompletedSessionState = 2;
constexpr std::int32_t kFailedSessionState = 3;

std::mutex historyMutex;
std::unordered_map<std::int64_t, HistoryRecord> historyRecords;
std::uint64_t nextHistoryOrder = 0;

void ensureLibraryLoaded() {
  if (libraryHandle != nullptr) {
    return;
  }

#if defined(__APPLE__)
  // iOS/macOS normally links the framework into the process. RTLD_DEFAULT is
  // sufficient for dlsym; these fallbacks also support a dynamically embedded
  // framework on macOS.
  libraryHandle =
      dlopen("@rpath/ffmpegkit.framework/ffmpegkit", RTLD_NOW | RTLD_LOCAL);
  if (libraryHandle == nullptr) {
    libraryHandle =
        dlopen("ffmpegkit.framework/ffmpegkit", RTLD_NOW | RTLD_LOCAL);
  }
  if (libraryHandle == nullptr) {
    libraryHandle = dlopen(
        "@rpath/ffmpegkit.framework/Versions/A/ffmpegkit",
        RTLD_NOW | RTLD_LOCAL);
  }
  if (libraryHandle == nullptr) {
    libraryHandle = dlopen(
        "ffmpegkit.framework/Versions/A/ffmpegkit", RTLD_NOW | RTLD_LOCAL);
  }
  if (libraryHandle == nullptr) {
    libraryHandle = dlopen("libffmpegkit.dylib", RTLD_NOW | RTLD_LOCAL);
  }
#elif defined(__ANDROID__)
  libraryHandle = dlopen("libffmpegkit.so", RTLD_NOW | RTLD_LOCAL);
#elif defined(_WIN32)
  libraryHandle = GetModuleHandleA("libffmpegkit.dll");
  if (libraryHandle == nullptr) {
    libraryHandle = GetModuleHandleA("ffmpegkit.dll");
  }
  if (libraryHandle == nullptr) {
    libraryHandle = LoadLibraryA("libffmpegkit.dll");
  }
  if (libraryHandle == nullptr) {
    libraryHandle = LoadLibraryA("ffmpegkit.dll");
  }
#else
  libraryHandle = dlopen("libffmpegkit.so", RTLD_NOW | RTLD_LOCAL);
#endif
}

#if defined(_WIN32)
using RawSymbol = FARPROC;
#else
using RawSymbol = void *;
#endif

RawSymbol resolveRaw(const char *name) {
  if (dynamicSymbolResolverForTesting != nullptr) {
    const auto symbol = dynamicSymbolResolverForTesting(name);
    if (symbol == nullptr) {
      throw std::runtime_error(std::string("test dynamic symbol not found: ") + name);
    }
    return reinterpret_cast<RawSymbol>(symbol);
  }
  ensureLibraryLoaded();
#if defined(_WIN32)
  if (libraryHandle == nullptr) {
    throw std::runtime_error(
        "libffmpegkit.dll could not be loaded. Ensure the FFmpegKit Extended "
        "Windows runtime DLLs are next to the application executable.");
  }

  auto symbol = GetProcAddress(libraryHandle, name);
  if (symbol == nullptr) {
    throw std::runtime_error(std::string("libffmpegkit symbol not found: ") + name +
                             " (GetLastError=" +
                             std::to_string(static_cast<unsigned long>(GetLastError())) +
                             ")");
  }
  return symbol;
#else
  void *symbol = nullptr;
#if defined(__APPLE__)
  symbol = dlsym(RTLD_DEFAULT, name);
#endif
  if (symbol == nullptr && libraryHandle != nullptr) {
    symbol = dlsym(libraryHandle, name);
  }
  if (symbol == nullptr) {
    const char *error = dlerror();
    throw std::runtime_error(std::string("libffmpegkit symbol not found: ") +
                             name + (error ? std::string(" (") + error + ")" : ""));
  }
  return symbol;
#endif
}

template <typename Fn> Fn resolve(const char *name) {
  return reinterpret_cast<Fn>(resolveRaw(name));
}

void ensureInitialized() {
  std::call_once(initFlag, [] {
    using InitializeFn = void (*)();
    // Resolve and validate every mandatory ownership function before the
    // native runtime can create a handle. Publish the cache only after the
    // initialization transaction succeeds so call_once remains retryable.
    const RuntimeLifetimeApi lifetimeApi{
        resolve<HandleReleaseFn>("ffmpeg_kit_handle_release"),
        resolve<FreeMemoryFn>("ffmpeg_kit_free"),
    };
    resolve<InitializeFn>("ffmpeg_kit_initialize")();
    runtimeLifetimeApi = lifetimeApi;
  });
}

void release(Handle handle) noexcept {
  if (handle == nullptr) return;
  if (runtimeLifetimeApi.releaseHandle != nullptr) {
    runtimeLifetimeApi.releaseHandle(handle);
  }
}

void freeNative(void *ptr) noexcept {
  if (ptr == nullptr) return;
  if (runtimeLifetimeApi.freeMemory != nullptr) {
    runtimeLifetimeApi.freeMemory(ptr);
  }
}

std::string takeString(char *value) {
  if (value == nullptr) return {};
  std::string result(value);
  freeNative(value);
  return result;
}

std::string jsonEscape(const std::string &value) {
  std::ostringstream out;
  for (unsigned char c : value) {
    switch (c) {
      case '"': out << "\\\""; break;
      case '\\': out << "\\\\"; break;
      case '\b': out << "\\b"; break;
      case '\f': out << "\\f"; break;
      case '\n': out << "\\n"; break;
      case '\r': out << "\\r"; break;
      case '\t': out << "\\t"; break;
      default:
        if (c < 0x20) {
          out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(c) << std::dec;
        } else {
          out << static_cast<char>(c);
        }
    }
  }
  return out.str();
}

std::string quote(const std::string &value) {
  return "\"" + jsonEscape(value) + "\"";
}

std::int64_t toId(double sessionId) {
  return static_cast<std::int64_t>(sessionId);
}

Handle getSession(std::int64_t id) {
  using Fn = Handle (*)(std::int64_t);
  return resolve<Fn>("ffmpeg_kit_get_session")(id);
}

void releaseSessionOperation() noexcept {
  std::lock_guard<std::mutex> lock(sessionHandlesMutex);
  if (activeSessionOperations > 0) --activeSessionOperations;
  sessionHandlesCondition.notify_all();
}

struct SessionOperationToken {
  ~SessionOperationToken() noexcept { releaseSessionOperation(); }
};

class SessionOperationLease {
 public:
  SessionOperationLease() = default;
  SessionOperationLease(const SessionOperationLease &) = default;
  SessionOperationLease &operator=(const SessionOperationLease &) = default;
  SessionOperationLease(SessionOperationLease &&) noexcept = default;
  SessionOperationLease &operator=(SessionOperationLease &&) noexcept = default;
  ~SessionOperationLease() noexcept = default;

  explicit operator bool() const noexcept { return token_ != nullptr; }

  void reset() noexcept {
    token_.reset();
  }

 private:
  explicit SessionOperationLease(std::shared_ptr<SessionOperationToken> token)
      : token_(std::move(token)) {}

  std::shared_ptr<SessionOperationToken> token_;

  friend SessionOperationLease acquireSessionOperation();
};

SessionOperationLease acquireSessionOperation() {
  std::unique_lock<std::mutex> lock(sessionHandlesMutex);
  sessionHandlesCondition.wait(lock, [] { return !clearSessionsInProgress; });
  ++activeSessionOperations;
  return SessionOperationLease(std::make_shared<SessionOperationToken>());
}

void releaseRetainedBorrow(
    const std::shared_ptr<RetainedSessionEntry> &entry) noexcept {
  std::lock_guard<std::mutex> lock(sessionHandlesMutex);
  if (entry->activeBorrows > 0) {
    --entry->activeBorrows;
    --activeRetainedBorrows;
  }
  sessionHandlesCondition.notify_all();
}

class RetainedHandleLease {
 public:
  RetainedHandleLease() = default;
  explicit RetainedHandleLease(std::shared_ptr<RetainedSessionEntry> entry)
      : entry_(std::move(entry)) {}
  RetainedHandleLease(const RetainedHandleLease &) = delete;
  RetainedHandleLease &operator=(const RetainedHandleLease &) = delete;
  RetainedHandleLease(RetainedHandleLease &&other) noexcept
      : entry_(std::move(other.entry_)) {}
  RetainedHandleLease &operator=(RetainedHandleLease &&other) noexcept {
    if (this != &other) {
      reset();
      entry_ = std::move(other.entry_);
    }
    return *this;
  }
  ~RetainedHandleLease() noexcept { reset(); }

  explicit operator bool() const noexcept { return entry_ != nullptr; }
  Handle get() const noexcept { return entry_ ? entry_->handle : nullptr; }

  void reset() noexcept {
    if (entry_ != nullptr) {
      releaseRetainedBorrow(entry_);
      entry_.reset();
    }
  }

 private:
  std::shared_ptr<RetainedSessionEntry> entry_;
};

struct HandleGuard {
  Handle handle = nullptr;
  bool owned = true;
  SessionOperationLease operationLease;
  RetainedHandleLease retainedLease;

  HandleGuard() = default;
  explicit HandleGuard(
      Handle value,
      bool owns = true,
      SessionOperationLease operation = SessionOperationLease())
      : handle(value), owned(owns), operationLease(std::move(operation)) {}
  HandleGuard(
      RetainedHandleLease lease,
      SessionOperationLease operation)
      : handle(lease.get()),
        owned(false),
        operationLease(std::move(operation)),
        retainedLease(std::move(lease)) {}
  HandleGuard(const HandleGuard &) = delete;
  HandleGuard &operator=(const HandleGuard &) = delete;
  HandleGuard(HandleGuard &&other) noexcept
      : handle(other.handle),
        owned(other.owned),
        operationLease(std::move(other.operationLease)),
        retainedLease(std::move(other.retainedLease)) {
    other.handle = nullptr;
    other.owned = false;
  }
  HandleGuard &operator=(HandleGuard &&other) noexcept {
    if (this != &other) {
      reset();
      handle = other.handle;
      owned = other.owned;
      operationLease = std::move(other.operationLease);
      retainedLease = std::move(other.retainedLease);
      other.handle = nullptr;
      other.owned = false;
    }
    return *this;
  }
  ~HandleGuard() noexcept { reset(); }

  void releaseOwnership() noexcept {
    handle = nullptr;
    owned = false;
  }

  SessionOperationLease takeOperationLease() noexcept {
    return std::move(operationLease);
  }

 private:
  void reset() noexcept {
    if (owned) release(handle);
    handle = nullptr;
    owned = false;
    retainedLease.reset();
    operationLease.reset();
  }
};

std::int64_t sessionIdOf(Handle handle) {
  using Fn = std::int64_t (*)(Handle);
  return resolve<Fn>("ffmpeg_kit_session_get_session_id")(handle);
}

HandleGuard acquireSessionWithinOperation(
    std::int64_t id,
    const SessionOperationLease &operation) {
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    const auto it = retainedSessionHandles.find(id);
    if (it != retainedSessionHandles.end()) {
      if (it->second->releasing) {
        throw std::runtime_error("Session handle release is already in progress");
      }
      ++it->second->activeBorrows;
      ++activeRetainedBorrows;
      return HandleGuard(
          RetainedHandleLease(it->second), operation);
    }
  }
  return HandleGuard(getSession(id), true, operation);
}

HandleGuard acquireSession(std::int64_t id) {
  auto operation = acquireSessionOperation();
  return acquireSessionWithinOperation(id, operation);
}

HandleGuard ensureRetainedSession(std::int64_t id) {
  auto operation = acquireSessionOperation();
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    const auto existing = retainedSessionHandles.find(id);
    if (existing != retainedSessionHandles.end()) {
      if (existing->second->releasing) {
        throw std::runtime_error("Session handle release is already in progress");
      }
      ++existing->second->activeBorrows;
      ++activeRetainedBorrows;
      return HandleGuard(
          RetainedHandleLease(existing->second), std::move(operation));
    }
  }

  Handle handle = getSession(id);
  if (handle == nullptr) {
    return HandleGuard(nullptr, false, std::move(operation));
  }
  std::shared_ptr<RetainedSessionEntry> entry;
  bool releaseTemporaryHandle = false;
  bool releaseCreation = false;
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    const auto current = retainedSessionHandles.find(id);
    if (current != retainedSessionHandles.end()) {
      if (current->second->releasing) {
        releaseCreation = true;
      } else {
        entry = current->second;
        ++entry->activeBorrows;
        ++activeRetainedBorrows;
        releaseTemporaryHandle = true;
      }
    } else {
      entry = std::make_shared<RetainedSessionEntry>(
          RetainedSessionEntry{id, handle, false, 1});
      retainedSessionHandles.emplace(id, entry);
      ++activeRetainedBorrows;
    }
  }
  if (releaseCreation) {
    release(handle);
    throw std::runtime_error("Session handle release is already in progress");
  }
  if (releaseTemporaryHandle) release(handle);
  return HandleGuard(RetainedHandleLease(entry), std::move(operation));
}

void rememberHistorySession(std::int64_t id, const std::string &type) {
  std::lock_guard<std::mutex> lock(historyMutex);
  if (historyRecords.find(id) != historyRecords.end()) return;
  historyRecords.emplace(
      id, HistoryRecord{id, type, nextHistoryOrder++, true});
}

void removeHistorySession(std::int64_t id) {
  std::lock_guard<std::mutex> lock(historyMutex);
  historyRecords.erase(id);
}

void markHistorySessionTerminal(std::int64_t id) {
  std::lock_guard<std::mutex> lock(historyMutex);
  const auto it = historyRecords.find(id);
  if (it != historyRecords.end()) it->second.terminal = true;
}

void removeNonTerminalHistorySession(std::int64_t id) {
  std::lock_guard<std::mutex> lock(historyMutex);
  const auto it = historyRecords.find(id);
  if (it != historyRecords.end() && !it->second.terminal) {
    historyRecords.erase(it);
  }
}

void pruneTerminalHistory(std::int64_t capacity) {
  if (capacity < 0) return;
  std::vector<HistoryRecord> terminal;
  {
    std::lock_guard<std::mutex> lock(historyMutex);
    for (const auto &[id, record] : historyRecords) {
      if (record.visible && record.terminal) terminal.push_back(record);
    }
  }
  std::sort(terminal.begin(), terminal.end(), [](const auto &left, const auto &right) {
    return left.creationOrder < right.creationOrder;
  });
  const auto removeCount = static_cast<std::size_t>(
      std::max<std::int64_t>(0, static_cast<std::int64_t>(terminal.size()) - capacity));
  if (removeCount == 0) return;
  std::lock_guard<std::mutex> lock(historyMutex);
  for (std::size_t index = 0; index < removeCount; ++index) {
    historyRecords.erase(terminal[index].sessionId);
  }
}

std::vector<HistoryRecord> visibleHistoryRecords(const std::string &kind) {
  std::vector<HistoryRecord> result;
  {
    std::lock_guard<std::mutex> lock(historyMutex);
    for (const auto &[id, record] : historyRecords) {
      if (!record.visible ||
          (kind != "all" && record.type != kind)) {
        continue;
      }
      result.push_back(record);
    }
  }
  std::sort(result.begin(), result.end(), [](const auto &left, const auto &right) {
    return left.creationOrder < right.creationOrder;
  });
  return result;
}

HandleGuard acquireHistorySessionWithinOperation(
    std::int64_t id,
    const SessionOperationLease &operation) {
  // Running-session promotion occurs under an already-admitted operation.
  // It must not wait for global clear admission to reopen; clear is waiting
  // for this history transaction to finish.
  HandleGuard guard = acquireSessionWithinOperation(id, operation);
  if (guard.handle == nullptr || !guard.owned) return guard;

  using StateFn = int (*)(Handle);
  if (resolve<StateFn>("ffmpeg_kit_session_get_state")(guard.handle) != 1) {
    return guard;
  }

  std::unique_lock<std::mutex> lock(sessionHandlesMutex);
  const auto existing = retainedSessionHandles.find(id);
  if (existing != retainedSessionHandles.end()) {
    if (existing->second->releasing) {
      throw std::runtime_error("Session handle release is already in progress");
    }
    ++existing->second->activeBorrows;
    ++activeRetainedBorrows;
    const auto temporaryHandle = guard.handle;
    guard.releaseOwnership();
    auto retainedOperation = guard.takeOperationLease();
    lock.unlock();
    release(temporaryHandle);
    return HandleGuard(
        RetainedHandleLease(existing->second), std::move(retainedOperation));
  }
  const auto entry = std::make_shared<RetainedSessionEntry>(
      RetainedSessionEntry{id, guard.handle, false, 1});
  retainedSessionHandles.emplace(id, entry);
  ++activeRetainedBorrows;
  guard.releaseOwnership();
  auto retainedOperation = guard.takeOperationLease();
  lock.unlock();
  return HandleGuard(RetainedHandleLease(entry), std::move(retainedOperation));
}

void releaseRetainedSession(std::int64_t id) {
  auto operation = acquireSessionOperation();
  std::shared_ptr<RetainedSessionEntry> entry;
  std::int32_t state = -1;
  {
    std::unique_lock<std::mutex> lock(sessionHandlesMutex);
    const auto it = retainedSessionHandles.find(id);
    if (it == retainedSessionHandles.end()) return;
    entry = it->second;
    if (entry->releasing) {
      throw std::runtime_error("Session handle release is already in progress");
    }
    entry->releasing = true;
    ++activeRetainedReleases;
    sessionHandlesCondition.wait(lock, [&] { return entry->activeBorrows == 0; });
    lock.unlock();
    try {
      using StateFn = int (*)(Handle);
      state = static_cast<std::int32_t>(
          resolve<StateFn>("ffmpeg_kit_session_get_state")(entry->handle));
    } catch (...) {
      lock.lock();
      entry->releasing = false;
      --activeRetainedReleases;
      sessionHandlesCondition.notify_all();
      throw;
    }
  }
  // Called by the JS monitor only after a terminal session state has been
  // observed and final logs/statistics have been drained.
  release(entry->handle);
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    const auto it = retainedSessionHandles.find(id);
    if (it == retainedSessionHandles.end() || it->second != entry) {
      entry->releasing = false;
      --activeRetainedReleases;
      sessionHandlesCondition.notify_all();
      throw std::runtime_error("Retained session handle changed during release");
    }
    retainedSessionHandles.erase(it);
  }
  try {
    if (state == kCompletedSessionState || state == kFailedSessionState) {
      markHistorySessionTerminal(id);
      using SizeFn = std::int64_t (*)();
      pruneTerminalHistory(
          resolve<SizeFn>("ffmpeg_kit_get_session_history_size")());
    } else if (state == kCreatedSessionState) {
      removeNonTerminalHistorySession(id);
    }
  } catch (...) {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    entry->releasing = false;
    --activeRetainedReleases;
    sessionHandlesCondition.notify_all();
    throw;
  }
  std::lock_guard<std::mutex> lock(sessionHandlesMutex);
  entry->releasing = false;
  --activeRetainedReleases;
  sessionHandlesCondition.notify_all();
}

std::string sessionType(Handle handle) {
  using Pred = bool (*)(Handle);
  if (resolve<Pred>("session_is_media_information_session")(handle)) return "media-information";
  if (resolve<Pred>("session_is_ffmpeg_session")(handle)) return "ffmpeg";
  if (resolve<Pred>("session_is_ffprobe_session")(handle)) return "ffprobe";
  if (resolve<Pred>("session_is_ffplay_session")(handle)) return "ffplay";
  return "ffmpeg";
}

std::string sessionJson(Handle handle) {
  if (handle == nullptr) return {};
  using GetI64 = std::int64_t (*)(Handle);
  using GetInt = int (*)(Handle);
  using GetString = char *(*)(Handle);
  using GetBool = bool (*)(Handle);

  const auto id = resolve<GetI64>("ffmpeg_kit_session_get_session_id")(handle);
  const auto state = resolve<GetInt>("ffmpeg_kit_session_get_state")(handle);
  const auto returnCode = resolve<GetI64>("ffmpeg_kit_session_get_return_code")(handle);
  const auto createTime = resolve<GetI64>("ffmpeg_kit_session_get_create_time")(handle);
  const auto startTime = resolve<GetI64>("ffmpeg_kit_session_get_start_time")(handle);
  const auto endTime = resolve<GetI64>("ffmpeg_kit_session_get_end_time")(handle);
  const auto duration = resolve<GetI64>("ffmpeg_kit_session_get_duration")(handle);
  const auto logsCount = resolve<GetI64>("ffmpeg_kit_session_get_logs_count")(handle);
  const auto statisticsCount = resolve<GetI64>("ffmpeg_kit_session_get_statistics_count")(handle);
  const auto command = takeString(resolve<GetString>("ffmpeg_kit_session_get_command")(handle));
  const auto output = takeString(resolve<GetString>("ffmpeg_kit_session_get_output")(handle));
  const auto logs = takeString(resolve<GetString>("ffmpeg_kit_session_get_logs_as_string")(handle));
  const auto failStack = takeString(resolve<GetString>("ffmpeg_kit_session_get_fail_stack_trace")(handle));
  const auto debugEnabled = resolve<GetBool>("session_is_debug_log_enabled")(handle);

  std::ostringstream out;
  out << '{'
      << "\"sessionId\":" << id << ','
      << "\"type\":" << quote(sessionType(handle)) << ','
      << "\"state\":" << state << ','
      << "\"returnCode\":" << returnCode << ','
      << "\"createTime\":" << createTime << ','
      << "\"startTime\":" << startTime << ','
      << "\"endTime\":" << endTime << ','
      << "\"duration\":" << duration << ','
      << "\"command\":" << quote(command) << ','
      << "\"output\":" << quote(output) << ','
      << "\"logs\":" << quote(logs) << ','
      << "\"failStackTrace\":" << quote(failStack) << ','
      << "\"logsCount\":" << logsCount << ','
      << "\"statisticsCount\":" << statisticsCount << ','
      << "\"debugLogEnabled\":" << (debugEnabled ? "true" : "false")
      << '}';
  return out.str();
}

std::string stringCall(const char *symbol) {
  using Fn = char *(*)();
  return takeString(resolve<Fn>(symbol)());
}

HandleGuard getFFplaySession(std::int64_t id) {
  HandleGuard guard = acquireSession(id);
  if (guard.handle == nullptr) throw std::runtime_error("FFplay session not found");
  using Pred = bool (*)(Handle);
  if (!resolve<Pred>("session_is_ffplay_session")(guard.handle)) {
    throw std::runtime_error("Session is not an FFplay session");
  }
  return guard;
}

std::string serializeStream(Handle stream) {
  auto str = [stream](const char *name) {
    using Fn = char *(*)(Handle);
    return takeString(resolve<Fn>(name)(stream));
  };
  auto num = [stream](const char *name) {
    using Fn = std::int64_t (*)(Handle);
    return resolve<Fn>(name)(stream);
  };

  std::ostringstream out;
  out << '{'
      << "\"index\":" << num("stream_information_get_index") << ','
      << "\"type\":" << quote(str("stream_information_get_type")) << ','
      << "\"codec\":" << quote(str("stream_information_get_codec")) << ','
      << "\"codecLong\":" << quote(str("stream_information_get_codec_long")) << ','
      << "\"format\":" << quote(str("stream_information_get_format")) << ','
      << "\"width\":" << num("stream_information_get_width") << ','
      << "\"height\":" << num("stream_information_get_height") << ','
      << "\"bitrate\":" << quote(str("stream_information_get_bitrate")) << ','
      << "\"sampleRate\":" << quote(str("stream_information_get_sample_rate")) << ','
      << "\"sampleFormat\":" << quote(str("stream_information_get_sample_format")) << ','
      << "\"channelLayout\":" << quote(str("stream_information_get_channel_layout")) << ','
      << "\"sampleAspectRatio\":" << quote(str("stream_information_get_sample_aspect_ratio")) << ','
      << "\"displayAspectRatio\":" << quote(str("stream_information_get_display_aspect_ratio")) << ','
      << "\"averageFrameRate\":" << quote(str("stream_information_get_average_frame_rate")) << ','
      << "\"realFrameRate\":" << quote(str("stream_information_get_real_frame_rate")) << ','
      << "\"timeBase\":" << quote(str("stream_information_get_time_base")) << ','
      << "\"codecTimeBase\":" << quote(str("stream_information_get_codec_time_base")) << ','
      << "\"tagsJson\":" << quote(str("stream_information_get_tags_json")) << ','
      << "\"allPropertiesJson\":" << quote(str("stream_information_get_all_properties_json"))
      << '}';
  return out.str();
}

std::string serializeChapter(Handle chapter) {
  auto str = [chapter](const char *name) {
    using Fn = char *(*)(Handle);
    return takeString(resolve<Fn>(name)(chapter));
  };
  auto num = [chapter](const char *name) {
    using Fn = std::int64_t (*)(Handle);
    return resolve<Fn>(name)(chapter);
  };

  std::ostringstream out;
  out << '{'
      << "\"id\":" << num("chapter_get_id") << ','
      << "\"timeBase\":" << quote(str("chapter_get_time_base")) << ','
      << "\"start\":" << num("chapter_get_start") << ','
      << "\"startTime\":" << quote(str("chapter_get_start_time")) << ','
      << "\"end\":" << num("chapter_get_end") << ','
      << "\"endTime\":" << quote(str("chapter_get_end_time")) << ','
      << "\"tagsJson\":" << quote(str("chapter_get_tags_json")) << ','
      << "\"allPropertiesJson\":" << quote(str("chapter_get_all_properties_json"))
      << '}';
  return out.str();
}

} // namespace

namespace testing {

void setDynamicSymbolResolver(DynamicSymbolResolverForTesting resolver) {
  dynamicSymbolResolverForTesting = resolver;
}

void resetDynamicSymbolResolver() {
  dynamicSymbolResolverForTesting = nullptr;
}

bool isRetainedSessionReleasing(std::int64_t sessionId) {
  std::lock_guard<std::mutex> lock(sessionHandlesMutex);
  const auto it = retainedSessionHandles.find(sessionId);
  return it != retainedSessionHandles.end() && it->second->releasing;
}

bool isSessionClearInProgress() {
  std::lock_guard<std::mutex> lock(sessionHandlesMutex);
  return clearSessionsInProgress;
}

} // namespace testing

void initialize() { ensureInitialized(); }

std::string getBuildStamp() {
  ensureInitialized();
  using Fn = const char *(*)();
  const char *value = resolve<Fn>("ffmpeg_kit_get_build_stamp")();
  return value ? value : "";
}

static double createSessionWith(const char *symbol, const std::string &command) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  using Fn = Handle (*)(const char *);
  HandleGuard guard(
      resolve<Fn>(symbol)(command.c_str()), true, std::move(operation));
  if (guard.handle == nullptr) throw std::runtime_error("Failed to create FFmpegKit session");
  const auto id = sessionIdOf(guard.handle);
  const std::string type =
      std::string(symbol) == "ffprobe_kit_create_session"
          ? "ffprobe"
          : std::string(symbol) == "ffplay_kit_create_session"
              ? "ffplay"
              : std::string(symbol) == "media_information_create_session"
                  ? "media-information"
                  : "ffmpeg";
  rememberHistorySession(id, type);
  // The session is still in Created state, so releasing this temporary handle is
  // safe. executeSessionAsync() obtains and retains a fresh owning handle before
  // starting the native worker.
  return static_cast<double>(id);
}

static double createSessionWithArguments(
    const char *symbol, const std::vector<std::string> &arguments) {
  ensureInitialized();
  if (arguments.empty()) {
    throw std::invalid_argument("FFmpegKit argument list must not be empty");
  }
  auto operation = acquireSessionOperation();

  std::vector<const char *> argv;
  argv.reserve(arguments.size());
  for (const auto &argument : arguments) {
    argv.push_back(argument.c_str());
  }

  using Fn = Handle (*)(int, const char **);
  HandleGuard guard(
      resolve<Fn>(symbol)(static_cast<int>(argv.size()), argv.data()),
      true,
      std::move(operation));
  if (guard.handle == nullptr) {
    throw std::runtime_error("Failed to create FFmpegKit session from arguments");
  }
  const auto id = sessionIdOf(guard.handle);
  const std::string type =
      std::string(symbol) == "ffplay_kit_create_session_from_argv"
          ? "ffplay"
          : "ffmpeg";
  rememberHistorySession(id, type);
  return static_cast<double>(id);
}

double createFFmpegSession(const std::string &command) { return createSessionWith("ffmpeg_kit_create_session", command); }
double createFFmpegSessionFromArguments(const std::vector<std::string> &arguments) { return createSessionWithArguments("ffmpeg_kit_create_session_from_argv", arguments); }
double createFFprobeSession(const std::string &command) { return createSessionWith("ffprobe_kit_create_session", command); }
double createFFplaySession(const std::string &command) { return createSessionWith("ffplay_kit_create_session", command); }
double createFFplaySessionFromArguments(const std::vector<std::string> &arguments) { return createSessionWithArguments("ffplay_kit_create_session_from_argv", arguments); }
double createMediaInformationSession(const std::string &command) { return createSessionWith("media_information_create_session", command); }

double createMediaInformationSessionFromPath(const std::string &path) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  const std::vector<std::string> arguments = {
      "-v",            "error",          "-hide_banner",
      "-print_format", "json",           "-show_format",
      "-show_streams", "-show_chapters", "-i",
      path};
  std::vector<const char *> argv;
  argv.reserve(arguments.size());
  for (const auto &argument : arguments) {
    argv.push_back(argument.c_str());
  }

  using Fn = Handle (*)(int, const char **);
  HandleGuard guard(
      resolve<Fn>("media_information_create_session_from_argv")(
          static_cast<int>(argv.size()), argv.data()),
      true,
      std::move(operation));
  if (guard.handle == nullptr) {
    throw std::runtime_error("Failed to create FFmpegKit media information session");
  }
  const auto id = sessionIdOf(guard.handle);
  rememberHistorySession(id, "media-information");
  return static_cast<double>(id);
}

void executeSessionAsync(double sessionId, double timeoutMs) {
  ensureInitialized();
  HandleGuard guard = ensureRetainedSession(toId(sessionId));
  if (guard.handle == nullptr) throw std::runtime_error("Session not found");
  const std::string type = sessionType(guard.handle);
  if (type == "ffmpeg") {
    using Fn = void (*)(Handle);
    resolve<Fn>("ffmpeg_kit_session_execute_async")(guard.handle);
  } else if (type == "ffprobe") {
    using Fn = void (*)(Handle);
    resolve<Fn>("ffprobe_kit_session_execute_async")(guard.handle);
  } else if (type == "ffplay") {
    using Fn = void (*)(Handle, std::int64_t);
    resolve<Fn>("ffplay_kit_session_execute_async")(guard.handle, static_cast<std::int64_t>(timeoutMs));
  } else {
    using Fn = void (*)(Handle, std::int64_t);
    resolve<Fn>("media_information_session_execute_async")(guard.handle, static_cast<std::int64_t>(timeoutMs));
  }
}

void cancelSession(double sessionId) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  using Fn = void (*)(std::int64_t);
  resolve<Fn>("ffmpeg_kit_cancel_session")(toId(sessionId));
}

void enableLogCallback(LogCallback callback, void *userData) {
  ensureInitialized();
  using Fn = void (*)(LogCallback, void *);
  resolve<Fn>("ffmpeg_kit_config_enable_log_callback")(callback, userData);
}

void releaseOwnedLogMessage(char *message) {
  freeNative(message);
}

std::string getSessionJson(double sessionId) {
  ensureInitialized();
  HandleGuard guard = acquireSession(toId(sessionId));
  return sessionJson(guard.handle);
}

std::int32_t getSessionState(double sessionId) {
  ensureInitialized();
  HandleGuard guard = acquireSession(toId(sessionId));
  if (guard.handle == nullptr) {
    throw std::runtime_error("Session not found");
  }
  using Fn = int (*)(Handle);
  return static_cast<std::int32_t>(
      resolve<Fn>("ffmpeg_kit_session_get_state")(guard.handle));
}

double getLogsCount(double sessionId) {
  ensureInitialized();
  HandleGuard guard = acquireSession(toId(sessionId));
  if (guard.handle == nullptr) return 0;
  using Fn = std::int64_t (*)(Handle);
  return static_cast<double>(resolve<Fn>("ffmpeg_kit_session_get_logs_count")(guard.handle));
}

void releaseSessionHandle(double sessionId) {
  ensureInitialized();
  releaseRetainedSession(toId(sessionId));
}

void abandonCreatedSession(double sessionId) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  // The JavaScript queue has explicitly established that this identity was
  // discarded before execution. Do not acquire or release a native handle:
  // queued Created sessions intentionally have no retained execution handle.
  removeNonTerminalHistorySession(toId(sessionId));
}

std::string getSessionsJson(const std::string &kind) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  const auto records = visibleHistoryRecords(kind);
  std::ostringstream out;
  out << '[';
  bool first = true;
  for (const auto &record : records) {
    // One operation token spans the entire projection. Destructive clear
    // cannot split the result or invalidate a handle between records.
    HandleGuard guard =
        acquireHistorySessionWithinOperation(record.sessionId, operation);
    if (guard.handle == nullptr) {
      removeHistorySession(record.sessionId);
      continue;
    }
    if (!first) out << ',';
    first = false;
    out << sessionJson(guard.handle);
  }
  out << ']';
  return out.str();
}

std::string getLastSessionJson(const std::string &kind) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  const auto records = visibleHistoryRecords(kind);
  for (auto it = records.rbegin(); it != records.rend(); ++it) {
    HandleGuard session =
        acquireHistorySessionWithinOperation(it->sessionId, operation);
    if (session.handle == nullptr) {
      removeHistorySession(it->sessionId);
      continue;
    }
    return sessionJson(session.handle);
  }
  return {};
}

std::string getLogsJson(double sessionId, double fromIndex) {
  ensureInitialized();
  HandleGuard guard = acquireSession(toId(sessionId));
  if (guard.handle == nullptr) return "[]";
  using CountFn = std::int64_t (*)(Handle);
  using LogFn = char *(*)(Handle, std::int64_t);
  using LevelFn = std::int64_t (*)(Handle, std::int64_t);
  const auto count = resolve<CountFn>("ffmpeg_kit_session_get_logs_count")(guard.handle);
  const auto start = std::max<std::int64_t>(0, static_cast<std::int64_t>(fromIndex));
  std::ostringstream out;
  out << '[';
  bool first = true;
  for (auto i = start; i < count; ++i) {
    if (!first) out << ',';
    first = false;
    const auto message = takeString(resolve<LogFn>("ffmpeg_kit_session_get_log_at")(guard.handle, i));
    const auto level = resolve<LevelFn>("ffmpeg_kit_session_get_log_level_at")(guard.handle, i);
    out << "{\"sessionId\":" << toId(sessionId)
        << ",\"level\":" << level
        << ",\"message\":" << quote(message) << '}';
  }
  out << ']';
  return out.str();
}

std::string getStatisticsJson(double sessionId, double fromIndex) {
  ensureInitialized();
  HandleGuard guard = acquireSession(toId(sessionId));
  if (guard.handle == nullptr || sessionType(guard.handle) != "ffmpeg") return "[]";
  using CountFn = std::int64_t (*)(Handle);
  using AtFn = Handle (*)(Handle, std::int64_t);
  using I64Fn = std::int64_t (*)(Handle);
  using DoubleFn = double (*)(Handle);
  const auto count = resolve<CountFn>("ffmpeg_kit_session_get_statistics_count")(guard.handle);
  const auto start = std::max<std::int64_t>(0, static_cast<std::int64_t>(fromIndex));
  std::ostringstream out;
  out << '[';
  bool first = true;
  for (auto i = start; i < count; ++i) {
    HandleGuard stats{resolve<AtFn>("ffmpeg_kit_session_get_statistics_at")(guard.handle, i)};
    if (stats.handle == nullptr) continue;
    if (!first) out << ',';
    first = false;
    out << "{\"sessionId\":" << toId(sessionId)
        << ",\"videoFrameNumber\":" << resolve<I64Fn>("ffmpeg_kit_statistics_get_video_frame_number")(stats.handle)
        << ",\"videoFps\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_video_fps")(stats.handle)
        << ",\"videoQuality\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_video_quality")(stats.handle)
        << ",\"size\":" << resolve<I64Fn>("ffmpeg_kit_statistics_get_size")(stats.handle)
        << ",\"time\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_time")(stats.handle)
        << ",\"timeElapsed\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_time_elapsed")(stats.handle)
        << ",\"bitrate\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_bitrate")(stats.handle)
        << ",\"speed\":" << resolve<DoubleFn>("ffmpeg_kit_statistics_get_speed")(stats.handle)
        << ",\"dupFrames\":" << resolve<I64Fn>("ffmpeg_kit_statistics_get_dup_frames")(stats.handle)
        << ",\"dropFrames\":" << resolve<I64Fn>("ffmpeg_kit_statistics_get_drop_frames")(stats.handle)
        << '}';
  }
  out << ']';
  return out.str();
}

std::string getMediaInformationJson(double sessionId) {
  ensureInitialized();
  HandleGuard session = acquireSession(toId(sessionId));
  if (session.handle == nullptr || sessionType(session.handle) != "media-information") return {};
  using InfoFn = Handle (*)(Handle);
  HandleGuard info{resolve<InfoFn>("media_information_session_get_media_information")(session.handle)};
  if (info.handle == nullptr) return {};

  auto str = [h = info.handle](const char *name) {
    using Fn = char *(*)(Handle);
    return takeString(resolve<Fn>(name)(h));
  };
  using CountFn = std::int64_t (*)(Handle);
  using AtFn = Handle (*)(Handle, std::int64_t);
  const auto streamCount = resolve<CountFn>("media_information_get_streams_count")(info.handle);
  const auto chapterCount = resolve<CountFn>("media_information_get_chapters_count")(info.handle);

  std::ostringstream out;
  out << '{'
      << "\"filename\":" << quote(str("media_information_get_filename")) << ','
      << "\"format\":" << quote(str("media_information_get_format")) << ','
      << "\"longFormat\":" << quote(str("media_information_get_long_format")) << ','
      << "\"duration\":" << quote(str("media_information_get_duration")) << ','
      << "\"startTime\":" << quote(str("media_information_get_start_time")) << ','
      << "\"bitrate\":" << quote(str("media_information_get_bitrate")) << ','
      << "\"size\":" << quote(str("media_information_get_size")) << ','
      << "\"tagsJson\":" << quote(str("media_information_get_tags_json")) << ','
      << "\"allPropertiesJson\":" << quote(str("media_information_get_all_properties_json")) << ','
      << "\"streams\":[";
  for (std::int64_t i = 0; i < streamCount; ++i) {
    if (i) out << ',';
    HandleGuard stream{resolve<AtFn>("media_information_get_stream_at")(info.handle, i)};
    out << (stream.handle ? serializeStream(stream.handle) : "{}");
  }
  out << "],\"chapters\":[";
  for (std::int64_t i = 0; i < chapterCount; ++i) {
    if (i) out << ',';
    HandleGuard chapter{resolve<AtFn>("media_information_get_chapter_at")(info.handle, i)};
    out << (chapter.handle ? serializeChapter(chapter.handle) : "{}");
  }
  out << "]}";
  return out.str();
}

#define WITH_FFPLAY_VOID(name, symbol) \
  void name(double sessionId) { \
    ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); \
    using Fn = void (*)(Handle); resolve<Fn>(symbol)(h.handle); \
  }
WITH_FFPLAY_VOID(ffplayStart, "ffplay_kit_session_start")
WITH_FFPLAY_VOID(ffplayPause, "ffplay_kit_session_pause")
WITH_FFPLAY_VOID(ffplayResume, "ffplay_kit_session_resume")
WITH_FFPLAY_VOID(ffplayStop, "ffplay_kit_session_stop")
#undef WITH_FFPLAY_VOID

void ffplaySeek(double sessionId, double seconds) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = void (*)(Handle,double); resolve<Fn>("ffplay_kit_session_seek")(h.handle,seconds); }
double ffplayGetPosition(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = double (*)(Handle); return resolve<Fn>("ffplay_kit_session_get_position")(h.handle); }
void ffplaySetPosition(double sessionId, double seconds) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = void (*)(Handle,double); resolve<Fn>("ffplay_kit_session_set_position")(h.handle,seconds); }
double ffplayGetDuration(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = double (*)(Handle); return resolve<Fn>("ffplay_kit_session_get_duration")(h.handle); }
std::int32_t ffplayGetVideoWidth(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); return resolve<Fn>("ffplay_kit_session_get_video_width")(h.handle); }
std::int32_t ffplayGetVideoHeight(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); return resolve<Fn>("ffplay_kit_session_get_video_height")(h.handle); }
bool ffplayIsPlaying(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = bool (*)(Handle); return resolve<Fn>("ffplay_kit_session_is_playing")(h.handle); }
bool ffplayIsPaused(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = bool (*)(Handle); return resolve<Fn>("ffplay_kit_session_is_paused")(h.handle); }
void ffplaySetVolume(double sessionId, double volume) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = void (*)(Handle,double); resolve<Fn>("ffplay_kit_session_set_volume")(h.handle,volume); }
double ffplayGetVolume(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = double (*)(Handle); return resolve<Fn>("ffplay_kit_session_get_volume")(h.handle); }
// List commands return 0 when queued or a negative AVERROR code, which becomes an error.
static void checkFFplayListResult(const char *name, int result) { if (result < 0) throw std::runtime_error(std::string(name) + " failed with code " + std::to_string(result)); }
void ffplayShowChapters(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); checkFFplayListResult("ffplay_kit_session_list_show_chapters", resolve<Fn>("ffplay_kit_session_list_show_chapters")(h.handle)); }
void ffplayShowFiles(double sessionId, const std::string &directory) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle, const char *); checkFFplayListResult("ffplay_kit_session_list_show_files", resolve<Fn>("ffplay_kit_session_list_show_files")(h.handle, directory.empty() ? nullptr : directory.c_str())); }
void ffplayHideList(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); checkFFplayListResult("ffplay_kit_session_list_hide", resolve<Fn>("ffplay_kit_session_list_hide")(h.handle)); }
void ffplayMoveList(double sessionId, std::int32_t delta) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle, int); checkFFplayListResult("ffplay_kit_session_list_move", resolve<Fn>("ffplay_kit_session_list_move")(h.handle, delta)); }
void ffplayChooseListItem(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); checkFFplayListResult("ffplay_kit_session_list_choose", resolve<Fn>("ffplay_kit_session_list_choose")(h.handle)); }
void ffplaySearchList(double sessionId, const std::string &text) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle, const char *); checkFFplayListResult("ffplay_kit_session_list_search", resolve<Fn>("ffplay_kit_session_list_search")(h.handle, text.c_str())); }
void ffplayTapList(double sessionId, std::int32_t x, std::int32_t y) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle, int, int); checkFFplayListResult("ffplay_kit_session_list_tap", resolve<Fn>("ffplay_kit_session_list_tap")(h.handle, x, y)); }
bool ffplayIsListVisible(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle); return resolve<Fn>("ffplay_kit_session_list_is_visible")(h.handle) == 1; }
std::string ffplayGetCurrentInput(double sessionId) { ensureInitialized(); HandleGuard h = getFFplaySession(toId(sessionId)); using Fn = int (*)(Handle, char *, std::size_t); char buffer[4096]; const int length = resolve<Fn>("ffplay_kit_session_get_current_input")(h.handle, buffer, sizeof(buffer)); return length < 0 ? std::string() : std::string(buffer); }
bool ffplayHasVideoStream(const std::string &path) { ensureInitialized(); using Fn = int (*)(const char*); return resolve<Fn>("ffplay_kit_has_video_stream")(path.c_str()) != 0; }

void enableRedirection() { ensureInitialized(); using Fn = void (*)(); resolve<Fn>("ffmpeg_kit_config_enable_redirection")(); }
void disableRedirection() { ensureInitialized(); using Fn = void (*)(); resolve<Fn>("ffmpeg_kit_config_disable_redirection")(); }
void setLogLevel(std::int32_t level) { ensureInitialized(); using Fn = void (*)(int); resolve<Fn>("ffmpeg_kit_config_set_log_level")(level); }
std::int32_t getLogLevel() { ensureInitialized(); using Fn = int (*)(); return resolve<Fn>("ffmpeg_kit_config_get_log_level")(); }
std::string logLevelToString(std::int32_t level) { ensureInitialized(); using Fn = char *(*)(int); return takeString(resolve<Fn>("ffmpeg_kit_config_log_level_to_string")(level)); }
void setFontDirectory(const std::string &path, const std::string &mappingJson) { ensureInitialized(); using Fn = void (*)(const char*,const char*); resolve<Fn>("ffmpeg_kit_config_set_font_directory")(path.c_str(), mappingJson.empty() ? nullptr : mappingJson.c_str()); }
void setEnvironmentVariable(const std::string &name, const std::string &value) { ensureInitialized(); using Fn = std::int64_t (*)(const char*,const char*); (void)resolve<Fn>("ffmpeg_kit_config_set_environment_variable")(name.c_str(),value.c_str()); }
void ignoreSignal(std::int32_t signal) { ensureInitialized(); using Fn = void (*)(int); resolve<Fn>("ffmpeg_kit_config_ignore_signal")(signal); }
void setAudioOutputDevice(const std::string &deviceName) { ensureInitialized(); using Fn = void (*)(const char*); resolve<Fn>("ffmpeg_kit_config_set_audio_output_device")(deviceName.c_str()); }
std::string listAudioOutputDevices() { ensureInitialized(); return stringCall("ffmpeg_kit_config_list_audio_output_devices"); }

std::string getFFmpegVersion() { ensureInitialized(); return stringCall("ffmpeg_kit_config_get_ffmpeg_version"); }
std::string getFFmpegArchitecture() { ensureInitialized(); return stringCall("ffmpeg_kit_config_get_ffmpeg_architecture"); }
std::string getVersion() { ensureInitialized(); return stringCall("ffmpeg_kit_config_get_version"); }
std::string getPackageName() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_package_name"); }
std::string getExternalLibraries() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_external_libraries"); }
std::string getBundleType() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_bundle_type"); }
bool isGpl() { ensureInitialized(); using Fn = bool (*)(); return resolve<Fn>("ffmpeg_kit_packages_get_is_gpl")(); }
bool isNonfree() { ensureInitialized(); using Fn = bool (*)(); return resolve<Fn>("ffmpeg_kit_packages_get_is_nonfree")(); }
std::string getRegisteredCodecs() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_codecs"); }
std::string getRegisteredEncoders() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_encoders"); }
std::string getRegisteredDecoders() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_decoders"); }
std::string getRegisteredMuxers() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_muxers"); }
std::string getRegisteredDemuxers() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_demuxers"); }
std::string getRegisteredFilters() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_filters"); }
std::string getRegisteredProtocols() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_protocols"); }
std::string getRegisteredBitstreamFilters() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_registered_bitstream_filters"); }
std::string getBuildConfiguration() { ensureInitialized(); return stringCall("ffmpeg_kit_packages_get_build_configuration"); }
std::string getBuildDate() { ensureInitialized(); return stringCall("ffmpeg_kit_config_get_build_date"); }

void setSessionHistorySize(double size) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  using Fn = void (*)(std::int64_t);
  resolve<Fn>("ffmpeg_kit_set_session_history_size")(static_cast<std::int64_t>(size));
  pruneTerminalHistory(static_cast<std::int64_t>(size));
}
double getSessionHistorySize() {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  using Fn = std::int64_t (*)();
  return static_cast<double>(resolve<Fn>("ffmpeg_kit_get_session_history_size")());
}
void clearSessions() {
  ensureInitialized();
  using Fn = void (*)();
  // The clear lease is exclusive from the native clear call through the local
  // history commit. Every session lookup, creation, retained release, and
  // history projection holds a shared operation lease, so no handle or history
  // identity can be admitted while the native registry is being discarded.
  {
    std::unique_lock<std::mutex> lock(sessionHandlesMutex);
    sessionHandlesCondition.wait(lock, [] { return !clearSessionsInProgress; });
    clearSessionsInProgress = true;
    sessionHandlesCondition.wait(lock, [] { return activeSessionOperations == 0; });
  }
  try {
    resolve<Fn>("ffmpeg_kit_config_clear_sessions")();
  } catch (...) {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    clearSessionsInProgress = false;
    sessionHandlesCondition.notify_all();
    throw;
  }
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    retainedSessionHandles.clear();
  }
  {
    std::lock_guard<std::mutex> historyLock(historyMutex);
    historyRecords.clear();
    nextHistoryOrder = 0;
  }
  {
    std::lock_guard<std::mutex> lock(sessionHandlesMutex);
    clearSessionsInProgress = false;
    sessionHandlesCondition.notify_all();
  }
}
std::string registerNewFFmpegPipe() { ensureInitialized(); return stringCall("ffmpeg_kit_config_register_new_ffmpeg_pipe"); }
void closeFFmpegPipe(const std::string &path) { ensureInitialized(); using Fn = void (*)(const char*); resolve<Fn>("ffmpeg_kit_config_close_ffmpeg_pipe")(path.c_str()); }
double messagesInTransmit(double sessionId) {
  ensureInitialized();
  auto operation = acquireSessionOperation();
  using Fn = std::int64_t (*)(std::int64_t);
  return static_cast<double>(
      resolve<Fn>("ffmpeg_kit_config_messages_in_transmit")(toId(sessionId)));
}

void enableDebugLog(double sessionId) { ensureInitialized(); HandleGuard h = acquireSession(toId(sessionId)); if (!h.handle) throw std::runtime_error("Session not found"); using Fn = void (*)(Handle); resolve<Fn>("session_enable_debug_log")(h.handle); }
void disableDebugLog(double sessionId) { ensureInitialized(); HandleGuard h = acquireSession(toId(sessionId)); if (!h.handle) throw std::runtime_error("Session not found"); using Fn = void (*)(Handle); resolve<Fn>("session_disable_debug_log")(h.handle); }
bool isDebugLogEnabled(double sessionId) { ensureInitialized(); HandleGuard h = acquireSession(toId(sessionId)); if (!h.handle) return false; using Fn = bool (*)(Handle); return resolve<Fn>("session_is_debug_log_enabled")(h.handle); }
std::string getDebugLog(double sessionId) { ensureInitialized(); HandleGuard h = acquireSession(toId(sessionId)); if (!h.handle) return {}; using Fn = char *(*)(Handle); return takeString(resolve<Fn>("session_get_debug_log")(h.handle)); }
void clearDebugLog(double sessionId) { ensureInitialized(); HandleGuard h = acquireSession(toId(sessionId)); if (!h.handle) return; using Fn = void (*)(Handle); resolve<Fn>("session_clear_debug_log")(h.handle); }

} // namespace ffmpegkit::bridge
