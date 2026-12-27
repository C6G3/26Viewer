#pragma once

#include <string>
#include <utility>
#include <vector>

namespace viewer::games::blur {

/// What the texts in a new add-on car have to know about it.
struct AddOnCarFacts {
    std::string name;    ///< "Nissan GT-R (R35)"
    std::string key;     ///< What its files are called: "nissan_gt_r_r35".
    std::string origin;  ///< Where it comes from, to go on a "made from": "the game's Dodge Viper ACR".
    std::string standIn; ///< The game's car that others see without the plugin: "Dodge_ViperACR_Stock".
    std::string engine;  ///< The engine it sounds like: "Dodge V10". Empty: it has its own.
    bool hasOwnSounds = false; ///< There are banks of sounds in it, for its engine or for other things.
    std::string rev;     ///< What its showroom.wav is made of: "the game's sounds for the engine Dodge V10", or empty.
    std::string triggers;  ///< Lines for BlurTriggers.ini that are known already, or empty.
    std::string interior;  ///< The driver's eyes for BlurAdvancedCamera.ini ("0 1.5 0"), or empty.
    std::vector<std::string> notes; ///< What the one who made it should know, for the README.
};

/// The files of an add-on that explain themselves: its settings for each plugin, and a README.txt for every folder. Path in the
/// add-on -> text, with the line ends of Windows.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> addOnTexts(const AddOnCarFacts& car);

} // namespace viewer::games::blur
