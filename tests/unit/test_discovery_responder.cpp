#include "discovery/CastAdvertiser.hpp"
#include "discovery/DiscoveryService.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using titans::discovery::CastAdvertisement;
using titans::discovery::CastAdvertiser;
using titans::discovery::DiscoveryService;
using titans::discovery::DnsSdRecord;

namespace {

using Bytes = std::vector<std::uint8_t>;

void putName(Bytes& out, const std::vector<std::string>& labels) {
    for (const auto& l : labels) {
        out.push_back(static_cast<std::uint8_t>(l.size()));
        out.insert(out.end(), l.begin(), l.end());
    }
    out.push_back(0);
}

Bytes makeQuery(std::uint16_t id, const std::vector<std::string>& name, std::uint16_t type) {
    Bytes q = {static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>(id), 0, 0,
               0, 1, 0, 0, 0, 0, 0, 0};
    putName(q, name);
    q.push_back(static_cast<std::uint8_t>(type >> 8));
    q.push_back(static_cast<std::uint8_t>(type));
    q.push_back(0);
    q.push_back(1); // class IN
    return q;
}

std::uint16_t u16(const Bytes& b, std::size_t pos) {
    return static_cast<std::uint16_t>((b[pos] << 8) | b[pos + 1]);
}

std::uint32_t u32(const Bytes& b, std::size_t pos) {
    return (static_cast<std::uint32_t>(u16(b, pos)) << 16) | u16(b, pos + 2);
}

std::string readName(const Bytes& b, std::size_t& pos) {
    std::string name;
    while (b[pos] != 0) {
        assert((b[pos] & 0xc0) == 0); // responder never compresses
        std::size_t len = b[pos++];
        if (!name.empty()) name += '.';
        name.append(reinterpret_cast<const char*>(&b[pos]), len);
        pos += len;
    }
    ++pos;
    return name;
}

struct Rr {
    std::string name;
    std::uint16_t type;
    std::uint16_t klass;
    std::uint32_t ttl;
    Bytes rdata;
};

struct Parsed {
    std::uint16_t id, flags;
    std::vector<std::string> questions;
    std::vector<Rr> answers, additionals;
};

Parsed parse(const Bytes& b) {
    Parsed p;
    p.id = u16(b, 0);
    p.flags = u16(b, 2);
    const std::uint16_t qd = u16(b, 4), an = u16(b, 6), ns = u16(b, 8), ar = u16(b, 10);
    assert(ns == 0);
    std::size_t pos = 12;
    for (int i = 0; i < qd; ++i) {
        p.questions.push_back(readName(b, pos));
        pos += 4;
    }
    auto readRr = [&]() {
        Rr rr;
        rr.name = readName(b, pos);
        rr.type = u16(b, pos);
        rr.klass = u16(b, pos + 2);
        rr.ttl = u32(b, pos + 4);
        const std::uint16_t len = u16(b, pos + 8);
        pos += 10;
        rr.rdata.assign(b.begin() + static_cast<long>(pos), b.begin() + static_cast<long>(pos + len));
        pos += len;
        return rr;
    };
    for (int i = 0; i < an; ++i) p.answers.push_back(readRr());
    for (int i = 0; i < ar; ++i) p.additionals.push_back(readRr());
    assert(pos == b.size());
    return p;
}

const Rr* find(const std::vector<Rr>& rrs, std::uint16_t type) {
    for (const auto& rr : rrs) if (rr.type == type) return &rr;
    return nullptr;
}

} // namespace

int main() {
    // Responder logic is exercised through a running service bound to 5353
    // (SO_REUSEPORT lets it coexist with avahi-daemon).
    DiscoveryService service;
    DnsSdRecord record;
    record.instanceName = "Titans Cast Receiver-abc123";
    record.hostName = "titans-cast-abc123";
    record.port = 8009;
    record.txt = {{"fn", "Living Room"}, {"id", "abc123"}};
    assert(service.setInterface("127.0.0.1"));
    assert(service.start(record));

    const std::vector<std::string> serviceName = {"_googlecast", "_tcp", "local"};
    const std::vector<std::string> instanceName = {"Titans Cast Receiver-abc123", "_googlecast", "_tcp", "local"};
    const std::vector<std::string> hostName = {"titans-cast-abc123", "local"};

    // 1. Browse (PTR) over multicast: PTR answer + SRV/TXT/A additionals.
    {
        auto reply = service.buildResponse(makeQuery(0x1234, serviceName, 12), false);
        assert(reply);
        Parsed p = parse(*reply);
        assert(p.id == 0 && p.flags == 0x8400 && p.questions.empty());
        assert(p.answers.size() == 1 && p.answers[0].type == 12);
        assert(p.answers[0].klass == 0x0001);   // PTR is shared: no cache-flush bit
        assert(p.answers[0].ttl == 4500);
        std::size_t pos = 0;
        assert(readName(p.answers[0].rdata, pos) == "Titans Cast Receiver-abc123._googlecast._tcp.local");
        const Rr* srv = find(p.additionals, 33);
        const Rr* txt = find(p.additionals, 16);
        const Rr* a = find(p.additionals, 1);
        assert(srv && txt && a);
        assert(srv->klass == 0x8001);           // unique: cache-flush bit set
        assert(u16(srv->rdata, 4) == 8009);
        pos = 6;
        assert(readName(srv->rdata, pos) == "titans-cast-abc123.local");
        const std::string txtData(txt->rdata.begin(), txt->rdata.end());
        assert(txtData.find("fn=Living Room") != std::string::npos);
        assert(a->rdata == (Bytes{127, 0, 0, 1}));
        std::cout << "  PTR browse ok\n";
    }
    // 2. Case-insensitive match; legacy unicast echoes id + question, caps TTL.
    {
        auto reply = service.buildResponse(makeQuery(0xBEEF, {"_GoogleCast", "_TCP", "Local"}, 12), true);
        assert(reply);
        Parsed p = parse(*reply);
        assert(p.id == 0xBEEF);
        assert(p.questions.size() == 1);
        assert(p.answers[0].ttl == 10 && p.answers[0].klass == 0x0001);
        for (const auto& rr : p.additionals) assert(rr.klass == 0x0001 && rr.ttl <= 10);
        std::cout << "  legacy unicast ok\n";
    }
    // 3. Instance SRV and host A lookups (what a resolver does after browsing).
    {
        auto srvReply = service.buildResponse(makeQuery(1, instanceName, 33), false);
        assert(srvReply);
        Parsed p = parse(*srvReply);
        assert(p.answers.size() == 1 && p.answers[0].type == 33);
        auto aReply = service.buildResponse(makeQuery(1, hostName, 1), false);
        assert(aReply);
        Parsed pa = parse(*aReply);
        assert(pa.answers.size() == 1 && pa.answers[0].type == 1);
        auto anyReply = service.buildResponse(makeQuery(1, instanceName, 255), false);
        assert(anyReply && parse(*anyReply).answers.size() == 2); // SRV + TXT
        std::cout << "  SRV/A/ANY lookups ok\n";
    }
    // 4. Things we don't own are ignored; responses are never answered.
    {
        assert(!service.buildResponse(makeQuery(1, {"_airplay", "_tcp", "local"}, 12), false));
        assert(!service.buildResponse(makeQuery(1, hostName, 28), false)); // AAAA
        Bytes response = makeQuery(1, serviceName, 12);
        response[2] = 0x84;
        assert(!service.buildResponse(response, false));
        assert(!service.buildResponse(Bytes{1, 2, 3}, false));
        Bytes truncated = makeQuery(1, serviceName, 12);
        truncated.resize(16);
        assert(!service.buildResponse(truncated, false));
        // Compression pointer loop must not hang.
        Bytes loop = {0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xc0, 12, 0, 12, 0, 1};
        assert(!service.buildResponse(loop, false));
        std::cout << "  ignores foreign/malformed packets ok\n";
    }
    // 5. Announcement carries all four records; goodbye has TTL 0.
    {
        Parsed hello = parse(service.buildAnnouncement(false));
        assert(hello.answers.size() == 4);
        Parsed bye = parse(service.buildAnnouncement(true));
        for (const auto& rr : bye.answers) assert(rr.ttl == 0);
        std::cout << "  announce/goodbye ok\n";
    }
    service.stop();

    // 6. CastAdvertisement mirrors Open Screen's TXT keys and instance naming.
    {
        CastAdvertisement ad;
        ad.friendlyName = "Den TV";
        ad.modelName = "Titans Cast Receiver";
        ad.deviceId = "titans-0123456789abcdef";
        ad.port = 8019;
        assert(ad.instanceName() == "Titans Cast Receiver-titans0123456789abcdef");
        auto txt = ad.txt();
        assert(txt.at("fn") == "Den TV" && txt.at("id") == ad.deviceId);
        assert(txt.at("ve") == "2" && txt.at("ca") == "5" && txt.at("st") == "0");
        assert(txt.at("md") == "Titans Cast Receiver");
        auto args = CastAdvertiser::avahiArguments(ad);
        assert(args[0] == "--service" && args[3] == "_googlecast._tcp" && args[4] == "8019");
        assert(args.size() == 5 + 6);
        CastAdvertisement longName = ad;
        longName.modelName = std::string(80, 'x');
        assert(longName.instanceName().size() == 63);
        std::cout << "  advertisement fields ok\n";
    }

    std::cout << "[PASS] test_discovery_responder\n";
    return 0;
}
