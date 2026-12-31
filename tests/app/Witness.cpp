#include "Witness.hpp"

#include <algorithm>
#include <array>
#include <cxxabi.h>
#include <filesystem>
#include <format>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace test {

#ifdef _WIN32

namespace {

constexpr std::int64_t kLate = 60; ///< Milliseconds without an answer.

/// The name of the function around a place in a module, as far as the module shows it to others.
std::string nameIn(const std::uint8_t* module, std::uint32_t place)
{
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& where = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (where.Size == 0)
        return {};
    const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(module + where.VirtualAddress);
    const auto* functions = reinterpret_cast<const DWORD*>(module + exports->AddressOfFunctions);
    const auto* names = reinterpret_cast<const DWORD*>(module + exports->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const WORD*>(module + exports->AddressOfNameOrdinals);
    const char* best = nullptr;
    DWORD start = 0;
    for (DWORD i = 0; i < exports->NumberOfNames; ++i)
        if (const DWORD at = functions[ordinals[i]]; at <= place && at >= start) {
            start = at;
            best = reinterpret_cast<const char*>(module + names[i]);
        }
    if (!best || place - start > 0x4000) // (too far away: another function without a name)
        return {};
    int status = 0;
    const std::unique_ptr<char, void (*)(void*)> plain(abi::__cxa_demangle(best, nullptr, nullptr, &status), std::free);
    return status == 0 && plain ? plain.get() : best;
}

std::string nameOf(std::uintptr_t address)
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(address), &module))
        return "?";
    std::array<wchar_t, 1024> path{};
    GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    const auto place = static_cast<std::uint32_t>(address - reinterpret_cast<std::uintptr_t>(module));
    const std::string file = std::filesystem::path(path.data()).filename().string();
    const std::string name = nameIn(reinterpret_cast<const std::uint8_t*>(module), place);
    return name.empty() ? std::format("{}+{:#x}", file, place) : std::format("{} ({})", name, file);
}

} // namespace

Witness::Witness()
    : m_thread(OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId())), m_last(now()),
      m_watcher([this] { watch(); })
{
}

Witness::~Witness()
{
    m_isOver = true;
    m_watcher.join();
    CloseHandle(m_thread);
}

Witness::Stack Witness::look() const
{
    Stack stack;
    stack.reserve(96); // (while the other thread stands still, nothing may ask for memory: it may be the one that hands it out)
    if (SuspendThread(m_thread) == static_cast<DWORD>(-1))
        return stack;
    alignas(16) CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(m_thread, &context))
        while (context.Rip && stack.size() < stack.capacity()) {
            stack.push_back(context.Rip);
            DWORD64 base = 0, frame = 0;
            void* handler = nullptr;
            if (const auto function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler, &frame, nullptr);
            } else { // it calls nobody: the way back is on top
                context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
                context.Rsp += 8;
            }
        }
    ResumeThread(m_thread);
    return stack;
}

#else

std::string nameOf(std::uintptr_t) { return "?"; }
Witness::Witness() : m_last(now()) {}
Witness::~Witness() = default;
Witness::Stack Witness::look() const { return {}; }

#endif

void Witness::watch()
{
    std::vector<Stack> seen;
    std::int64_t since = 0;
    while (!m_isOver) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const std::int64_t last = m_last;
        if (last != since) { // it has answered
            const std::scoped_lock lock(m_mutex);
            if (seen.size() > m_longest.size())
                m_longest = std::move(seen);
            seen.clear();
            since = last;
        }
        if (now() - last > kLate)
            seen.push_back(look());
    }
}

void Witness::restart()
{
    alive();
    std::this_thread::sleep_for(std::chrono::milliseconds(25)); // (it takes note of that)
    const std::scoped_lock lock(m_mutex);
    m_longest.clear();
}

std::string Witness::report()
{
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    std::vector<Stack> stacks;
    {
        const std::scoped_lock lock(m_mutex);
        stacks = m_longest;
    }
    // From the outermost on: one line per function that several had in common.
    std::string out;
    const auto tell = [&](this const auto& self, std::vector<Stack> some, int depth) -> void {
        while (!some.empty()) {
            const Stack first = some.front();
            if (first.empty()) {
                some.erase(some.begin());
                continue;
            }
            const std::string name = nameOf(first.back());
            std::vector<Stack> same, others;
            for (Stack& stack : some) {
                const bool isSame = !stack.empty() && nameOf(stack.back()) == name;
                (isSame ? same : others).push_back(std::move(stack));
            }
            out += std::format("        {:>4}x {}{}\n", same.size(), std::string(static_cast<std::size_t>(depth), ' '), name.substr(0, 150));
            for (Stack& stack : same)
                stack.pop_back();
            self(std::move(same), depth + 1);
            some = std::move(others);
        }
    };
    tell(std::move(stacks), 0);
    return out;
}

} // namespace test
