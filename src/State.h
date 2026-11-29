// What the app is doing, as a table of which event takes which state to which. The pairing, session
// and player code report events and read the state; nothing else sets it.

#pragma once

#include <functional>
#include <string>

namespace App {

enum class State { Unpaired, Pairing, Connecting, Idle, Playing, Paused, Error };

enum class Event {
    // The pairing server and its announcement are up.
    PairingStarted,
    // The pairing server went away with no one signed in.
    PairingStopped,
    // A phone handed over a login, or one was read from storage.
    CredentialReceived,
    // The session with the service is up and this device is on the list.
    Connected,
    // The session dropped, or the service stopped answering.
    Disconnected,
    // A controller asked for playback, or a new track.
    PlayRequested,
    Paused,
    Resumed,
    // The queue ran out, or a controller stopped it.
    Stopped,
    // The account was forgotten.
    Forgotten,
    // An error the code can't carry on from.
    Failed,
    // Try again after an error.
    Retried,
    // Back to the start after an error.
    Reset,
};

constexpr State kStates[] = { State::Unpaired, State::Pairing, State::Connecting, State::Idle, State::Playing, State::Paused, State::Error };
constexpr Event kEvents[] = {
    Event::PairingStarted, Event::PairingStopped, Event::CredentialReceived, Event::Connected, Event::Disconnected,
    Event::PlayRequested, Event::Paused, Event::Resumed, Event::Stopped, Event::Forgotten, Event::Failed, Event::Retried,
    Event::Reset
};

// The name the page gets for the state.
const char* stateName(State);
const char* eventName(Event);

// Where the event takes the state, or false when the event isn't legal there.
bool nextState(State from, Event event, State& to);

class StateMachine {
public:
    using Observer = std::function<void(State from, State to, Event)>;

    State state() const { return m_state; }
    // False, with the state as it was, when the event isn't legal now. The observer runs after a
    // legal event, also for one that leaves the state as it was.
    bool handle(Event);
    void setObserver(Observer observer) { m_observer = std::move(observer); }

private:
    State m_state { State::Unpaired };
    Observer m_observer;
};

} // namespace App
