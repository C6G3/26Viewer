#pragma once

#include "AddOns.hpp"
#include "FlaskValues.hpp"
#include "GameFiles.hpp"

#include <cstdint>
#include <vector>

namespace viewer::games::blur {

/// What the data tables of an add-on say, with those of the game behind them.
class AddOnRecords {
public:
    AddOnRecords(const GameFiles& game, const AddOnFiles& files);

    /// Its car, as the values of an AmaxVehicle. An error if there is none in it, or more than one.
    [[nodiscard]] Result<json::Value> car() const;
    /// The values of a record, by its number or by what refers to it. Null: neither the add-on nor the game has it.
    [[nodiscard]] json::Value values(std::uint32_t id) const;
    [[nodiscard]] json::Value behind(const json::Value& link) const;

private:
    const GameFiles& m_game;
    std::vector<FlaskRecord> m_own;
};

} // namespace viewer::games::blur
