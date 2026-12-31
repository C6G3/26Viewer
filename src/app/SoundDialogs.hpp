#pragma once

#include "SoundBanks.hpp"

#include <QString>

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

/// A sound that goes away while something still plays it.
struct LeavingSound {
    SoundInfo sound;
    QString player; ///< Who that is.
};
/// Asks `question`: what is to be played in the place of these sounds. That is another one of the `others`, or nothing for silence.
/// Nothing at all: cancelled.
[[nodiscard]] std::optional<Substitutes> askSubstitutes(QWidget* parent, const QString& question, const std::vector<LeavingSound>& leaving,
                                                        const std::vector<SoundInfo>& others);

} // namespace viewer::app
