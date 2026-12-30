#pragma once

#include "SoundBanks.hpp"

#include <QString>

#include <map>
#include <optional>
#include <vector>

class QWidget;

/// Questions about the sounds of a bank.
namespace viewer::app {

/// Asks for another name for sound `index`. Empty: cancelled.
[[nodiscard]] QString askSoundName(QWidget* parent, const BankContents& contents, std::size_t index);

/// What sounds that nothing plays are for: to be played instead of the sound `instead`, or as more songs.
struct SoundUse {
    std::optional<std::size_t> instead;
};
/// Nothing: cancelled.
[[nodiscard]] std::optional<SoundUse> askSoundUse(QWidget* parent, const BankContents& contents, const std::vector<std::size_t>& sounds);

/// Asks what is to be played in the place of `sounds`, which are to be deleted: for each another sound, or nothing for silence.
/// Those that nothing plays are only confirmed. Nothing at all: cancelled.
[[nodiscard]] std::optional<std::map<std::size_t, std::optional<std::size_t>>> askSubstitutes(QWidget* parent, const BankContents& contents,
                                                                                             const std::vector<std::size_t>& sounds);

} // namespace viewer::app
