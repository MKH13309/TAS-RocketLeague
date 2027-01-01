#include "JsonCodec.h"
#include "JsonStore.h"

#include <process.h>
#include "TasSession.h"
#include "TrackRoster.h"

#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <sstream>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

TasFrame frame(float player1, float player2 = 0.0f) {
    TasFrame result;
    result.players[0].input.throttle = player1;
    result.players[0].car.rigidBody.location.x = player1;
    result.players[1].input.throttle = player2;
    result.players[1].car.rigidBody.location.x = player2;
    result.ball.location.x = (player1 + player2) * 10.0f;
    return result;
}

void requireFrames(
    const TasSession& session,
    std::size_t player,
    std::initializer_list<float> values
) {
    const auto* tas = session.loaded();
    require(tas != nullptr, "TAS should be loaded");
    require(tas->frames.size() == values.size(), "Frame count mismatch");
    std::size_t index = 0;
    for (const auto value : values) {
        require(
            tas->frames[index].players[player].car.rigidBody.location.x == value,
            "Frame value mismatch"
        );
        ++index;
    }
}

void testHistory() {
    TasSession session;
    TasData tas;
    tas.name = "History test";
    session.setTas(std::move(tas), true);

    ControllerInput neutral{};
    require(session.start(), "Initial recording should start");
    require(session.advance(neutral, {}).recordFrame, "Frame should record");
    session.appendRecordedFrame(frame(1.0f));
    session.appendRecordedFrame(frame(2.0f));
    session.stop();
    require(session.commitTake(0), "First take should commit");
    requireFrames(session, 0, {1.0f, 2.0f});

    require(session.start(1), "Branch replay should start");
    ControllerInput trigger{};
    trigger.Jump = 1;
    const auto branch = session.advance(trigger, {});
    require(branch.recordFrame && branch.beganRecording, "Branch should record");
    session.appendRecordedFrame(frame(9.0f));
    session.stop();
    require(session.commitTake(0), "Second take should commit");
    requireFrames(session, 0, {1.0f, 9.0f});

    require(session.undoLastTake(), "First undo should succeed");
    requireFrames(session, 0, {1.0f, 2.0f});
    require(session.undoLastTake(), "Second undo should succeed");
    requireFrames(session, 0, {});
    require(session.redoLastTake(), "Redo should succeed");
    requireFrames(session, 0, {1.0f, 2.0f});
    require(session.moveHistoryTo(2), "History jump should succeed");
    requireFrames(session, 0, {1.0f, 9.0f});
    require(session.historyDiskBytes() > 0, "History disk usage should be tracked");
}

void testTwoPlayerHistory() {
    TasSession session;
    TasData tas;
    tas.playerCount = 2;
    session.setTas(std::move(tas), true);

    ControllerInput neutral{};
    require(session.start(), "Player 1 recording should start");
    session.appendRecordedFrame(frame(1.0f, -1.0f));
    session.stop();
    require(session.commitTake(0), "Player 1 take should commit");
    require(session.loaded()->recordedPlayers == 1U, "Player 1 mask missing");

    require(session.start(), "Player 2 replay should start");
    ControllerInput trigger{};
    trigger.Jump = 1;
    require(session.advance(trigger, {}).recordFrame, "Player 2 branch should record");
    session.appendRecordedFrame(frame(1.0f, 8.0f));
    session.stop();
    require(session.commitTake(1), "Player 2 take should commit");
    require(session.loaded()->recordedPlayers == 3U, "Both player masks should be set");
    requireFrames(session, 0, {1.0f});
    requireFrames(session, 1, {8.0f});

    require(session.undoLastTake(), "Player 2 undo should succeed");
    require(session.loaded()->recordedPlayers == 1U, "Player 2 mask should undo");
    requireFrames(session, 1, {-1.0f});
    require(session.redoLastTake(), "Player 2 redo should succeed");
    require(session.loaded()->recordedPlayers == 3U, "Player 2 mask should redo");
}

void testMultiCar() {
    TrackRoster live;
    live.add(0);
    for (unsigned id = 1; id <= 9; ++id) {
        live.add(id);
        live.add(id);
    }
    require(live.count == 8 && !live.find(9), "Roster must ignore duplicates and overflow");
    for (std::size_t count = 1; count <= 8; ++count) {
        for (std::size_t active = 0; active < count; ++active) {
            auto bound = live;
            require(bound.select(count, active), "Roster selection failed");
            require(bound.find(1) == active, "Local car must drive active track");
            require(bound.find(active + 1) == 0, "Displaced bot must drive P1");
            require(!bound.find(count + 1), "Extra car must not be controlled");
            auto shuffled = live;
            std::swap(shuffled.ids[1], shuffled.ids[7]);
            require(bound.availableIn(shuffled, active), "Server order changed the tracks");
            shuffled.ids[0] = 90;
            require(!bound.availableIn(shuffled, active), "Local car change ignored");
            if (count > 1) {
                auto missing = live;
                missing.ids[count - 1] = 91;
                require(!bound.availableIn(missing, active), "Missing bot replaced silently");
            }
        }
        TasData tas;
        tas.playerCount = static_cast<int>(count);
        tas.recordedPlayers = (1U << count) - 1;
        TasFrame sample;
        for (std::size_t i = 0; i < count; ++i) {
            tas.startCars[i].boost = static_cast<float>(i + 1);
            sample.players[i].input.steer = static_cast<float>(i) / 8;
            sample.players[i].car.boost = static_cast<float>(i);
            sample.markBallTouch(i);
        }
        tas.frames.push_back(sample);
        auto json = JsonCodec::encodeTas(tas);
        require(json["frames"][0]["players"].size() == count, "Extra track serialized");
        std::ostringstream stream;
        JsonCodec::writeTas(stream, tas);
        require(nlohmann::json::parse(stream.str()) == json, "Streamed save differs");
        const auto decoded = JsonCodec::decodeTas(json);
        require(decoded.recordedPlayers == tas.recordedPlayers, "Lost recorded bits");
        for (std::size_t i = 0; i < count; ++i) {
            require(decoded.startCars[i].boost == i + 1, "Start car lost");
            require(decoded.frames[0].players[i].car.boost == i, "Car lost");
            require(decoded.frames[0].players[i].input.steer == sample.players[i].input.steer,
                    "Input lost");
            require(decoded.frames[0].ballTouchedBy(i), "Touch lost");
        }
        json["player_count"] = 9;
        bool rejected = false;
        try { JsonCodec::decodeTas(json); } catch (const std::exception&) { rejected = true; }
        require(rejected, "Nine cars should be rejected");
    }
    require(!live.select(9, 0) && !live.select(8, 8), "Out of range selection");
}

void testPunchIn() {
    TasData tas;
    tas.playerCount = 8;
    tas.recordedPlayers = 1;
    tas.frames.push_back(frame(1));
    tas.frames.push_back(frame(2));
    auto last = frame(3);
    last.markBallTouch(0);
    tas.frames.push_back(last);
    std::ostringstream stream;
    JsonCodec::writeTas(stream, tas);
    require(nlohmann::json::parse(stream.str()) == JsonCodec::encodeTas(tas), "Multi-frame export");
    TasSession session;
    session.setTas(std::move(tas), false);
    ControllerInput trigger{};
    trigger.Jump = 1;
    require(session.start(1, 7), "Start at frame one");
    require(session.advance(trigger, {}).beganRecording, "P8 should take over");
    auto edited = session.loaded()->frames[1];
    edited.players[7].car.rigidBody.location.x = 8;
    edited.players[7].input.jump = true;
    session.appendRecordedFrame(edited, false);
    session.stop();
    require(!session.commitTake(8), "Invalid track must not commit");
    require(session.keepsTail(7), "Non-diverged punch-in before P1 activity should keep tail");
    require(session.commitTake(7), "P8 commit failed");
    requireFrames(session, 0, {1, 2, 3});
    requireFrames(session, 7, {0, 8, 0});
    require(session.loaded()->frames[2].ballTouchedBy(0), "Lost later touch");
    require(session.loaded()->recordedPlayers == 129, "P8 bit missing");
    require(session.undoLastTake(), "P8 undo failed");
    require(session.loaded()->recordedPlayers == 1, "P8 bit not reverted");
    requireFrames(session, 7, {0, 0, 0});
    require(session.redoLastTake(), "P8 redo failed");
    require(session.loaded()->frames[1].players[7].input.jump, "P8 input missing after redo");

    // Changing the ball path must truncate stale tail frames so neither the
    // ball nor the active car teleports at the end of the take.
    require(session.start(1, 7), "Start ball-diverged take");
    require(session.advance(trigger, {}).beganRecording, "P8 ball-diverged takeover");
    auto diverged = session.loaded()->frames[1];
    diverged.players[7].car.rigidBody.location.x = 9;
    diverged.markBallTouch(7);
    session.appendRecordedFrame(diverged, true);
    session.stop();
    require(!session.keepsTail(7), "Ball-diverged take must truncate tail");
    require(session.commitTake(7), "Ball-diverged commit failed");
    requireFrames(session, 0, {1, 2});
    requireFrames(session, 7, {0, 9});
    require(session.loaded()->frames[1].ballTouchedBy(7), "P8 touch missing");
    require(session.undoLastTake(), "Undo ball-diverged take failed");
    requireFrames(session, 0, {1, 2, 3});
    require(session.loaded()->frames[2].ballTouchedBy(0), "Undo did not restore truncated tail");

    // A short take with no later inputs or touches from other players must
    // also truncate instead of leaving stale frames at the end.
    require(session.start(2, 0), "Start extension");
    require(session.advance(trigger, {}).beganRecording, "Start extension take");
    session.appendRecordedFrame(frame(3), true);
    session.appendRecordedFrame(frame(4), true);
    session.stop();
    require(session.commitTake(0), "Extend run");
    requireFrames(session, 0, {1, 2, 3, 4});

    require(session.start(2, 0), "Start short ending redo");
    require(session.advance(trigger, {}).beganRecording, "Short ending redo takeover");
    session.appendRecordedFrame(frame(5), false);
    session.stop();
    require(!session.keepsTail(0), "Take without later other-player activity must truncate");
    require(session.commitTake(0), "Short ending redo commit failed");
    requireFrames(session, 0, {1, 2, 5});
    require(session.undoLastTake(), "Undo short ending redo failed");
    requireFrames(session, 0, {1, 2, 3, 4});

    require(session.moveHistoryTo(0), "Undo to start");
    requireFrames(session, 0, {1, 2, 3});
    require(session.moveHistoryTo(2), "Redo extension");
    requireFrames(session, 7, {0, 8, 0, 0});
    require(session.start(0, 6), "Restart");
    require(!session.moveHistoryTo(0), "History should be locked during replay");
    require(session.advance(trigger, {}).beganRecording, "Start empty take");
    session.stop();
    require(!session.commitTake(6), "Empty take recorded a track");
    session.discardTake();
}

void testFileSave() {
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / ("tas-save-test-" + std::to_string(_getpid()));
    require(fs::create_directory(root), "Test directory unavailable");
    JsonStore store(root);
    std::string error;
    TasData tas;
    tas.name = "Eight cars";
    tas.playerCount = 8;
    const auto path = store.save(tas, error);
    require(!path.empty() && store.load(path, error).has_value(), "Empty TAS save failed");
    tas.frames.push_back({});
    tas.frames.push_back({});
    TasFrame jumping;
    jumping.players[7].input.jump = true;
    tas.frames.push_back(jumping);
    require(store.save(tas, error) == path, "Replacing existing file failed");
    const auto loaded = store.load(path, error);
    require(loaded && loaded->frames.size() == 3 && loaded->frames[2].players[7].input.jump,
            "Streamed file did not round-trip");
    TasSession session;
    session.setTas(std::move(tas), false);
    ControllerInput trigger{};
    trigger.Jump = 1;
    require(session.start() && session.advance(trigger, {}).beganRecording, "Edit saved shot");
    session.appendRecordedFrame(frame(99));
    session.stop();
    require(session.commitTake() && session.canUndo(), "Commit unsaved edit");
    require(session.start() && session.advance(trigger, {}).beganRecording, "Start pending take");
    session.appendRecordedFrame(frame(100));
    session.clear();
    require(!session.loaded() && !session.isRunning() && !session.hasPendingTake() &&
            !session.pendingFrames() && !session.historyLength(), "Unload retained session state");
    const auto saved = store.load(path, error);
    require(saved && saved->frames.size() == 3 && saved->frames[0].players[0].input.throttle == 0 &&
            saved->frames[2].players[7].input.jump, "Unsaved edits changed saved shot");
    tas = TasData{};
    tas.name = "SETTINGS";
    require(store.save(tas, error).empty(), "Settings path was not protected");
    fs::remove(path);
    fs::remove(root);
}

void testFileGroups() {
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / ("tas-group-test-" + std::to_string(_getpid()));
    require(fs::create_directory(root), "Test directory unavailable");
    JsonStore store(root);
    std::string error;
    TasData tas;
    for (int i = 1; i <= 8; ++i) {
        tas.playerCount = i;
        tas.name = "Run" + std::to_string(i);
        require(!store.save(tas, error).empty(), "Could not save group fixture");
    }
    tas.frames.push_back({});
    tas.frames.push_back({});
    std::ofstream(root / "Old eight.json") << JsonCodec::encodeTas(tas).dump(2);
    std::ofstream(root / "Old solo.json") << R"({"frames":[{"car":{}}],"schema_version":2})";
    std::ofstream(root / "Empty solo.json") << R"({"frames":[],"schema_version":2})";
    std::ofstream(root / "Broken.json") << "{";
    std::ofstream(root / "Unsupported.json") << R"({"player_count":9})";
    require(store.saveSettings({}, error), "Could not save test settings");
    auto groups = store.list(error);
    require(error.empty(), "Could not scan grouped files");
    require(groups[0].size() == 2, "Unrecognized files must remain accessible");
    require(groups[1].size() == 3, "Legacy one-car runs missing");
    require(groups[8].size() == 2 && groups[8].front().filename() == "Old eight.json",
            "Older eight-car run missing or unsorted");
    for (std::size_t count = 1; count <= 8; ++count) {
        require(groups[count].back().filename() == ("Run" + std::to_string(count) + ".json"),
                "Run listed under the wrong player count");
        if (count > 1 && count < 8) require(groups[count].size() == 1, "Incorrect group size");
    }
    tas.name = "Run2";
    tas.playerCount = 4;
    require(!store.save(tas, error).empty(), "Could not re-save with a new count");
    groups = store.list(error);
    require(groups[2].empty() && groups[4].size() == 2, "Refresh kept stale player count");
    for (const auto& group : groups) {
        for (const auto& file : group) fs::remove(file);
    }
    fs::remove(root / "settings.json");
    fs::remove(root);
}

void testShotLibrary() {
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / ("tas-library-test-" + std::to_string(_getpid()));
    require(fs::create_directory(root), "Test library unavailable");
    JsonStore store(root);
    std::string error;
    const auto passes = store.createFolder(root, "Passes", error);
    const auto nested = store.createFolder(passes, "Finals", error);
    require(!passes.empty() && !nested.empty(), "Create nested folders");
    require(store.createFolder(root, "..", error).empty(), "Parent traversal accepted");
    require(store.createFolder(root, "one/two", error).empty(), "Embedded separator accepted");
    error.clear();
    TasData tas;
    tas.name = "Double Tap";
    tas.playerCount = 8;
    const auto first = store.save(tas, error);
    const auto second = store.save(tas, error, passes);
    require(!first.empty() && !second.empty(), "Same name in different folders");
    require(store.moveShot(first, passes, error).empty() && fs::exists(first) &&
            fs::exists(second), "Move overwrote another shot");
    require(store.save(tas, error, passes, &first).empty(), "Save overwrote another shot");
    require(store.moveShot(first, root.parent_path(), error).empty(), "Escaped library");
    error.clear();
    PluginSettings settings;
    settings.checkUpdates = false;
    require(store.changeFavourite(settings, {}, second, error), "Could not favourite");
    auto restored = JsonStore(root).loadSettings(error);
    require(restored && restored->favourites.contains("Passes/Double Tap.json") &&
            !restored->favourites.contains("Double Tap.json") && restored->checkUpdates,
            "Favourite lost or unrelated setting changed");
    const auto moved = store.moveShot(second, nested, error);
    require(!moved.empty() && store.changeFavourite(settings, second, moved, error),
            "Move favourite failed");
    restored = store.loadSettings(error);
    require(restored && restored->favourites.size() == 1 &&
            restored->favourites.contains("Passes/Finals/Double Tap.json"), "Favourite did not follow");
    std::vector<fs::path> folders;
    const auto groups = store.list(error, &folders);
    require(folders.size() == 3 && groups[8].size() == 2 && groups[0].empty(),
            "Nested library not grouped correctly");
    require(store.matches(moved, {}, "finALS") && store.matches(moved, nested, "ble ta") &&
            !store.matches(first, nested, "") && !store.matches(moved, passes, "double") &&
            !store.matches(moved, {}, "miss"), "Library search or filter mismatch");
    require(!store.deleteFolder(passes, error) && fs::exists(nested), "Deleted nested folder");
    require(!store.deleteFolder(nested, error) && fs::exists(moved), "Deleted nonempty folder");
    require(!store.deleteFolder(moved, error), "Deleted shot as folder");
    require(!store.deleteFolder(root.parent_path(), error), "Accepted outside folder");
    error.clear();
    require(store.load(moved, error).has_value(), "Load moved shot");
    require(store.erase(moved, error) && store.changeFavourite(settings, moved, {}, error),
            "Remove favourite");
    restored = store.loadSettings(error);
    require(restored && restored->favourites.empty(), "Deleted favourite still listed");
    fs::remove(first);
    fs::remove(root / "settings.json");
    require(store.deleteFolder(nested, error) && !fs::exists(nested), "Delete empty nested folder");
    require(store.deleteFolder(passes, error) && !fs::exists(passes), "Delete empty folder");
    require(!store.deleteFolder(root, error) && fs::exists(root), "Deleted library root");
    fs::remove(root);
}

void testSettings() {
    auto json = JsonCodec::encodeSettings({});
    json.erase("favourites");
    json.erase("check_updates");
    json.erase("auto_install");
    json.erase("history_limit_mb");
    const auto legacy = JsonCodec::decodeSettings(json);
    require(legacy.checkUpdates && !legacy.autoInstall, "Old settings opted in to installs");
    require(legacy.historyLimitMb == defaultHistoryLimitMb, "Default history limit mismatch");
    json["auto_install"] = true;
    json["history_limit_mb"] = 1024;
    const auto updated = JsonCodec::decodeSettings(json);
    require(updated.autoInstall, "Opt-in lost");
    require(updated.historyLimitMb == 1024, "History limit did not round-trip");
    json["history_limit_mb"] = 0;
    require(JsonCodec::decodeSettings(json).historyLimitMb == minHistoryLimitMb, "History min clamp failed");
    json["history_limit_mb"] = maxHistoryLimitMb + 1;
    require(JsonCodec::decodeSettings(json).historyLimitMb == maxHistoryLimitMb, "History max clamp failed");
    json["check_updates"] = false;
    require(!JsonCodec::decodeSettings(json).autoInstall, "Updates should be disabled");
}

void testHistoryDiskLimit() {
    constexpr std::size_t oneMb = 1024ULL * 1024ULL;
    const std::size_t framesPerTake = (800ULL * 1024ULL) / sizeof(TasFrame) + 1;
    TasSession session;
    require(session.historyLimitMb() == defaultHistoryLimitMb, "Initial limit should be 512 MB");
    require(session.setHistoryLimitMb(0) == 0 && session.historyLimitMb() == minHistoryLimitMb,
            "Minimum limit clamp failed");
    require(session.setHistoryLimitMb(maxHistoryLimitMb + 10) == 0 &&
            session.historyLimitMb() == maxHistoryLimitMb,
            "Maximum limit clamp failed");

    session.setHistoryLimitMb(16);
    TasData tas;
    session.setTas(std::move(tas), true);
    ControllerInput trigger{};
    trigger.Jump = 1;
    const auto commitTakeWithMarker = [&](float marker, bool initial) {
        require(session.start(0), "Take should start");
        if (!initial) {
            require(session.advance(trigger, {}).beganRecording, "Take should begin recording");
        }
        const auto sample = frame(marker);
        for (std::size_t i = 0; i < framesPerTake; ++i) {
            session.appendRecordedFrame(sample);
        }
        session.stop();
        require(session.commitTake(0), "Take should commit");
    };

    commitTakeWithMarker(1.0f, true);
    commitTakeWithMarker(2.0f, false);
    commitTakeWithMarker(3.0f, false);
    commitTakeWithMarker(4.0f, false);
    require(session.historyLength() == 4, "Expected four revisions");
    require(session.historyDiskBytes() > 2 * oneMb, "Expected over 2 MB of history");
    require(session.setHistoryLimitMb(1) == 3, "Expected three oldest undo revisions trimmed");
    require(session.historyPosition() == 1, "One undo revision should remain");
    require(session.historyDiskBytes() <= oneMb, "History should fit inside 1 MB");
    require(session.undoLastTake(), "Remaining undo revision should work");
    require(session.loaded()->frames[0].players[0].car.rigidBody.location.x == 3.0f,
            "Most recent undo revision should be preserved");

    session.setHistoryLimitMb(16);
    session.setTas(TasData{}, true);
    commitTakeWithMarker(1.0f, true);
    commitTakeWithMarker(2.0f, false);
    commitTakeWithMarker(3.0f, false);
    commitTakeWithMarker(4.0f, false);
    require(session.undoLastTake() && session.undoLastTake(), "Expected two undos");
    require(session.historyPosition() == 2 && session.historyLength() == 4,
            "Expected two undo and two redo entries");
    require(session.setHistoryLimitMb(1) == 3, "Expected oldest undo and both redos trimmed");
    require(session.historyPosition() == 1 && session.historyLength() == 1,
            "Only the last undo entry should remain");
    require(session.historyDiskBytes() <= oneMb, "Trimmed redo history should fit inside 1 MB");
    require(session.loaded()->frames[0].players[0].car.rigidBody.location.x == 2.0f,
            "Current revision should remain intact");
}

void testTimeline() {
    using Signal = TasSession::Signal;
    TasSession session;
    require(!session.firstActivity(0, Signal::input) && !session.timelineLength(), "Empty timeline");
    TasData tas;
    tas.playerCount = 8;
    tas.recordedPlayers = 1U;
    for (int i = 0; i < 250; ++i) {
        TasFrame sample;
        sample.players[1].input.steer = .02f;
        sample.players[1].car.rigidBody.velocity.x = 2;
        if (i == 0) sample.players[0].input.throttle = 1;
        if (i == 73) sample.players[0].car.rigidBody.velocity.y = 100;
        if (i == 75) sample.markBallTouch(0);
        if (i == 249) sample.players[0].input.jump = true;
        tas.frames.push_back(sample);
    }
    session.setTas(std::move(tas), false);
    require(session.firstActivity(0, Signal::input) == 0 &&
            session.firstActivity(0, Signal::motion) == 73, "Wrong first activity");
    require(!session.firstActivity(1, Signal::input) && !session.firstActivity(1, Signal::motion),
            "Idle noise became activity");
    require(!session.timelineActivity(0,75).touch && session.timelineActivity(75,76).touch == 1,
            "Touch leaked across boundary");
    ControllerInput trigger{};
    trigger.Jump = 1;
    require(session.start(73, 7) && session.advance(trigger, {}).beganRecording, "Timeline punch in");
    for (int i = 0; i < 4; ++i) {
        TasFrame sample;
        if (i == 1) sample.players[7].input.holdingBoost = true;
        if (i == 2) sample.players[7].car.rigidBody.angularVelocity.z = 1;
        session.appendRecordedFrame(sample, false);
    }
    const auto checkEdit = [&] {
        const auto all = session.timelineActivity(0, 250);
        require(session.timelineLength() == 250 && all.motion == 128 && !all.touch &&
                all.input == 129, "Timeline overlay kept replaced activity");
        require(session.firstActivity(7, Signal::input) == 74 &&
                session.firstActivity(7, Signal::motion) == 75, "Lost P8 activity");
        require(session.timelineActivity(249,250).input == 1, "Missing shared tail");
    };
    checkEdit();
    session.stop();
    require(session.commitTake(7), "Timeline commit");
    checkEdit();
    require(session.undoLastTake() && session.timelineActivity(0,250).touch == 1 &&
            !session.firstActivity(7, Signal::input), "Undo timeline");
    require(session.redoLastTake(), "Redo timeline");
    checkEdit();

    // Once the take diverges the ball path, live timeline preview and commit
    // must both drop stale frames after the take.
    require(session.start(73, 7) && session.advance(trigger, {}).beganRecording, "Ball touch timeline");
    for (int i = 0; i < 4; ++i) {
        TasFrame sample;
        if (i == 1) sample.players[7].input.holdingBoost = true;
        if (i == 2) sample.players[7].car.rigidBody.angularVelocity.z = 1;
        if (i == 3) sample.markBallTouch(7);
        session.appendRecordedFrame(sample, i == 3);
    }
    require(session.timelineLength() == 77 && !session.timelineActivity(77, 250).input &&
            session.timelineActivity(0, 77).touch == 128, "Ball-diverged preview kept stale tail");
    session.stop();
    require(session.commitTake(7), "Ball-diverged timeline commit");
    require(session.timelineLength() == 77 && session.timelineActivity(0, 77).touch == 128,
            "Ball-diverged commit kept stale tail");
    require(session.undoLastTake() && session.timelineLength() == 250,
            "Undo ball-diverged timeline failed");

    auto solo = *session.loaded();
    solo.playerCount = 1;
    session.setTas(std::move(solo), false);
    require(session.start(10) && session.advance(trigger, {}).beganRecording, "Solo edit");
    session.appendRecordedFrame({});
    require(session.timelineLength() == 11 && !session.timelineActivity(11,250).input,
            "Solo overlay retained old tail");
    session.stop();
    session.discardTake();
    require(session.timelineLength() == 250, "Discard did not restore timeline");
}

void testDiskWindows() {
    constexpr std::size_t mb = 1024 * 1024;
    constexpr auto perBlock = 65536 / sizeof(TasFrame);
    constexpr auto boundary = 64 * perBlock;
    TasSession session;
    TasData tas;
    tas.playerCount = 8;
    session.setTas(std::move(tas), true);
    const auto& frames = session.loaded()->frames;
    require(session.start(), "Disk take should start");
    for (std::size_t i = 0; i < boundary * 2 + 5; ++i) {
        session.appendRecordedFrame(frame(static_cast<float>(i)));
    }
    require(frames.reservedBytes() == 12 * mb, "Unexpected disk allocation");
    session.stop();
    require(session.commitTake(), "Long take should commit");
    ControllerInput trigger{};
    trigger.Jump = 1;
    require(session.start(boundary - 2), "Seek to file boundary");
    require(session.advance({}, {}).replayFrame->players[0].input.throttle == boundary - 2,
        "Replay before boundary failed");
    require(session.advance(trigger, {}).beganRecording, "Punch in at file boundary");
    for (std::size_t i = 0; i < perBlock + 2; ++i) {
        auto f = frames[boundary - 1 + i];
        f.players[7].input.jump = true;
        session.appendRecordedFrame(f);
    }
    session.stop();
    require(session.commitTake(7), "Disk punch-in failed");
    for (int pass = 0; pass < 3; ++pass) {
        for (auto i = frames.size(); i-- > 0;) {
            const auto f = frames[i];
            require(f.players[0].input.throttle == static_cast<float>(i), "Disk seek mismatch");
            require(f.players[7].input.jump == (pass != 1 && i >= boundary - 1 &&
                i <= boundary + perBlock), "Disk edit mismatch");
        }
        if (pass == 0) require(session.undoLastTake(), "Disk undo failed");
        if (pass == 1) require(session.redoLastTake(), "Disk redo failed");
    }
    require(session.start() && session.advance(trigger, {}).beganRecording, "Start discard");
    for (std::size_t i = 0; i < boundary; ++i) session.appendRecordedFrame({});
    require(frames.reservedBytes() == 16 * mb, "Missing pending allocation");
    session.stop();
    session.discardTake();
    require(frames.reservedBytes() == 12 * mb, "Pending allocation retained");
    session.clear();
}

void testBallTrackLock() {
    BallTrackLock lock;
    lock.reset(true);
    require(!lock.released, "Reference ball should start locked");
    lock.release();
    require(lock.released, "Active-player touch should release ball");
    lock.reset(false);
    require(lock.released, "New recording should start with a live ball");

    TasFrame reference;
    reference.markBallTouch(0);
    require(reference.ballTouchedBy(0), "Player 1 touch ownership missing");
    require(!reference.ballTouchedBy(1), "Player 2 touch ownership was invented");
    lock.reset(true);
    if (reference.ballTouchedBy(1)) {
        lock.release();
    }
    require(!lock.released, "Other-player hit should remain locked");
    if (reference.ballTouchedBy(0)) {
        lock.release();
    }
    require(lock.released, "Edited-player old hit should release the reference");
}

void testJson() {
    TasData source;
    source.name = "Two-player test";
    source.playerCount = 2;
    source.recordedPlayers = 3;
    source.expected.mode = "exhibition";
    source.expected.map = "Stadium_P";
    source.expected.hitbox = "Octane";
    source.startCars[1].rigidBody.location.x = 25.0f;
    auto sample = frame(4.0f, 7.0f);
    sample.markBallTouch(1);
    sample.ballHidden = true;
    source.frames.push_back(sample);

    const auto encoded = JsonCodec::encodeTas(source);
    require(encoded["frames"][0].value("ball_hidden", false), "Ball hidden flag not encoded");
    const auto decoded = JsonCodec::decodeTas(encoded);
    require(decoded.schemaVersion == 4, "Schema 4 was not used");
    require(decoded.playerCount == 2, "Player count was not preserved");
    require(decoded.recordedPlayers == 3U, "Recorded track mask was not preserved");
    require(decoded.startCars[1].rigidBody.location.x == 25.0f, "Player 2 start missing");
    require(decoded.frames[0].players[1].input.throttle == 7.0f, "Player 2 frame missing");
    require(decoded.frames[0].ballTouchedBy(1), "Touch ownership was not preserved");
    require(decoded.frames[0].ballHidden, "Ball hidden state was not preserved");

    auto legacy = encoded;
    legacy["schema_version"] = 2;
    legacy.erase("player_count");
    legacy.erase("recorded_players");
    legacy["start"]["car"] = legacy["start"]["players"][0];
    legacy["start"].erase("players");
    for (auto& legacyFrame : legacy["frames"]) {
        legacyFrame["input"] = legacyFrame["players"][0]["input"];
        legacyFrame["car"] = legacyFrame["players"][0]["car"];
        legacyFrame.erase("players");
        legacyFrame.erase("ball_touch_players");
        legacyFrame.erase("ball_hidden");
    }
    const auto migrated = JsonCodec::decodeTas(legacy);
    require(migrated.playerCount == 1, "Schema 2 should migrate as single-player");
    require(migrated.schemaVersion == 4, "Schema 2 should migrate to schema 4");
    require(migrated.frames[0].ballTouchedBy(0), "Legacy touch was not inferred");
    require(!migrated.frames[0].ballHidden, "Legacy ball should default to visible");
}
}

int main() {
    try {
        testHistory();
        testTwoPlayerHistory();
        testMultiCar();
        testPunchIn();
        testFileSave();
        testFileGroups();
        testShotLibrary();
        testSettings();
        testHistoryDiskLimit();
        testTimeline();
        testDiskWindows();
        testBallTrackLock();
        testJson();
        std::cout << "TAS core tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
