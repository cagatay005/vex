#pragma once

#include <memory>
#include <string>

namespace vex::io {

// Reads standard input on a thread of its own, so that a query can work on what has
// arrived while more is being read. A fast producer gives large blocks, and a slow
// one (`tail -f`) small ones without delay. The producer waits when too much data is
// pending, so memory stays bounded. Use at most one per process.
class StandardInput {
public:
    StandardInput();

    // Waits for data and appends everything that has arrived to `out`. Returns false
    // at the end of the input. Throws std::system_error if reading failed.
    bool read(std::string& out);

private:
    struct State;
    // Shared with the thread: a query that is finished early (LIMIT) must not wait for
    // a thread that is blocked in a read, so the thread is detached.
    std::shared_ptr<State> state_;
};

} // namespace vex::io
