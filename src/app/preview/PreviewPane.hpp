#pragma once

#include "../Session.hpp"
#include "../SoundBanks.hpp"
#include "AnimationSupport.hpp"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QList>
#include <QWidget>

#include <memory>

class QLabel;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTreeWidget;

namespace viewer::app {

class AnimationView;
class BackupBanner;
struct EditNotice;
class BusyOverlay;
class DetailsPanel;
class HexPanel;
class HexView;
class ImageView;
class FontView;
class ModelView;
class SoundBankView;
class TextView;
class TextureBrowser;
class VideoView;
struct PlayersResult;
struct PreviewResult;
struct StructureResult;

/// The contents of a PreviewWindow: Preview / Structure / Hex / Properties.
///
/// Selecting a file starts a background job that reads, decompresses and
/// decodes it; stale results (the user already clicked something else) are
/// dropped using a generation counter. Its structure is read when that tab is
/// opened: for a big model it takes as long as the model itself.
class PreviewPane : public QWidget {
    Q_OBJECT
public:
    explicit PreviewPane(QWidget* parent = nullptr);
    ~PreviewPane() override;

    void setSession(std::shared_ptr<Session> session);
    void showNode(const VfsNode* node);
    /// The file shown was written anew: reads it again and swaps what is shown once that is ready. The camera, the
    /// zoom and the place in a text stay as they are.
    void reload();
    /// The file shown is gone: says so. node() is null from then on.
    void showGone();
    /// Whether the file is needed for as long as it is shown (sounds are read when they play), or still being read.
    [[nodiscard]] bool needsFile() const;
    /// The bank of sounds that is shown, or null.
    [[nodiscard]] const std::shared_ptr<const BankContents>& sounds() const noexcept { return m_sounds; }
    /// 0 Preview, 1 Structure, 2 Hex, 3 Properties.
    void setCurrentTab(int tab);
    /// Shows `node` with the Properties tab in front (without changing the
    /// tab used for later files).
    void showProperties(const VfsNode* node);
    [[nodiscard]] const VfsNode* node() const noexcept { return m_node; }
    [[nodiscard]] const std::shared_ptr<Session>& session() const noexcept { return m_session; }

    /// The banner above the file: it isn't backed up, or can't be changed.
    void setEditNotice(const EditNotice& notice);
    /// Disables the banner's button while a backup is running.
    void setBackupInProgress(bool running);
    /// Poses the shown model with the animation file at `virtualPath`, at
    /// `frame` (automation: --animation). False if it can't be used.
    bool showAnimation(const QString& virtualPath, float frame);
    /// Screenshots: "yaw,pitch,zoom[,x,y,z]" for the 3D view (see ModelCanvas::setCamera).
    void setCamera(const QString& spec);
    /// Opens the animation picker for the shown model (its "Animation…" button).
    void chooseAnimation();
    /// Whether something about the file is still being read in the background.
    [[nodiscard]] bool isReading() const;
    /// The textures of the pack that is shown, or null.
    [[nodiscard]] TextureBrowser* shownTextures() const;

signals:
    /// The current node's preview has been fully populated.
    void previewReady();
    /// The user clicked "Back Up Now" on the banner.
    void backupRequested();
    /// The user clicked "Edit" on a text file's preview.
    void editRequested();
    /// The user wants something done with these sounds of the shown bank.
    void soundsRequested(SoundAction action, const QList<int>& sounds);
    /// The view for packs of textures was made, which happens when the first one is shown.
    void texturesMade(TextureBrowser* textures);
    /// The user clicked on another file that this one uses (a model's texture pack).
    void fileRequested(const VfsNode* node);

private:
    enum Tab { PreviewTab, StructureTab, HexTab, PropertiesTab };

    void display(const VfsNode* node, int forcedTab);
    void startReading();
    /// Empties every view, except for those that `next` fills anew.
    void clearViews(const PreviewResult* next = nullptr);
    void showMessage(const QString& message);
    /// Only the tabs that have something in them. Preview and Properties always have.
    void offerTabs(bool preview, bool structure, bool hex);
    void applyResult(std::shared_ptr<const PreviewResult> shown);
    /// The 3D view, made when it is asked for the first time.
    ModelView& modelView();
    /// The same for the textures of a pack.
    TextureBrowser& textures();
    /// Keeps the popup up until the model can be seen: it isn't when it is read, but when the graphics card has it.
    void followModel();
    /// Fills the Structure tab, unless that's done already.
    void showStructure();
    /// Finds out who plays the sounds of the bank that is shown.
    void lookUpPlayers();
    /// The file at `path` in the tree the shown one is in, or in the game; null if there is none.
    [[nodiscard]] const VfsNode* nodeAt(const QString& path) const;
    void fillProperties(const VfsNode* node, const PreviewResult* result);

    std::shared_ptr<Session> m_session;
    const VfsNode* m_node = nullptr;
    quint64 m_generation = 0;
    bool m_waiting = false;   ///< The file is being read, and what comes out will be shown.
    bool m_reloading = false; ///< Until then, what was in it before stays.
    int m_preferredTab = PreviewTab; ///< Last tab the user clicked.
    int m_forcedTab = -1;            ///< One-off tab for the current node (showProperties).
    QFutureWatcher<std::shared_ptr<PreviewResult>>* m_watcher;
    QFutureWatcher<std::shared_ptr<StructureResult>>* m_structureWatcher;
    QFutureWatcher<std::shared_ptr<PlayersResult>>* m_playersWatcher;
    std::shared_ptr<const PreviewResult> m_result; ///< What is shown.
    std::shared_ptr<const BankContents> m_sounds;  ///< The bank in it, with all that is known by now.
    QElapsedTimer m_clock;                         ///< Since the file was chosen.

    QLabel* m_title;
    QLabel* m_subtitle;
    BackupBanner* m_banner;
    BusyOverlay* m_busy; ///< "Loading …" popup over the tabs while a file loads.
    QTabWidget* m_tabs;
    QStackedWidget* m_previewStack;
    DetailsPanel* m_details; ///< Beside it: what a car or a track in one file says about itself.
    QLabel* m_message;
    ImageView* m_image;
    TextureBrowser* m_textures = nullptr; ///< For packs of textures, see textures().
    ModelView* m_model = nullptr; ///< Only for files that may hold a model, see modelView().
    FontView* m_fontView;
    AnimationView* m_animationView;
    AnimationPickerState m_pickerState; ///< Where the animation picker was left for the model shown.
    SoundBankView* m_bankView;
    VideoView* m_video = nullptr; ///< Not before there is a video to show.
    TextView* m_text;
    QTreeWidget* m_structure;
    HexPanel* m_hexPanel;
    HexView* m_hex; ///< m_hexPanel's dump.
    QTreeWidget* m_properties;
};

} // namespace viewer::app
