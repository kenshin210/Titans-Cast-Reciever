#include "discovery/DiscoveryService.hpp"

#include <arpa/inet.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <sstream>

namespace titans::discovery {

namespace {

using Labels = std::vector<std::string>;

constexpr const char* kMdnsGroup = "224.0.0.251";
constexpr std::uint16_t kMdnsPort = 5353;
constexpr std::uint16_t kClassIn = 0x0001;
constexpr std::uint16_t kCacheFlush = 0x8000;
constexpr std::uint32_t kHostTtl = 120;     // RFC 6762 §10: host records
constexpr std::uint32_t kServiceTtl = 4500; // RFC 6762 §10: other records
constexpr std::uint32_t kLegacyMaxTtl = 10; // RFC 6762 §6.7

void appendUint16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    out.push_back(static_cast<std::uint8_t>(value & 0xff));
}

void appendUint32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xff));
    }
}

Labels splitName(const std::string& dotted) {
    Labels labels;
    std::stringstream ss(dotted);
    std::string label;
    while (std::getline(ss, label, '.')) {
        if (!label.empty()) labels.push_back(label);
    }
    return labels;
}

void appendLabels(std::vector<std::uint8_t>& out, const Labels& labels) {
    for (const std::string& label : labels) {
        const std::size_t len = std::min<std::size_t>(label.size(), 63);
        out.push_back(static_cast<std::uint8_t>(len));
        out.insert(out.end(), label.begin(), label.begin() + static_cast<long>(len));
    }
    out.push_back(0);
}

bool readLabels(const std::vector<std::uint8_t>& packet, std::size_t& pos, Labels& labels) {
    labels.clear();
    std::size_t resume = 0;
    bool jumped = false;
    for (unsigned int hops = 0; hops < 128; ++hops) {
        if (pos >= packet.size()) return false;
        const std::uint8_t length = packet[pos++];
        if (length == 0) {
            if (jumped) pos = resume;
            return true;
        }
        if ((length & 0xc0) == 0xc0) {
            if (pos >= packet.size()) return false;
            const std::size_t offset = (static_cast<std::size_t>(length & 0x3f) << 8) | packet[pos++];
            if (!jumped) resume = pos;
            jumped = true;
            pos = offset;
            continue;
        }
        if ((length & 0xc0) != 0 || pos + length > packet.size()) return false;
        labels.emplace_back(reinterpret_cast<const char*>(packet.data() + pos), length);
        pos += length;
    }
    return false; // compression loop
}

bool sameName(const Labels& a, const Labels& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) return false;
        for (std::size_t j = 0; j < a[i].size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(a[i][j])) !=
                std::tolower(static_cast<unsigned char>(b[i][j]))) return false;
        }
    }
    return true;
}

struct Names {
    Labels service;
    Labels instance;
    Labels host;
};

Names namesFor(const DnsSdRecord& record) {
    Names names;
    const Labels domain = splitName(record.domain);
    names.service = splitName(record.serviceType);
    names.service.insert(names.service.end(), domain.begin(), domain.end());

    std::string instanceLabel = record.instanceName;
    std::replace(instanceLabel.begin(), instanceLabel.end(), '.', '-');
    names.instance = {instanceLabel};
    names.instance.insert(names.instance.end(), names.service.begin(), names.service.end());

    names.host = splitName(record.hostName);
    if (names.host.size() == 1) names.host.insert(names.host.end(), domain.begin(), domain.end());
    return names;
}

class ResponseBuilder {
public:
    ResponseBuilder(const DnsSdRecord& record, const std::string& ipv4, bool legacy, bool goodbye)
        : record_(record), names_(namesFor(record)), ipv4_(ipv4), legacy_(legacy), goodbye_(goodbye) {}

    void add(std::uint16_t type, bool additional) {
        auto& added = additional ? additionalTypes_ : answerTypes_;
        if (std::find(answerTypes_.begin(), answerTypes_.end(), type) != answerTypes_.end()) return;
        if (std::find(added.begin(), added.end(), type) != added.end()) return;
        added.push_back(type);
    }

    [[nodiscard]] bool empty() const { return answerTypes_.empty(); }

    std::vector<std::uint8_t> build(std::uint16_t id, const std::vector<std::uint8_t>& questions,
                                    std::uint16_t questionCount) {
        std::vector<std::uint8_t> out;
        std::vector<std::uint8_t> answers;
        std::vector<std::uint8_t> additionals;
        std::uint16_t answerCount = 0;
        std::uint16_t additionalCount = 0;
        for (std::uint16_t type : answerTypes_) {
            if (appendRecord(answers, type)) ++answerCount;
        }
        for (std::uint16_t type : additionalTypes_) {
            if (appendRecord(additionals, type)) ++additionalCount;
        }
        appendUint16(out, legacy_ ? id : 0);
        appendUint16(out, 0x8400); // response, authoritative
        appendUint16(out, legacy_ ? questionCount : 0);
        appendUint16(out, answerCount);
        appendUint16(out, 0);
        appendUint16(out, additionalCount);
        if (legacy_) out.insert(out.end(), questions.begin(), questions.end());
        out.insert(out.end(), answers.begin(), answers.end());
        out.insert(out.end(), additionals.begin(), additionals.end());
        return out;
    }

private:
    std::uint32_t ttl(std::uint32_t normal) const {
        if (goodbye_) return 0;
        return legacy_ ? std::min(normal, kLegacyMaxTtl) : normal;
    }
    std::uint16_t klass(bool unique) const {
        // Cache-flush bit only on unique records, never in legacy replies.
        return (unique && !legacy_) ? (kClassIn | kCacheFlush) : kClassIn;
    }

    bool appendRecord(std::vector<std::uint8_t>& out, std::uint16_t type) const {
        std::vector<std::uint8_t> rdata;
        switch (type) {
            case DiscoveryService::kTypePtr:
                appendLabels(out, names_.service);
                appendUint16(out, type);
                appendUint16(out, klass(false)); // shared record
                appendUint32(out, ttl(kServiceTtl));
                appendLabels(rdata, names_.instance);
                break;
            case DiscoveryService::kTypeSrv:
                appendLabels(out, names_.instance);
                appendUint16(out, type);
                appendUint16(out, klass(true));
                appendUint32(out, ttl(kHostTtl));
                appendUint16(rdata, 0); // priority
                appendUint16(rdata, 0); // weight
                appendUint16(rdata, record_.port);
                appendLabels(rdata, names_.host);
                break;
            case DiscoveryService::kTypeTxt: {
                appendLabels(out, names_.instance);
                appendUint16(out, type);
                appendUint16(out, klass(true));
                appendUint32(out, ttl(kServiceTtl));
                std::string txt = record_.encodeTxt();
                if (txt.empty()) txt.push_back('\0'); // RFC 6763 §6.1
                rdata.assign(txt.begin(), txt.end());
                break;
            }
            case DiscoveryService::kTypeA: {
                struct in_addr address {};
                if (inet_pton(AF_INET, ipv4_.c_str(), &address) != 1) return false;
                appendLabels(out, names_.host);
                appendUint16(out, type);
                appendUint16(out, klass(true));
                appendUint32(out, ttl(kHostTtl));
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(&address);
                rdata.assign(bytes, bytes + 4);
                break;
            }
            default:
                return false;
        }
        appendUint16(out, static_cast<std::uint16_t>(rdata.size()));
        out.insert(out.end(), rdata.begin(), rdata.end());
        return true;
    }

    const DnsSdRecord& record_;
    Names names_;
    std::string ipv4_;
    bool legacy_;
    bool goodbye_;
    std::vector<std::uint16_t> answerTypes_;
    std::vector<std::uint16_t> additionalTypes_;
};

} // namespace

DiscoveryService::DiscoveryService() = default;
DiscoveryService::~DiscoveryService() { stop(); }

std::string DnsSdRecord::encodeTxt() const {
    std::string out;
    for (const auto& [key, value] : txt) {
        std::string item = key + "=" + value;
        if (item.size() > 255) item.resize(255);
        out.push_back(static_cast<char>(item.size()));
        out += item;
    }
    return out;
}

std::optional<std::vector<std::uint8_t>>
DiscoveryService::buildResponse(const std::vector<std::uint8_t>& query, bool legacyUnicast) const {
    if (query.size() < 12) return std::nullopt;
    if (query[2] & 0x80) return std::nullopt; // a response, not a query
    if ((query[2] & 0x78) != 0) return std::nullopt; // opcode must be QUERY
    const std::uint16_t id = static_cast<std::uint16_t>((query[0] << 8) | query[1]);
    const std::uint16_t questionCount = static_cast<std::uint16_t>((query[4] << 8) | query[5]);

    const Names names = namesFor(record_);
    const std::string ipv4 = interfaceAddress_.empty() ? "127.0.0.1" : interfaceAddress_;
    ResponseBuilder builder(record_, ipv4, legacyUnicast, false);
    std::vector<std::uint8_t> echoedQuestions;
    std::uint16_t echoedCount = 0;

    std::size_t pos = 12;
    for (std::uint16_t i = 0; i < questionCount; ++i) {
        Labels name;
        if (!readLabels(query, pos, name) || pos + 4 > query.size()) break;
        const std::uint16_t type = static_cast<std::uint16_t>((query[pos] << 8) | query[pos + 1]);
        pos += 4;
        bool matched = false;
        if (sameName(name, names.service) && (type == kTypePtr || type == kTypeAny)) {
            builder.add(kTypePtr, false);
            builder.add(kTypeSrv, true);
            builder.add(kTypeTxt, true);
            builder.add(kTypeA, true);
            matched = true;
        } else if (sameName(name, names.instance)) {
            if (type == kTypeSrv || type == kTypeAny) builder.add(kTypeSrv, false);
            if (type == kTypeTxt || type == kTypeAny) builder.add(kTypeTxt, false);
            if (type == kTypeSrv || type == kTypeTxt || type == kTypeAny) {
                builder.add(kTypeSrv, true);
                builder.add(kTypeTxt, true);
                builder.add(kTypeA, true);
                matched = true;
            }
        } else if (sameName(name, names.host) && (type == kTypeA || type == kTypeAny)) {
            builder.add(kTypeA, false);
            matched = true;
        }
        if (matched && legacyUnicast) {
            // Re-encode the question without compression so it stands alone.
            appendLabels(echoedQuestions, name);
            echoedQuestions.insert(echoedQuestions.end(), query.begin() + static_cast<long>(pos - 4),
                                   query.begin() + static_cast<long>(pos));
            ++echoedCount;
        }
    }
    if (builder.empty()) return std::nullopt;
    return builder.build(id, echoedQuestions, echoedCount);
}

std::vector<std::uint8_t> DiscoveryService::buildAnnouncement(bool goodbye) const {
    const std::string ipv4 = interfaceAddress_.empty() ? "127.0.0.1" : interfaceAddress_;
    ResponseBuilder builder(record_, ipv4, false, goodbye);
    builder.add(kTypePtr, false);
    builder.add(kTypeSrv, false);
    builder.add(kTypeTxt, false);
    builder.add(kTypeA, false);
    return builder.build(0, {}, 0);
}

bool DiscoveryService::start(const DnsSdRecord& record) {
    if (running_) return true;
    if (record.instanceName.empty() || record.serviceType.empty() ||
        record.port == 0 || record.hostName.empty()) {
        return false;
    }
    record_ = record;
    platform::SocketError error;
    // Bind the wildcard address: a socket bound to a unicast address never
    // receives packets sent to the multicast group.
    auto socket = platform::SocketProvider::createUdpSocket("0.0.0.0", kMdnsPort, true, true, &error);
    if (!socket) return false;
    const std::string iface = interfaceAddress_.empty() ? "0.0.0.0" : interfaceAddress_;
    if (!socket->setMulticastTtl(255, &error)) return false;
    if (!socket->setMulticastLoopback(true, &error)) return false; // local senders can find us
    if (!socket->joinMulticastGroup(kMdnsGroup, iface, &error)) return false;
    if (!interfaceAddress_.empty() && !socket->setMulticastInterface(interfaceAddress_, &error)) {
        return false;
    }
    socket_ = std::move(socket);
    running_ = true;
    responderThread_ = std::thread(&DiscoveryService::responderLoop, this);
    return true;
}

void DiscoveryService::sendMulticast(const std::vector<std::uint8_t>& packet) {
    if (!socket_) return;
    platform::Endpoint group{kMdnsGroup, kMdnsPort};
    socket_->sendTo(packet.data(), packet.size(), group);
}

void DiscoveryService::stop() noexcept {
    if (!running_.exchange(false)) return;
    if (responderThread_.joinable()) responderThread_.join();
    if (socket_) {
        sendMulticast(buildAnnouncement(true)); // goodbye: flush caches
        socket_->close();
    }
    socket_.reset();
}

bool DiscoveryService::isRunning() const noexcept { return running_; }

bool DiscoveryService::setInterface(const std::string& ipv4Address) {
    if (!platform::SocketProvider::isValidIpv4(ipv4Address)) return false;
    interfaceAddress_ = ipv4Address;
    return true;
}

const DnsSdRecord& DiscoveryService::record() const noexcept { return record_; }

void DiscoveryService::responderLoop() {
    using Clock = std::chrono::steady_clock;
    // RFC 6762 §8.3: at least two announcements, one second apart.
    int announcementsLeft = 2;
    Clock::time_point nextAnnouncement = Clock::now();
    while (running_) {
        if (announcementsLeft > 0 && Clock::now() >= nextAnnouncement) {
            sendMulticast(buildAnnouncement(false));
            --announcementsLeft;
            nextAnnouncement = Clock::now() + std::chrono::seconds(1);
        }
        if (!socket_->waitReadable(100)) continue;
        platform::DatagramResult packet = socket_->recvFrom(9000);
        if (!packet.ok() || packet.wouldBlock) continue;
        const bool legacy = packet.sender.port != kMdnsPort;
        auto response = buildResponse(packet.data, legacy);
        if (!response) continue;
        if (legacy) {
            socket_->sendTo(response->data(), response->size(), packet.sender);
        } else {
            sendMulticast(*response);
        }
    }
}

} // namespace titans::discovery
