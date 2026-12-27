#pragma once

#include <exception>
#include <expected>
#include <format>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

namespace viewer {

/// Broad failure categories, so callers can react without parsing messages.
enum class ErrorCode {
    Io,             ///< File could not be opened/read/written.
    InvalidFormat,  ///< Data does not match the expected format.
    Unsupported,    ///< Recognised, but a variant we cannot handle yet.
    Decompression,  ///< Compressed stream is corrupt.
    OutOfBounds,    ///< A read would run past the end of a buffer.
    NotFound,
    Exists,         ///< There is something already where it should go.
};

struct Error {
    ErrorCode code{};
    std::string message;
};

/// Every fallible operation returns Result<T>: either a value or an Error.
/// (std::expected is C++23's standard "value or error" type — no exceptions
/// cross module boundaries.)
template <typename T>
using Result = std::expected<T, Error>;

/// Convenience: `return fail(ErrorCode::Io, "cannot open {}", path);`
template <typename... Args>
[[nodiscard]] std::unexpected<Error> fail(ErrorCode code, std::format_string<Args...> fmt, Args&&... args)
{
    return std::unexpected(Error{code, std::format(fmt, std::forward<Args>(args)...)});
}

/// Runs `work`, which returns a Result, and makes an error of an exception. For long work on files of unknown origin.
template <typename Work>
[[nodiscard]] std::invoke_result_t<Work&> guarded(Work&& work)
{
    try {
        return work();
    } catch (const std::bad_alloc&) {
        return fail(ErrorCode::InvalidFormat, "it needs more memory than there is");
    } catch (const std::exception& e) {
        return fail(ErrorCode::InvalidFormat, "it is damaged ({})", e.what());
    }
}

} // namespace viewer
