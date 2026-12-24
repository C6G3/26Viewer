#include "Embedded.hpp"

namespace viewer::games::gta5::embedded {

namespace {

// #embed is part of C++26; GCC and Clang have it already.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char kCipherTables[] = {
#embed "data/cipher-tables.bin"
};
constexpr char kNames[] = {
#embed "data/names.txt"
};
#pragma GCC diagnostic pop

} // namespace

ByteSpan cipherTables() noexcept
{
    return std::as_bytes(std::span(kCipherTables));
}

std::string_view names() noexcept
{
    return {kNames, sizeof(kNames)};
}

} // namespace viewer::games::gta5::embedded
