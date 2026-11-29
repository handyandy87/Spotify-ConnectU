// TlsConnector over curl in connect-only mode: curl does the name lookup, the TCP connect and the
// TLS handshake with OpenSSL, checks the certificate against kCaBundle and the name, and then hands
// the connection over to curl_easy_send and curl_easy_recv. The dealer's WebSocket runs on top.
// The waits are select on curl's socket, so every read and write keeps its timeout.

#pragma once

#include "Net.h"

namespace App {

class ConsoleTlsConnector : public TlsConnector {
public:
    std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t timeoutMs, std::string& error) override;
};

} // namespace App
