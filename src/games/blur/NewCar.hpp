#pragma once

#include "AddOnTexts.hpp"
#include "AddOns.hpp"
#include "GameFiles.hpp"
#include "OwnSounds.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/Image.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::blur {

/// A car that becomes an add-on: what the game has to know about it, and its files. It starts as one of the game's cars, with
/// a copy of its own of everything that one may want to change.
struct NewCar {
    std::string key;   ///< What its files are called: "nissan_gt_r_r35". The game has nothing under this name.
    std::string name;  ///< What players read.
    std::string maker; ///< The same for who builds it: "Nissan".
    std::string donor; ///< The game's car it started as: "Dodge_ViperACR_Stock".

    // Its records in the game's tables, as values (FlaskValues.hpp). What refers from one to the other, and to its texts and
    // pictures, is filled in by filesOf().
    json::Value car;      ///< AmaxVehicle
    json::Value handling; ///< RP_CarDynamics
    json::Value hinges;   ///< VEH_Constraints
    json::Value damage;   ///< VEH_DamageSetup
    json::Value chase;    ///< AmaxChaseParam: the camera behind the car
    json::Value paint;    ///< VEH_PaintJob
    json::Value wheel;    ///< AmaxWheelModel
    json::Value builder;  ///< AmaxManufacturer
    json::Value lamps;    ///< VEH_LightFlares. Each lamp has its flare (Light_Object) in it, or null.
    /// What a kind of part is made of, where that isn't as in every car.
    struct Material {
        json::Value part; ///< {"partCode": "Window", "subCode": "None"}
        std::string type; ///< "VEH_MaterialGlass"
        json::Value values;
    };
    std::vector<Material> materials;

    ByteBuffer model, rims; ///< .model files
    Image picture;          ///< Of the car, for the menus.
    Image badge;            ///< Of its maker.
    AudioClip showroom;     ///< How it revs there. Without samples: it has none of its own.
    std::vector<std::pair<std::string, ByteBuffer>> sounds; ///< More for its folder "audio", by file name.
    OwnSounds own;          ///< What makes it sound like recordings of its own in a race, if it has any.

    AddOnCarFacts facts; ///< For the texts in it. Its name and its key are filled in by filesOf().
};

/// A car like this one of the game ("Dodge_ViperACR_Stock"), with another name. Only its picture isn't taken yet.
[[nodiscard]] Result<NewCar> startFrom(const GameFiles& game, std::string_view donor, const std::string& name);
/// The picture of one that still looks like that, in a light grey if `style` has no paint. (This takes as long as everything else
/// together.)
[[nodiscard]] Image pictureOfStart(const GameFiles& game, const NewCar& car, const PortraitStyle& style);

/// The files of its add-on, with those that explain themselves (AddOnTexts.hpp).
[[nodiscard]] Result<AddOnFiles> filesOf(const NewCar& car, const GameFiles& game);

/// What the files of a car called `name` are called: "nissan_gt_r_r35". The game has no car under this name. Empty when there is no
/// letter or digit in it.
[[nodiscard]] std::string keyFor(const GameFiles& game, std::string_view name);

/// What players read about one of the game's cars: "Dodge Viper ACR".
[[nodiscard]] std::string nameOfCar(const GameFiles& game, const json::Value& car);

/// A picture for the menus by its name in the game's packs, or an empty one.
[[nodiscard]] Image menuPicture(const GameFiles& game, std::string_view name);

} // namespace viewer::games::blur
