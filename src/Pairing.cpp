#include "Pairing.h"

namespace App {

Pairing::Pairing(UdpMulticastSocket& udp, TcpListener& listener, Clock& clock, Random& random, Storage& storage,
    StateMachine& machine, Options options, Callbacks callbacks)
    : m_udp(udp)
    , m_listener(listener)
    , m_clock(clock)
    , m_random(random)
    , m_storage(storage)
    , m_machine(machine)
    , m_options(std::move(options))
    , m_callbacks(std::move(callbacks))
{
}

Pairing::~Pairing()
{
    stop();
}

void Pairing::log(const std::string& line)
{
    if (m_callbacks.log)
        m_callbacks.log(line);
}

void Pairing::setText(const std::string& text)
{
    m_text = text;
    if (m_callbacks.pairingText)
        m_callbacks.pairingText(text);
}

bool Pairing::start()
{
    bool keyed = m_options.privateKey.empty() ? m_dh.generate(m_random)
                                              : m_dh.setPrivateKey(m_options.privateKey.data(), m_options.privateKey.size());
    bool unsaved = false;
    m_deviceId = loadDeviceId(m_storage, m_random, &unsaved);
    if (!keyed || m_deviceId.empty()) {
        log("pairing: no random for the key or the device id");
        return false;
    }
    if (unsaved)
        log("pairing: couldn't save the device id, so the next start makes a new one");
    m_info.deviceId = m_deviceId;
    m_info.remoteName = m_options.deviceName;
    m_handler = std::make_unique<ZeroconfHandler>(m_dh, m_info);
    m_handler->setLog(m_callbacks.log);
    m_handler->onLogin([this](LoginMaterial& login) {
        State to;
        if (nextState(m_machine.state(), Event::CredentialReceived, to))
            m_machine.handle(Event::CredentialReceived);
        setText("Signing in");
        if (m_callbacks.login)
            m_callbacks.login(login);
    });
    m_handler->onFailure([this](BlobError) {
        if (m_machine.state() == State::Pairing)
            setText("That didn't work. Choose " + m_options.deviceName + " in Spotify on your phone again.");
    });

    m_http = std::make_unique<HttpServer>(m_listener, m_clock, [this](const HttpRequest& request) { return m_handler->handle(request); });
    m_http->setLog(m_callbacks.log);
    if (!m_http->start(m_options.httpPort))
        return false;

    MdnsService service;
    service.instance = m_options.deviceName;
    service.type = "_spotify-connect._tcp";
    service.host = "wiiu-" + m_deviceId.substr(0, 6);
    service.address = m_options.address;
    service.port = m_http->port();
    service.txt = { "VERSION=1.0", "CPath=" + m_info.path, "Stack=SP" };
    m_mdns = std::make_unique<MdnsResponder>(m_udp, m_clock, m_random, service, m_options.mdnsPort, m_options.mdnsGroup);
    m_mdns->setLog(m_callbacks.log);
    m_mdns->setJoinOnAddress(m_options.mdnsJoinOnAddress);
    m_mdnsUp = m_mdns->start();

    log("pairing: device id " + std::to_string(m_deviceId.size()) + " hex characters, public key "
        + std::to_string(m_dh.publicKey().size()) + " bytes, http port " + std::to_string(m_http->port()));
    m_machine.handle(Event::PairingStarted);
    setText("Open Spotify on your phone and choose " + m_options.deviceName);
    return true;
}

void Pairing::step(uint32_t waitMs)
{
    if (!m_http)
        return;
    uint32_t half = waitMs / 2;
    if (m_mdnsUp)
        m_mdns->step(half);
    m_http->step(waitMs - (m_mdnsUp ? half : 0));
}

bool Pairing::findable() const
{
    return !m_mdnsUp || (m_mdns && m_mdns->announced());
}

void Pairing::setEager(bool eager)
{
    if (m_mdns && m_mdnsUp)
        m_mdns->setEager(eager);
}

void Pairing::setAddress(const std::string& address)
{
    if (m_mdns && m_mdnsUp)
        m_mdns->setAddress(address);
}

void Pairing::stop()
{
    if (m_mdns && m_mdnsUp)
        m_mdns->stop();
    m_mdnsUp = false;
    if (m_http)
        m_http->stop();
    m_mdns.reset();
    m_http.reset();
    m_handler.reset();
    if (m_machine.state() == State::Pairing)
        m_machine.handle(Event::PairingStopped);
}

} // namespace App
