#pragma once

#include "viewer/core/ContentRegistry.hpp"

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace viewer::games::gta5 {

/// Which texture dictionaries vehicles use, as the game's vehicles.meta files say.
class VehicleTextures {
public:
    struct Lists {
        std::map<std::string, std::string> own;     ///< Model → its dictionary; nearly always the same name.
        std::map<std::string, std::string> parents; ///< Dictionary → the one it takes the rest from.
        /// Adds what one vehicles.meta says. The later file wins.
        void add(std::string_view xml);
        /// The dictionaries of a model, its own first: "adder", "vehicles_supergt_interior", "vehshare". A tuning
        /// part uses those of its vehicle: "adder_wing_1" the ones of "adder".
        [[nodiscard]] std::vector<std::string> of(std::string model) const;
    };
    /// Reads the lists of the whole game when it is asked for the first time.
    [[nodiscard]] std::vector<std::string> of(const std::string& model, const DecompileContext& context) const;
    /// The game's files have changed: the lists are read again the next time.
    void forget() const;

private:
    mutable std::mutex m_mutex;
    mutable std::optional<Lists> m_lists;
};

/// Shows GTA V models (.ydr, .ydd, .yft) and collision (.ybn): one part per bone and material, with its levels
/// of detail, under the model's bones. Pictures come from the model itself, the texture dictionary beside it,
/// and those vehicles share.
class ModelDecoder final : public MeshDecoder {
public:
    std::string_view name() const noexcept override { return "GTA V model"; }
    bool canDecode(std::string_view extension, ByteSpan data) const override;
    Result<Mesh> decode(ByteSpan data) const override { return decodeWith(data, {}); }
    Result<Mesh> decodeWith(ByteSpan data, const DecompileContext& context) const override;
    void forgetGameFiles() const override { m_vehicleTextures.forget(); }

private:
    VehicleTextures m_vehicleTextures;
};

} // namespace viewer::games::gta5
