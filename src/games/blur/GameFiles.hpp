#pragma once

#include "FlaskValues.hpp"
#include "Localisation.hpp"
#include "PakArchive.hpp"

#include "viewer/core/FileContext.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace viewer::games::blur {

/// An installed game as a source: the files in its archives, and the records of all its data tables. For what is made of
/// the game's own things, without the whole game being open.
class GameFiles {
public:
    [[nodiscard]] static Result<GameFiles> open(const std::filesystem::path& install);

    /// A file by its path in any of the archives: "models/vehicles/dodge_viperacr_stock.model", in any capitals.
    [[nodiscard]] Result<ByteBuffer> read(std::string_view path) const;
    [[nodiscard]] bool has(std::string_view path) const;
    /// The paths of all files that end like this, in small letters.
    [[nodiscard]] std::vector<std::string> ending(std::string_view end) const;

    struct Record {
        std::uint32_t id = 0;
        std::string type; ///< "AmaxVehicle"
        std::string name; ///< What its field "Name" says, or nothing.
        std::size_t table = 0, index = 0;
    };
    /// All records of a type, by name.
    [[nodiscard]] std::vector<const Record*> ofType(std::string_view type) const;
    [[nodiscard]] const Record* find(std::uint32_t id) const;
    /// By type and name, in any capitals; by its number as well: "0x3dc98afc".
    [[nodiscard]] const Record* find(std::string_view type, std::string_view name) const;
    [[nodiscard]] Result<json::Value> values(const Record& record) const;
    /// What a value of a record points at.
    [[nodiscard]] const Record* linked(const json::Value& value) const;
    /// The bytes of a table that has records of this type, for makeFlask().
    [[nodiscard]] Result<ByteSpan> tableWith(std::string_view type) const;
    /// The numbers that are taken: of records, and of texts.
    [[nodiscard]] const std::set<std::uint32_t>& recordIds() const noexcept { return m_ids; }
    [[nodiscard]] const std::set<std::uint32_t>& textIds() const noexcept { return m_textIds; }

    /// For decoders that ask for more files of the game. It looks into this object.
    [[nodiscard]] DecompileContext context() const;

    /// The English text with this number, or nothing.
    [[nodiscard]] std::string text(std::uint32_t id) const;

private:
    struct Table {
        std::string file;
        ByteBuffer data; ///< `pack` points into it.
        FlaskPack pack;
    };
    struct Place {
        std::size_t archive = 0, entry = 0;
    };

    std::vector<std::unique_ptr<PakArchive>> m_archives;
    std::unordered_map<std::string, Place> m_files;
    std::vector<std::unique_ptr<Table>> m_tables;
    std::map<std::uint32_t, Record> m_records;
    std::set<std::uint32_t> m_ids, m_textIds;
    std::unordered_map<std::uint32_t, std::string> m_english;
};

} // namespace viewer::games::blur
