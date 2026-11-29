#include "FakeDriver.h"

#include "AppName.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace App {

using Biscotti::Connect::Command;
using Biscotti::Connect::CommandRequest;
using Biscotti::Connect::Snapshot;
using Biscotti::Connect::Track;
using Biscotti::Connect::eventFor;
using Biscotti::Connect::refusal;

namespace {

Track madeUpTrack(const char* id, const char* title, const char* artist, const char* album, int64_t durationMs)
{
    Track track;
    track.id = id;
    track.title = title;
    track.artist = artist;
    track.album = album;
    track.durationMs = durationMs;
    track.uid = std::string("uid-") + id;
    track.provider = "context";
    return track;
}

std::vector<Track> madeUpTracks()
{
    return {
        madeUpTrack("fake:1", "First Test Track", "Test Artist", "Test Album", 200000),
        madeUpTrack("fake:2", "Second Test Track", "Test Artist", "Test Album", 185000),
        madeUpTrack("fake:3", "Third Test Track", "Another Artist", "Other Album", 240000),
    };
}

} // namespace

FakeDriver::FakeDriver(std::string deviceName, Storage* storage)
    : m_deviceName(std::move(deviceName))
    , m_storage(storage)
{
    m_snapshot.deviceName = kDeviceName;
}

State FakeDriver::state()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_machine.state();
}

void FakeDriver::emit(const char* type)
{
    m_events.push_back(eventFor(type, m_snapshot));
}

void FakeDriver::apply(Event event)
{
    auto before = m_machine.state();
    if (!m_machine.handle(event))
        return;
    m_snapshot.state = stateName(m_machine.state());
    if (m_machine.state() != before || event == Event::PlayRequested)
        emit("state");
}

void FakeDriver::startPairing()
{
    std::lock_guard<std::mutex> locker(m_lock);
    apply(Event::PairingStarted);
    m_snapshot.pairingText = "Open Spotify on your phone and choose " + m_deviceName;
    emit("pairing");
}

void FakeDriver::fail(const std::string& message)
{
    std::lock_guard<std::mutex> locker(m_lock);
    apply(Event::Failed);
    m_snapshot.error = message;
    emit("error");
}

void FakeDriver::simulatePhonePaired()
{
    std::lock_guard<std::mutex> locker(m_lock);
    apply(Event::CredentialReceived);
    apply(Event::Connected);
    m_snapshot.pairingText.clear();
    emit("pairing");
    m_library = madeUpTracks();
    m_snapshot.queue = m_library;
    startTrack(0);
    // Connected, with a track loaded and not playing: the phone picks what to play.
    m_snapshot.positionMs = 0;
}

void FakeDriver::startTrack(size_t index)
{
    m_index = index;
    m_snapshot.hasTrack = !m_library.empty();
    m_snapshot.track = m_library.empty() ? Track() : m_library[index];
    m_snapshot.track.provider.clear();
    m_snapshot.positionMs = 0;
    m_snapshot.queueAt = m_library.empty() ? -1 : static_cast<int>(index);
    emit("queue");
    emit("track");
    emit("position");
}

void FakeDriver::moveTo(int delta)
{
    if (m_library.empty())
        return;
    int count = static_cast<int>(m_library.size());
    int next = static_cast<int>(m_index) + delta;
    if (next < 0 || next >= count) {
        if (m_snapshot.repeat == "off" && delta > 0) {
            startTrack(0);
            apply(Event::Stopped);
            return;
        }
        next = (next + count) % count;
    }
    startTrack(static_cast<size_t>(next));
}

void FakeDriver::tick(uint64_t nowMs)
{
    std::lock_guard<std::mutex> locker(m_lock);
    uint64_t elapsed = m_ticking ? nowMs - m_lastTick : 0;
    m_lastTick = nowMs;
    m_ticking = true;
    if (m_machine.state() != State::Playing || !m_snapshot.hasTrack)
        return;
    m_snapshot.positionMs += static_cast<int64_t>(elapsed);
    if (m_snapshot.sleep.mode == "timer") {
        m_snapshot.sleep.endsInMs -= static_cast<int64_t>(elapsed);
        if (m_snapshot.sleep.endsInMs <= 0) {
            m_snapshot.sleep = Biscotti::Connect::Sleep();
            emit("sleep");
            apply(Event::Paused);
            return;
        }
    }
    if (m_snapshot.positionMs >= m_snapshot.track.durationMs && m_snapshot.sleep.mode == "track") {
        m_snapshot.sleep = Biscotti::Connect::Sleep();
        emit("sleep");
        moveTo(1);
        if (m_machine.state() == State::Playing)
            apply(Event::Paused);
        return;
    }
    if (m_snapshot.positionMs >= m_snapshot.track.durationMs) {
        if (m_snapshot.repeat == "track")
            startTrack(m_index);
        else
            moveTo(1);
        return;
    }
    if (nowMs - m_lastPositionEvent >= 1000) {
        m_lastPositionEvent = nowMs;
        emit("position");
    }
}

bool FakeDriver::command(const CommandRequest& request)
{
    if (!refusal(request).empty())
        return false;
    std::lock_guard<std::mutex> locker(m_lock);
    auto state = m_machine.state();
    bool connected = state == State::Idle || state == State::Playing || state == State::Paused;
    switch (request.command) {
    case Command::Play:
        if (state == State::Paused) {
            apply(Event::Resumed);
            return true;
        }
        return state == State::Idle && m_snapshot.hasTrack && (apply(Event::PlayRequested), true);
    case Command::Pause:
        return state == State::Playing && (apply(Event::Paused), true);
    case Command::Seek:
        if (!connected || !m_snapshot.hasTrack)
            return false;
        m_snapshot.positionMs = std::min<int64_t>(static_cast<int64_t>(request.number), m_snapshot.track.durationMs);
        emit("position");
        return true;
    case Command::Next:
    case Command::Previous:
        if (!connected || m_library.empty())
            return false;
        moveTo(request.command == Command::Next ? 1 : -1);
        return true;
    case Command::Shuffle:
        m_snapshot.shuffle = request.flag;
        emit("mode");
        return true;
    case Command::Repeat:
        m_snapshot.repeat = request.text;
        emit("mode");
        return true;
    case Command::Like: {
        if (!connected)
            return false;
        auto& liked = m_snapshot.liked;
        auto found = std::find(liked.begin(), liked.end(), request.text);
        if (request.flag && found == liked.end())
            liked.push_back(request.text);
        else if (!request.flag && found != liked.end())
            liked.erase(found);
        emit("liked");
        return true;
    }
    // The fake player has no catalog, so nothing on the page can name a context for it, and its
    // queue is its three tracks, which stay. It's the only device, so there's nowhere to transfer to.
    case Command::PlayContext:
    case Command::AddToQueue:
    case Command::RemoveFromQueue:
    case Command::MoveInQueue:
    case Command::ClearQueue:
    case Command::PlayNext:
    case Command::PlayQueued:
    case Command::Transfer:
    case Command::PairWithCode:
    case Command::RetryNow:
    case Command::Video:
        return false;
    case Command::SetSetting: {
        auto& shown = m_snapshot.settings;
        for (auto& name : shown.locked) {
            if (name == request.text)
                return false;
        }
        int value = static_cast<int>(request.number);
        if (request.text == "quality")
            shown.quality = value;
        else if (request.text == "normalize")
            shown.normalize = value == 1;
        else if (request.text == "lyrics")
            shown.lyrics = value == 1;
        else
            shown.gamePad = value == 1;
        emit("settings");
        return true;
    }
    case Command::SleepTimer: {
        if (!connected || !m_snapshot.hasTrack)
            return false;
        int minutes = static_cast<int>(request.number);
        m_snapshot.sleep = Biscotti::Connect::Sleep();
        if (minutes > 0) {
            m_snapshot.sleep.mode = "timer";
            m_snapshot.sleep.minutes = minutes;
            m_snapshot.sleep.endsInMs = static_cast<int64_t>(minutes) * 60000;
        } else if (minutes < 0)
            m_snapshot.sleep.mode = "track";
        emit("sleep");
        return true;
    }
    case Command::ForgetAccount:
        if (m_storage)
            m_storage->wipe();
        apply(Event::Forgotten);
        m_library.clear();
        m_snapshot.queue.clear();
        m_snapshot.hasTrack = false;
        m_snapshot.track = Track();
        m_snapshot.positionMs = 0;
        m_snapshot.pairingText.clear();
        emit("queue");
        emit("track");
        emit("pairing");
        return true;
    }
    return false;
}

Snapshot FakeDriver::snapshot()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_snapshot;
}

std::vector<Biscotti::Connect::Event> FakeDriver::takeEvents()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return std::exchange(m_events, { });
}

} // namespace App
