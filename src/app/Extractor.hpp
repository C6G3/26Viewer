#pragma once

#include "Background.hpp"
#include "Session.hpp"

#include "viewer/core/Export.hpp"

#include <QFuture>
#include <QStringList>

#include <filesystem>
#include <memory>
#include <vector>

namespace viewer::app {

// Taking files out of a game. (The way in: Importer.hpp.)
//
//   Extract  copies files out exactly as the game stores them.
//   Export   turns what it can into files that other programs open: models, textures, drawings, fonts, sounds and
//            data that can be read as text (viewer/core/Export.hpp). What nothing can be made of is copied as it is.

/// Extract: every file of a selection (files, folders, archives), laid out like there.
[[nodiscard]] std::vector<exporting::Item> planExtraction(const std::vector<const VfsNode*>& selection);
/// Export: the same, with what each file can be turned into. A car or a track in one file stays one thing. It looks into every
/// file, so run it on a worker thread; empty when `progress` was cancelled.
[[nodiscard]] std::vector<exporting::Item> planExport(const Session& session, const std::vector<const VfsNode*>& selection, Progress& progress);

/// Which of `items` would take the place of something that is in `folder` already, by their numbers. (They know where they go.)
[[nodiscard]] std::vector<std::size_t> alreadyThere(const std::vector<exporting::Item>& items, const std::filesystem::path& folder);

/// What came of it.
struct ExtractSummary {
    int done = 0;            ///< Files of the game that were taken out.
    int converted = 0;       ///< Those of them that were turned into something else.
    int failed = 0;
    int written = 0;         ///< Files on the disk: there can be several of one.
    std::uint64_t bytes = 0; ///< Size in the game.
    bool canceled = false;
    std::filesystem::path first; ///< The first file that was written.
    QStringList errors;   ///< "file: reason"
    QStringList problems; ///< The same for what is missing in a file that was written.
};

/// Writes `items` into `folder` on several threads. The future reports how far it is (0..items) and can be cancelled; the
/// session is kept alive until it ends.
[[nodiscard]] QFuture<ExtractSummary> startWriting(std::shared_ptr<Session> session, std::vector<exporting::Item> items,
                                                   std::filesystem::path folder, exporting::Formats formats);

} // namespace viewer::app
