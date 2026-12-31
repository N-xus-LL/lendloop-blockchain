#include "SharedStopSignal.hpp"

#include <atomic>
#include <chrono>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

struct SharedStopSignal::State {
    std::atomic<bool> stopped{false};
    std::atomic<std::uint32_t> winner{SharedStopSignal::noWinner};
};

struct SharedStopSignal::Mapping {
    void* address = nullptr;
#ifdef _WIN32
    HANDLE handle = nullptr;
#else
    int descriptor = -1;
#endif

    ~Mapping() {
#ifdef _WIN32
        if (address) UnmapViewOfFile(address);
        if (handle) CloseHandle(handle);
#else
        if (address) munmap(address, sizeof(State));
        if (descriptor >= 0) close(descriptor);
#endif
    }
};

namespace {

static_assert(std::atomic<bool>::is_always_lock_free);
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

void validateName(const std::string_view name) {
    if (name.size() < 2 || name.front() != '/' || name.find('/', 1) != std::string_view::npos)
        throw std::invalid_argument("Shared stop signal name must be a POSIX-style /name");
}

#ifdef _WIN32
std::string nativeName(const std::string_view name) {
    validateName(name);
    return "Local\\" + std::string(name.substr(1));
}
#endif

std::system_error systemError(const char* operation, const int errorCode) {
    return std::system_error(errorCode, std::system_category(), operation);
}

} // namespace

SharedStopSignal::SharedStopSignal(std::unique_ptr<Mapping> mapping, State* state) noexcept
    : mapping_(std::move(mapping)), state_(state) {}

SharedStopSignal::~SharedStopSignal() = default;

std::string SharedStopSignal::uniqueName() {
    static std::atomic<std::uint64_t> sequence{0};
#ifdef _WIN32
    const auto processId = static_cast<std::uint64_t>(_getpid());
#else
    const auto processId = static_cast<std::uint64_t>(getpid());
#endif
    const auto timeToken = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return "/lc_" + std::to_string(processId) + '_'
        + std::to_string(timeToken % 1'000'000'000'000ULL) + '_'
        + std::to_string(sequence.fetch_add(1));
}

std::unique_ptr<SharedStopSignal> SharedStopSignal::create(const std::string_view name) {
    auto mapping = std::make_unique<Mapping>();
#ifdef _WIN32
    const std::string objectName = nativeName(name);
    mapping->handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                         static_cast<DWORD>(sizeof(State)), objectName.c_str());
    if (!mapping->handle) throw systemError("CreateFileMapping", static_cast<int>(GetLastError()));
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        throw std::runtime_error("Shared stop signal already exists");
    mapping->address = MapViewOfFile(mapping->handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(State));
    if (!mapping->address) throw systemError("MapViewOfFile", static_cast<int>(GetLastError()));
#else
    validateName(name);
    const std::string objectName(name);
    mapping->descriptor = shm_open(objectName.c_str(), O_CREAT | O_EXCL | O_RDWR, S_IRUSR | S_IWUSR);
    if (mapping->descriptor < 0) throw std::system_error(errno, std::generic_category(), "shm_open(create)");
    if (ftruncate(mapping->descriptor, static_cast<off_t>(sizeof(State))) != 0) {
        const int errorCode = errno;
        mapping.reset();
        shm_unlink(objectName.c_str());
        throw std::system_error(errorCode, std::generic_category(), "ftruncate(shared stop signal)");
    }
    mapping->address = mmap(nullptr, sizeof(State), PROT_READ | PROT_WRITE, MAP_SHARED,
                            mapping->descriptor, 0);
    if (mapping->address == MAP_FAILED) {
        mapping->address = nullptr;
        const int errorCode = errno;
        mapping.reset();
        shm_unlink(objectName.c_str());
        throw std::system_error(errorCode, std::generic_category(), "mmap(shared stop signal)");
    }
#endif

    auto* state = ::new (mapping->address) State{};
    if (!state->stopped.is_lock_free() || !state->winner.is_lock_free())
        throw std::runtime_error("Shared stop signal atomics must be lock-free");
    return std::unique_ptr<SharedStopSignal>(new SharedStopSignal(std::move(mapping), state));
}

std::unique_ptr<SharedStopSignal> SharedStopSignal::open(const std::string_view name) {
    auto mapping = std::make_unique<Mapping>();
#ifdef _WIN32
    const std::string objectName = nativeName(name);
    mapping->handle = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, objectName.c_str());
    if (!mapping->handle) throw systemError("OpenFileMapping", static_cast<int>(GetLastError()));
    mapping->address = MapViewOfFile(mapping->handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(State));
    if (!mapping->address) throw systemError("MapViewOfFile", static_cast<int>(GetLastError()));
#else
    validateName(name);
    const std::string objectName(name);
    mapping->descriptor = shm_open(objectName.c_str(), O_RDWR, S_IRUSR | S_IWUSR);
    if (mapping->descriptor < 0) throw std::system_error(errno, std::generic_category(), "shm_open(open)");
    struct stat status{};
    if (fstat(mapping->descriptor, &status) != 0)
        throw std::system_error(errno, std::generic_category(), "fstat(shared stop signal)");
    if (status.st_size < static_cast<off_t>(sizeof(State)))
        throw std::runtime_error("Shared stop signal has an invalid size");
    mapping->address = mmap(nullptr, sizeof(State), PROT_READ | PROT_WRITE, MAP_SHARED,
                            mapping->descriptor, 0);
    if (mapping->address == MAP_FAILED) {
        mapping->address = nullptr;
        throw std::system_error(errno, std::generic_category(), "mmap(shared stop signal)");
    }
#endif

    auto* state = static_cast<State*>(mapping->address);
    if (!state->stopped.is_lock_free() || !state->winner.is_lock_free())
        throw std::runtime_error("Shared stop signal atomics must be lock-free");
    return std::unique_ptr<SharedStopSignal>(new SharedStopSignal(std::move(mapping), state));
}

void SharedStopSignal::unlinkName(const std::string_view name) {
#ifdef _WIN32
    validateName(name);
#else
    validateName(name);
    const std::string objectName(name);
    if (shm_unlink(objectName.c_str()) != 0)
        throw std::system_error(errno, std::generic_category(), "shm_unlink(shared stop signal)");
#endif
}

void SharedStopSignal::reset() noexcept {
    state_->winner.store(noWinner, std::memory_order_relaxed);
    state_->stopped.store(false, std::memory_order_release);
}

bool SharedStopSignal::isStopped() const noexcept {
    return state_->stopped.load(std::memory_order_relaxed);
}

bool SharedStopSignal::announceProof(const std::uint32_t rank) noexcept {
    std::uint32_t expected = noWinner;
    const bool firstProof = state_->winner.compare_exchange_strong(
        expected, rank, std::memory_order_release, std::memory_order_relaxed);
    state_->stopped.store(true, std::memory_order_release);
    return firstProof;
}

void SharedStopSignal::requestStop() noexcept {
    state_->stopped.store(true, std::memory_order_release);
}

std::uint32_t SharedStopSignal::winningRank() const noexcept {
    return state_->winner.load(std::memory_order_acquire);
}