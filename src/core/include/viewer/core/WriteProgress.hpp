#pragma once

#include <atomic>
#include <cstdint>

namespace viewer {

/// How far a job on another thread is with what it writes, in bytes.
struct WriteProgress {
    std::atomic<std::uint64_t> done{0};
    std::atomic<std::uint64_t> total{0}; ///< 0 as long as nobody knows.
};

/// As long as it lives, what this thread writes into large files is counted in `progress`.
class CountedWriting {
public:
    explicit CountedWriting(WriteProgress& progress) noexcept : m_before(s_progress)
    {
        progress.total = 0;
        progress.done = 0;
        s_progress = &progress;
    }
    ~CountedWriting() { s_progress = m_before; }
    CountedWriting(const CountedWriting&) = delete;
    CountedWriting& operator=(const CountedWriting&) = delete;

    /// For those who write: so much is still to come, and so much is done.
    static void expect(std::uint64_t bytes) noexcept
    {
        if (s_progress)
            s_progress->total += bytes;
    }
    static void wrote(std::uint64_t bytes) noexcept
    {
        if (s_progress)
            s_progress->done += bytes;
    }

private:
    WriteProgress* m_before;
    static inline thread_local WriteProgress* s_progress = nullptr;
};

} // namespace viewer
