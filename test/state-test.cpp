// Every state and event pair against a table written out here, apart from the one State.cpp has, so
// a change to either shows. Pairs that aren't in the table must be refused with the state kept.

#include "State.h"
#include "check.h"

#include <string>

using namespace App;

namespace {

struct Legal {
    State from;
    Event event;
    State to;
};

constexpr Legal kLegal[] = {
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

const Legal* legalFor(State from, Event event)
{
    for (auto& row : kLegal) {
        if (row.from == from && row.event == event)
            return &row;
    }
    return nullptr;
}

std::string pair(State from, Event event)
{
    return std::string(stateName(from)) + " + " + eventName(event);
}

} // namespace

int main()
{
    size_t legal = 0, illegal = 0;
    for (auto from : kStates) {
        for (auto event : kEvents) {
            auto expected = legalFor(from, event);
            State to = State::Error;
            bool taken = nextState(from, event, to);
            if (expected) {
                ++legal;
                check(taken && to == expected->to, "a legal pair goes where the table says", pair(from, event));
            } else {
                ++illegal;
                check(!taken, "an illegal pair is refused", pair(from, event));
            }
        }
    }
    check(legal == sizeof(kLegal) / sizeof(kLegal[0]), "every legal row was visited");
    printf("%zu legal pairs, %zu illegal of %zu\n", legal, illegal, legal + illegal);

    // The machine keeps its state on a refusal, and tells its observer about a legal move.
    StateMachine machine;
    int observed = 0;
    State seenFrom = State::Error, seenTo = State::Error;
    machine.setObserver([&](State from, State to, Event) {
        ++observed;
        seenFrom = from;
        seenTo = to;
    });
    check(machine.state() == State::Unpaired, "it starts unpaired");
    check(!machine.handle(Event::Connected) && machine.state() == State::Unpaired && !observed, "a refused event changes nothing");
    check(machine.handle(Event::PairingStarted) && machine.state() == State::Pairing && observed == 1, "a legal event moves it");
    check(seenFrom == State::Unpaired && seenTo == State::Pairing, "the observer got both ends");
    machine.handle(Event::CredentialReceived);
    machine.handle(Event::Connected);
    machine.handle(Event::PlayRequested);
    machine.handle(Event::PlayRequested);
    check(machine.state() == State::Playing && observed == 5, "a move that stays put still tells the observer");
    machine.handle(Event::Failed);
    check(machine.state() == State::Error, "a failure lands in error");
    check(machine.handle(Event::Reset) && machine.state() == State::Unpaired, "reset leaves error");

    // Names the page and the log show.
    check(std::string(stateName(State::Connecting)) == "connecting" && std::string(eventName(Event::CredentialReceived)) == "credentialReceived",
        "state and event names");

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
