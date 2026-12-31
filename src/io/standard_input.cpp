#include "vex/io/standard_input.hpp"

#include "vex/util/platform.hpp"

#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#if VEX_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace vex::io {

namespace {

constexpr std::size_t kReadBytes = std::size_t{1} << 18;
constexpr std::size_t kMaxPending = std::size_t{64} << 20;

// Returns the number of bytes read, 0 at the end of the input. Reads the descriptor
// directly: no C stream lock is held while blocked, so the process can still exit.
std::size_t read_some(char* buffer, std::size_t size, std::error_code& error) {
#if VEX_WINDOWS
    DWORD got = 0;
    if (::ReadFile(::GetStdHandle(STD_INPUT_HANDLE), buffer, static_cast<DWORD>(size), &got, nullptr)) {
        return got;
    }
    const DWORD code = ::GetLastError();
    if (code != ERROR_BROKEN_PIPE && code != ERROR_HANDLE_EOF) { // the writer has finished
        error = std::error_code(static_cast<int>(code), std::system_category());
    }
    return 0;
#else
    while (true) {
        const ssize_t got = ::read(STDIN_FILENO, buffer, size);
        if (got >= 0) {
            return static_cast<std::size_t>(got);
        }
        if (errno != EINTR) {
            error = std::error_code(errno, std::generic_category());
            return 0;
        }
    }
#endif
}

} // namespace

struct StandardInput::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::string pending;
    bool finished = false;
    std::error_code error;

    void run() {
        std::vector<char> buffer(kReadBytes);
        while (true) {
            std::error_code failure;
            const std::size_t got = read_some(buffer.data(), buffer.size(), failure);
            std::unique_lock<std::mutex> lock(mutex);
            changed.wait(lock, [&] { return pending.size() < kMaxPending; });
            pending.append(buffer.data(), got);
            if (got == 0) {
                error = failure;
                finished = true;
            }
            changed.notify_all();
            if (got == 0) {
                return;
            }
        }
    }
};

StandardInput::StandardInput() : state_(std::make_shared<State>()) {
    std::thread([state = state_] { state->run(); }).detach();
}

bool StandardInput::read(std::string& out) {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->changed.wait(lock, [&] { return !state_->pending.empty() || state_->finished; });
    if (state_->pending.empty()) {
        if (state_->error) {
            throw std::system_error(state_->error, "cannot read standard input");
        }
        return false;
    }
    if (out.empty()) {
        out.swap(state_->pending);
    } else {
        out += state_->pending;
    }
    state_->pending.clear();
    state_->changed.notify_all();
    return true;
}

} // namespace vex::io
