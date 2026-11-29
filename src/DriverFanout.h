// One driver shared by several pages, each with its own window.wiiu.connect. A binding's
// takeEvents() empties what it reads, so each page gets a port with its own queue: a pull from any
// port copies the driver's new events into every port, and a catalog answer goes only to the port
// that asked for it. Commands and snapshots go straight to the driver. Engine thread only.

#pragma once

#include "ConnectModel.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace App {

class DriverFanout {
public:
    // A port whose page never polls drops its oldest events past this. A page takes a snapshot
    // when it loads and empties its queue then, so what was dropped is in that.
    static constexpr size_t kMostQueued = 1000;

    DriverFanout(Biscotti::Connect::Driver& source, size_t ports)
        : m_source(source)
    {
        for (size_t i = 0; i < ports; ++i)
            m_ports.push_back(std::make_unique<Port>(*this, i));
    }

    Biscotti::Connect::Driver& port(size_t index) { return *m_ports[index]; }
    size_t ports() const { return m_ports.size(); }
    // A port whose page is gone: its queue is emptied, nothing is copied into it from now on, and an
    // answer still owed to it is dropped. Its Driver stays valid but idle.
    void close(size_t index)
    {
        m_ports[index]->close();
    }
    // How many events a port holds.
    size_t queued(size_t index) const { return m_ports[index]->queued(); }

    // The request id a catalog event answers, from its detail's leading "id", or 0 for none.
    static uint32_t catalogId(const std::string& json)
    {
        static const char kPrefix[] = "{\"id\":";
        if (json.compare(0, sizeof(kPrefix) - 1, kPrefix))
            return 0;
        uint64_t id = 0;
        size_t i = sizeof(kPrefix) - 1;
        bool digits = false;
        for (; i < json.size() && json[i] >= '0' && json[i] <= '9'; ++i) {
            id = id * 10 + static_cast<unsigned>(json[i] - '0');
            if (id > UINT32_MAX)
                return 0;
            digits = true;
        }
        return digits ? static_cast<uint32_t>(id) : 0;
    }

private:
    class Port : public Biscotti::Connect::Driver {
    public:
        Port(DriverFanout& owner, size_t index)
            : m_owner(owner)
            , m_index(index)
        {
        }

        bool command(const Biscotti::Connect::CommandRequest& request) override { return m_owner.m_source.command(request); }
        Biscotti::Connect::Snapshot snapshot() override { return m_owner.m_source.snapshot(); }
        std::vector<Biscotti::Connect::Event> takeEvents() override
        {
            m_owner.pull();
            std::vector<Biscotti::Connect::Event> events(m_queue.begin(), m_queue.end());
            m_queue.clear();
            return events;
        }
        uint32_t catalog(const Biscotti::Connect::CatalogRequest& request) override
        {
            uint32_t id = m_owner.m_source.catalog(request);
            if (id)
                m_owner.m_catalogPorts[id] = m_index;
            return id;
        }

        void close()
        {
            m_closed = true;
            m_queue.clear();
        }
        size_t queued() const { return m_queue.size(); }

        void push(const Biscotti::Connect::Event& event)
        {
            if (m_closed)
                return;
            if (m_queue.size() >= kMostQueued)
                m_queue.pop_front();
            m_queue.push_back(event);
        }

    private:
        DriverFanout& m_owner;
        size_t m_index;
        bool m_closed { false };
        std::deque<Biscotti::Connect::Event> m_queue;
    };

    void pull()
    {
        for (auto& event : m_source.takeEvents()) {
            if (event.type == "catalog") {
                auto asked = m_catalogPorts.find(catalogId(event.json));
                if (asked != m_catalogPorts.end()) {
                    m_ports[asked->second]->push(event);
                    m_catalogPorts.erase(asked);
                    continue;
                }
            }
            for (auto& port : m_ports)
                port->push(event);
        }
    }

    Biscotti::Connect::Driver& m_source;
    std::vector<std::unique_ptr<Port>> m_ports;
    // Catalog requests still waiting on their answer, by id, with the port that asked.
    std::map<uint32_t, size_t> m_catalogPorts;
};

} // namespace App
