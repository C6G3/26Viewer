#pragma once

#include "Background.hpp"
#include "Session.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/SoundPlayers.hpp"

#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

/// What can be done with the sounds of a game's bank: songs and other sounds go in, some come out, get another name, or something
/// in the game plays them from now on.
///
/// A bank is played by files somewhere else that call its sounds by name (SoundPlayers). So each of these can be a change in
/// several files that belong together. They only find out what that is; startLinkedChange() (AssetEditor) does it.
namespace viewer::app {

/// The format of `node` if it is a bank with sounds in it. (A plain .wav isn't.)
[[nodiscard]] const SoundBankFormat* bankFormat(const Session& session, const VfsNode& node);

/// The sounds that are in the bank `node` now. None when it can't be read.
[[nodiscard]] std::vector<SoundInfo> soundsOf(const Session& session, const VfsNode& node);

/// Who plays the sounds of the bank `node`. Nothing when that isn't known: the game isn't around it, say.
[[nodiscard]] std::optional<SoundPlayers::Answer> soundPlayers(const Session& session, const VfsNode& node);

/// A bank the way it is shown.
struct BankContents {
    std::shared_ptr<const SoundBank> bank;
    std::optional<SoundPlayers::Answer> played; ///< Nothing when nobody knows who plays them.
    bool canReplace = false;                    ///< Its sounds can get other contents…
    bool canChange = false;                     ///< …and sounds can come, go, and get other names.

    [[nodiscard]] std::vector<const SoundPlayers::Player*> playersOf(std::size_t sound) const;
    /// Whether nothing in the game plays this sound. (False when nobody knows.)
    [[nodiscard]] bool isUnused(std::size_t sound) const { return played && playersOf(sound).empty(); }
};

/// What can be done with sounds of a bank that is shown.
enum class SoundAction { Replace, Rename, Remove, Use };

/// A bank with something done to it, and what goes with that.
struct BankEdit {
    ByteBuffer data;                   ///< The changed bank; empty when it stays as it is…
    std::optional<FilePatch> patch;    ///< …or when it takes no more than this.
    std::vector<PlaceChange> along;    ///< Elsewhere: files that name its sounds.
    int replaced = 0;
    int kept = 0;                      ///< Sounds that stay as they are.
    int joined = 0;                    ///< Songs that are played with the others of the bank from now on.
    int left = 0;                      ///< Songs that are taken out of the list that plays them…
    int songs = 0;                     ///< …and how many it still has.
    QString notJoined;                 ///< Why new songs can't be, when they can't.
    QStringList added;                 ///< The names of new sounds.
    QStringList known;                 ///< Songs that were in the bank already, and stay as they are.
    QStringList failed;                ///< Files that couldn't be used ("name: reason").
    SoundPlayers::Names followed;      ///< Sounds that aren't there any more under this name -> what is played now. Empty: a song that is gone.
    std::vector<SoundInfo> gone;       ///< These songs, as they were.
};

/// Puts sound files of any kind into the bank `node`. A file replaces the sound that has its name (the one Export gives it, or the
/// one a song got when it was put in); others become new sounds if the bank can take them. New songs of a playlist are played with
/// the others at once (SoundPlayers::Answer::isPlaylist). Converting takes a second or two for each song: run it on a worker
/// thread, like all of these.
Result<BankEdit> planBankImport(const Session& session, const VfsNode& node, const QStringList& files, Progress& progress);
/// Sound `index` gets the contents of `file`.
Result<BankEdit> planSoundReplace(const Session& session, const VfsNode& node, std::size_t index, const QString& file);

/// Sound `index` is called `name` from now on, also by what plays it.
Result<BankEdit> planSoundRename(const Session& session, const VfsNode& node, std::size_t index, const QString& name);

/// Whether what plays the one can play the other: a player is made for mono or stereo, and for a loop or not.
[[nodiscard]] bool isSameKind(const SoundInfo& one, const SoundInfo& other) noexcept;
/// What is played in the place of a sound: another sound of the bank by its name, or nothing for silence.
using Substitutes = std::map<std::string, std::optional<std::string>>;
/// Takes sounds out. The songs of a list go out of that, too. For every sound that something else plays, `substitutes` says what is played
/// there from now on.
Result<BankEdit> planSoundRemoval(const Session& session, const VfsNode& node, const std::vector<std::size_t>& sounds, const Substitutes& substitutes);

/// Has a sound played in the place of `instead`. If it is of another kind, it is converted.
Result<BankEdit> planSoundUse(const Session& session, const VfsNode& node, std::size_t index, std::size_t instead);
/// Has songs played with the others of the bank, see SoundPlayers::Answer::isPlaylist.
Result<BankEdit> planSongsUse(const Session& session, const VfsNode& node, const std::vector<std::size_t>& songs);

/// What an edit is for the archive or folder that the bank `node` lies in: BankEdit::data.
[[nodiscard]] PlaceChange ownChange(const VfsNode& node, BankEdit& edit);

/// Another file name for a bank in an archive.
struct BankRename {
    PlaceChange own;
    std::vector<PlaceChange> along; ///< What plays its sounds.
};
Result<BankRename> planBankRename(const Session& session, const VfsNode& node, const QString& name);

// ---- Add-ons -------------------------------------------------------------------------------------------
//
// They can play the game's sounds, too, and don't know about a change in one of its banks. There can be hundreds of them, so nothing here
// opens one before the user has said that they are to be looked at.

/// What add-ons have to know about a change in a bank.
struct AddOnNews {
    std::shared_ptr<const SoundPlayers> players;
    SoundPlayers::Bank bank;                   ///< Under the name that they know.
    QString location;                          ///< Where the bank is in the tree afterwards.
    SoundPlayers::Names sounds;                ///< BankEdit::followed
    std::vector<SoundInfo> gone;               ///< BankEdit::gone
    std::string fileName;                      ///< The bank's new file name; empty when it has kept it.
    std::vector<std::filesystem::path> addOns; ///< Where they are.
};
/// Nothing when the change doesn't matter to an add-on, or when there are none.
[[nodiscard]] std::optional<AddOnNews> newsForAddOns(const Session& session, const VfsNode& node, const BankEdit& edit);
[[nodiscard]] std::optional<AddOnNews> newsForAddOns(const Session& session, const VfsNode& node, const QString& fileName);

/// An add-on that is meant by such news.
struct AddOnUse {
    std::filesystem::path addOn;
    std::vector<std::string> sounds; ///< Those of AddOnNews::sounds that it plays.
};
/// Opens all of them, one after the other. Those that can't be read are left out.
[[nodiscard]] std::vector<AddOnUse> lookThroughAddOns(const AddOnNews& news, Progress& progress);
/// What has to be written so that these add-ons follow. `substitutes` says it for songs that are gone. Silence can need a new sound in the
/// bank `node`.
Result<BankEdit> planAddOnUpdate(const Session& session, const VfsNode& node, const AddOnNews& news, const std::vector<AddOnUse>& uses,
                                 const Substitutes& substitutes);

} // namespace viewer::app
