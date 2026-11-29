#include "State.h"

namespace App {

const char* stateName(State state)
{
    switch (state) {
    case State::Unpaired: return "unpaired";
    case State::Pairing: return "pairing";
    case State::Connecting: return "connecting";
    case State::Idle: return "idle";
    case State::Playing: return "playing";
    case State::Paused: return "paused";
    case State::Error: return "error";
    }
    return "";
}

const char* eventName(Event event)
{
    switch (event) {
    case Event::PairingStarted: return "pairingStarted";
    case Event::PairingStopped: return "pairingStopped";
    case Event::CredentialReceived: return "credentialReceived";
    case Event::Connected: return "connected";
    case Event::Disconnected: return "disconnected";
    case Event::PlayRequested: return "playRequested";
    case Event::Paused: return "paused";
    case Event::Resumed: return "resumed";
    case Event::Stopped: return "stopped";
    case Event::Forgotten: return "forgotten";
    case Event::Failed: return "failed";
    case Event::Retried: return "retried";
    case Event::Reset: return "reset";
    }
    return "";
}

namespace {

struct Transition {
    State from;
    Event event;
    State to;
};

// Every legal move. A state and event that aren't in here are illegal.
constexpr Transition kTransitions[] = {
    { State::Unpaired, Event::PairingStarted, State::Pairing },
    { State::Unpaired, Event::CredentialReceived, State::Connecting },

    { State::Pairing, Event::CredentialReceived, State::Connecting },
    { State::Pairing, Event::PairingStopped, State::Unpaired },
    { State::Pairing, Event::Failed, State::Error },

    { State::Connecting, Event::Connected, State::Idle },
    { State::Connecting, Event::Failed, State::Error },
    { State::Connecting, Event::Forgotten, State::Unpaired },

    { State::Idle, Event::PlayRequested, State::Playing },
    { State::Idle, Event::Disconnected, State::Connecting },
    { State::Idle, Event::Forgotten, State::Unpaired },
    { State::Idle, Event::Failed, State::Error },

    { State::Playing, Event::PlayRequested, State::Playing },
    { State::Playing, Event::Paused, State::Paused },
    { State::Playing, Event::Stopped, State::Idle },
    { State::Playing, Event::Disconnected, State::Connecting },
    { State::Playing, Event::Forgotten, State::Unpaired },
    { State::Playing, Event::Failed, State::Error },

    { State::Paused, Event::PlayRequested, State::Playing },
    { State::Paused, Event::Resumed, State::Playing },
    { State::Paused, Event::Stopped, State::Idle },
    { State::Paused, Event::Disconnected, State::Connecting },
    { State::Paused, Event::Forgotten, State::Unpaired },
    { State::Paused, Event::Failed, State::Error },

    { State::Error, Event::Retried, State::Connecting },
    { State::Error, Event::PairingStarted, State::Pairing },
    { State::Error, Event::Forgotten, State::Unpaired },
    { State::Error, Event::Reset, State::Unpaired },
};

} // namespace

bool nextState(State from, Event event, State& to)
{
    for (auto& transition : kTransitions) {
        if (transition.from == from && transition.event == event) {
            to = transition.to;
            return true;
        }
    }
    return false;
}

bool StateMachine::handle(Event event)
{
    State to;
    if (!nextState(m_state, event, to))
        return false;
    State from = m_state;
    m_state = to;
    if (m_observer)
        m_observer(from, to, event);
    return true;
}

} // namespace App
