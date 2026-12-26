#pragma once

#include "JsonStore.h"
#include "TasSession.h"
#include "WorldState.h"
#include "Updater.h"

#include "bakkesmod/plugin/PluginSettingsWindow.h"
#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/wrappers/GameObject/CarWrapper.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class BakkesTasPlugin final : public BakkesMod::Plugin::BakkesModPlugin,
                              public BakkesMod::Plugin::PluginSettingsWindow {
public:
    void onLoad() override;
    void onUnload() override;
    std::string GetPluginName() override;
    void SetImGuiContext(uintptr_t context) override;
    void RenderSettings() override;

private:
    enum class PendingAction {
        none,
        update,
        load,
        remove,
        removeFolder
    };

    JsonStore store_;
    TasSession session_;
    PluginSettings settings_;
    Updates::Updater updater_;
    JsonStore::FileGroups files_;
    std::array<std::filesystem::path, maxTasPlayers + 1> selectedFiles_;
    std::vector<JsonStore::Path> folders_;
    JsonStore::Path folderFilter_;
    JsonStore::Path saveFolder_;
    JsonStore::Path loadedFile_;
    JsonStore::Path cutFile_;
    std::size_t cutGroup_{};
    std::string newFolderName_;
    char shotSearch_[256]{};
    bool favouritesOnly_{};
    int requestedFileTab_{-1};
    std::filesystem::path actionFile_;
    PendingAction pendingAction_{PendingAction::none};
    std::string newTasName_{"New TAS"};
    std::recursive_mutex stateMutex_;
    std::size_t activePlayer_{};
    int newTasPlayerCount_{1};
    int startFrame_{};
    int timelineSpan_{};
    int timelineFirst_{};
    int historyTarget_{};
    int draftLimit_{};
    bool editingLimit_{};
    bool openNewDialog_{};
    bool openConfirmDialog_{};
    bool newTasAcknowledged_{};
    BallTrackLock ballTrackLock_;
    unsigned int pendingBallTouchPlayers_{};
    WorldState world_;
    bool alternateSpeed_{};
    bool undoChordDown_{};
    bool redoChordDown_{};

    void registerCommands();
    void storageFailure(const StorageError& error);
    void handleInput(CarWrapper car, void* params, const std::string& eventName);
    void handleBallTouch(class BallWrapper ball, void* params);
    void handleBallExploded(class BallWrapper ball, const std::string& eventName);
    void handleBallReset();
    void enqueue(std::function<void()> action);
    void createTas(const std::string& name, int playerCount);
    void startTas();
    void stopTas();
    void updateTas();
    void stopAndUpdate();
    void undoLastTake();
    void redoLastTake();
    void moveHistoryTo(int position);
    void setDiskLimitMb(std::size_t limitMb);
    void toggleSpeed();
    void saveTas();
    void loadTas(const std::filesystem::path& path);
    void deleteFolder(const JsonStore::Path& folder);
    void deleteTas(const std::filesystem::path& path);
    void refreshFiles();
    void changeFavourite(const JsonStore::Path& oldFile, const JsonStore::Path& newFile);
    void moveShot(std::size_t count, JsonStore::Path file, const JsonStore::Path& folder);
    bool folderPicker(const char* id, JsonStore::Path& folder, bool allowAll);
    void setGameSpeed(float speed);
    void applyModeSpeed();
    void notify(const std::string& message, bool error = false);
    void requestConfirmation(PendingAction action, std::filesystem::path file = {});

    void renderControls();
    void renderTimeline();
    void renderTracks(const TasData& tas, bool selectable);
    void renderLoadedTas();
    void renderFiles();
    void renderFileGroup(std::size_t count);
    void renderPluginSettings();
    void renderDialogs();
    void renderNewTasDialog();
    void renderConfirmationDialog();
};
