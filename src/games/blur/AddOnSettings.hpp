#pragma once
// The settings that an add-on has for the plugins: BlurAddOns.json, BlurCef.json and so on. That is JSON with comments (// and /* */) in it, where names count
// by their letters only. What is changed here is changed in its place, so the comments and the order of the one who wrote it stay.

#include <functional>
#include <string>
#include <string_view>

namespace viewer::games::blur {

/// Whether a file of this name has the settings of an add-on for the plugin BlurAddOns. Upper and lower case are the same.
[[nodiscard]] bool isAddOnSettings(std::string_view name);

/// The name that other add-ons know this one by, out of its BlurAddOns.json. Empty: that of its folder.
[[nodiscard]] std::string idIn(std::string_view settings);

/// Such a file with other names of textures in it: those of its displays, its mirrors and its lamps. `renamed` gets each one as it is written there.
[[nodiscard]] std::string withTextures(std::string_view settings, const std::function<std::string(const std::string&)>& renamed);

/// The settings for a copy of the add-on. Without its id: with it in both, one of them would get another name. And the examples in the comments are for the
/// files as they are called now: "roadster_mirror_left" is "my_car_mirror_left" there.
[[nodiscard]] std::string settingsForCopy(std::string_view settings, std::string_view before, std::string_view now);

} // namespace viewer::games::blur
