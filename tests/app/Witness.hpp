#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace test {

/// Watches the thread that it is made in. Whenever that doesn't call alive() for a while, it looks again and again where it is. (On Windows only.)
class Witness {
public:
    Witness();
    ~Witness();
    Witness(const Witness&) = delete;
    Witness& operator=(const Witness&) = delete;

    void alive() { m_last = now(); }
    /// Forgets what it has seen.
    void restart();
    /// What the thread did in the longest time without an answer: the functions that called each other, how often each was seen, the outermost
    /// first. Of libraries, only what they show to others has a name; everything else is a place in the file ("26Viewer.exe+0x1a2b", for addr2line).
    [[nodiscard]] std::string report();

private:
    using Stack = std::vector<std::uintptr_t>; ///< Return addresses, the innermost first.

    static std::int64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    void watch();
    [[nodiscard]] Stack look() const;

    void* m_thread = nullptr;
    std::atomic<std::int64_t> m_last;
    std::atomic<bool> m_isOver{false};
    std::mutex m_mutex; ///< For what follows.
    std::vector<Stack> m_longest;
    std::thread m_watcher; ///< (After all that it uses.)
};

} // namespace test
