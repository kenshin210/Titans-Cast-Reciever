#include "cast/authentication/CertManager.hpp"
#include "discovery/DiscoveryService.hpp"
#include "security/SecurityPolicy.hpp"
#include "cast/wire/CastMessage.hpp"
#include "cast/ApplicationRegistry.hpp"
#include "cast/SessionManager.hpp"
#include "cast/VirtualConnectionRouter.hpp"
#include "cast/authentication/DeviceAuthHandler.hpp"
#include "cast/applications/MirroringApplication.hpp"
#include "streaming/RtpReceiver.hpp"
#include "streaming/AvSyncClock.hpp"
#include "platform/timers/MonotonicClock.hpp"
#include "streaming/Aes128CtrDecryptor.hpp"
#include "streaming/StreamingSession.hpp"
#include "streaming/FrameReassembler.hpp"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <atomic>
#include <algorithm>
#include <array>
#include <chrono>
#include <thread>

using titans::cast::CertManager;
using titans::discovery::DiscoveryService;
using titans::discovery::DnsSdRecord;
using titans::security::SecurityLimits;
using titans::security::SecurityPolicy;
using titans::cast::ApplicationRegistry;
using titans::cast::CastMessage;
using titans::cast::CastFrameCodec;
using titans::cast::DeviceAuthHandler;
using titans::cast::MirroringApplication;
using titans::cast::SessionManager;
using titans::cast::VirtualConnectionRouter;
using titans::cast::PayloadType;
using titans::streaming::RtpReceiver;
using titans::streaming::AvSyncClock;
using titans::platform::SystemMonotonicClock;
using titans::streaming::Aes128CtrDecryptor;
using titans::streaming::StreamingSession;
using titans::streaming::StreamCapabilities;
using titans::streaming::FrameReassembler;

int main() {
    CastMessage castMessage;
    castMessage.namespaceName = "urn:x-cast:test";
    castMessage.sourceId = "sender-1";
    castMessage.destinationId = "receiver-0";
    castMessage.payloadType = PayloadType::String;
    castMessage.payloadUtf8 = R"({"type":"OFFER"})";
    std::vector<std::uint8_t> encoded = castMessage.encode();
    auto decoded = CastMessage::decode(encoded.data(), encoded.size());
    assert(decoded.has_value());
    assert(decoded->namespaceName == castMessage.namespaceName);
    assert(decoded->sourceId == castMessage.sourceId);
    assert(decoded->payloadUtf8 == castMessage.payloadUtf8);
    CastFrameCodec codec;
    codec.append(encoded.data(), encoded.size());
    assert(codec.drainMessages().size() == 1);

    ApplicationRegistry registry;
    assert(registry.findById("0F5096E8").has_value());
    assert(registry.findById("674A0243").has_value());
    assert(registry.findById("CC1AD845").has_value());
    SessionManager sessions(true);
    auto castSession = sessions.startSession("0F5096E8", "sender-1");
    assert(castSession.has_value());
    assert(sessions.activeCount() == 1);
    assert(sessions.endSession(castSession->sessionId));

    VirtualConnectionRouter router;
    assert(router.connect("sender-1", "receiver-0", "urn:x-cast:test"));
    assert(router.isConnected("sender-1", "receiver-0", "urn:x-cast:test"));
    assert(router.disconnect("sender-1", "receiver-0"));

    DeviceAuthHandler auth;
    CastMessage authMessage;
    authMessage.namespaceName = DeviceAuthHandler::kNamespace;
    authMessage.payloadUtf8 = "{}";
    assert(auth.verifyPayload(authMessage));

    MirroringApplication mirroring;
    CastMessage offer;
    offer.namespaceName = MirroringApplication::kNamespace;
    offer.payloadUtf8 = R"({"type":"OFFER"})";
    assert(mirroring.supportsOffer(offer));
    auto answer = mirroring.createAnswer(offer.jsonPayload());
    assert(answer.at("type").asString() == "ANSWER");

    SystemMonotonicClock clock;
    AvSyncClock avClock(clock);
    avClock.setVideoTimestamp(900);
    avClock.setAudioTimestamp(880);
    assert(avClock.offsetMilliseconds() == 20);

    FrameReassembler reassembler;
    titans::streaming::RtpPacket first;
    first.sequence = 10;
    first.timestamp = 1000;
    first.payload = {0x65, 0x01};
    assert(!reassembler.addPacket(first).has_value());
    titans::streaming::RtpPacket last = first;
    last.sequence = 11;
    last.marker = true;
    last.payload = {0x02, 0x03};
    auto frame = reassembler.addPacket(last);
    assert(frame.has_value());
    assert(frame->size() == 4);

    RtpReceiver rtp(26344);
    std::atomic<int> received{0};
    assert(rtp.start([&](const titans::streaming::RtpPacket& packet) {
        assert(packet.sequence == 42);
        assert(packet.payloadType == 96);
        ++received;
    }));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    titans::platform::SocketError socketError;
    auto sender = titans::platform::SocketProvider::createUdpSocket(
        "127.0.0.1", 0, true, true, &socketError);
    assert(sender.has_value());
    std::uint8_t rtpPacket[16] = {
        0x80, 96, 0, 42,
        0, 0, 3, 232,
        0, 0, 0, 1,
        0xde, 0xad, 0xbe, 0xef
    };
    sender->sendTo(rtpPacket, sizeof(rtpPacket),
                   titans::platform::Endpoint{"127.0.0.1", 26344});
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    assert(received.load() == 1);
    rtp.stop();

    std::array<std::uint8_t, 16> aesKey{};
    std::array<std::uint8_t, 16> aesIv{};
    for (std::size_t i = 0; i < aesKey.size(); ++i) {
        aesKey[i] = static_cast<std::uint8_t>(i);
        aesIv[i] = static_cast<std::uint8_t>(0xa0 + i);
    }
    Aes128CtrDecryptor decryptor;
    assert(decryptor.setKeyIv(aesKey, aesIv));
    const std::uint8_t plaintext[] = {0x00, 0x01, 0x02, 0x03, 0xff};
    std::vector<std::uint8_t> encrypted;
    assert(decryptor.decrypt(plaintext, sizeof(plaintext), encrypted));
    std::vector<std::uint8_t> decrypted;
    assert(decryptor.decrypt(encrypted.data(), encrypted.size(), decrypted));
    assert(decrypted.size() == sizeof(plaintext));
    assert(std::equal(decrypted.begin(), decrypted.end(), plaintext));

    StreamingSession streamSession;
    assert(streamSession.configure(StreamCapabilities{}, aesKey, aesIv));
    assert(streamSession.isActive());
    streamSession.stop();
    assert(!streamSession.isActive());

    SecurityLimits limits;
    limits.maxConnections = 2;
    limits.maxSessionsPerSender = 2;
    SecurityPolicy policy(limits);

    assert(SecurityPolicy::isPrivateIpv4("192.168.1.20"));
    assert(SecurityPolicy::isPrivateIpv4("10.0.0.2"));
    assert(SecurityPolicy::cidrContains("192.168.1.0/24", "192.168.1.200"));
    assert(!SecurityPolicy::cidrContains("192.168.1.0/24", "192.168.2.1"));
    assert(policy.isAllowedAddress("192.168.1.20"));
    assert(policy.allowConnection("192.168.1.20"));
    assert(policy.allowConnection("10.0.0.2"));
    assert(!policy.allowConnection("10.0.0.3"));
    policy.releaseConnection("192.168.1.20");
    assert(policy.allowConnection("10.0.0.3"));
    assert(policy.registerSession("phone-a"));
    assert(policy.registerSession("phone-a"));
    assert(!policy.registerSession("phone-a"));
    assert(policy.activeSessionCount() == 2);
    policy.releaseSession("phone-a");
    policy.releaseSession("phone-a");
    assert(policy.activeSessionCount() == 0);

    DnsSdRecord record;
    record.instanceName = "Titans Receiver";
    record.hostName = "titans.local";
    record.port = 8009;
    record.txt = {{"fn", "Titans"}, {"md", "TitansCast"}, {"id", "test-device"}};
    assert(!record.encodeTxt().empty());

    DiscoveryService discovery;
    assert(discovery.setInterface("127.0.0.1"));
    assert(discovery.start(record));
    assert(discovery.isRunning());
    assert(discovery.record().port == 8009);
    discovery.stop();
    assert(!discovery.isRunning());

    const std::string dir = "/tmp/titans-cast-cert-test";
    std::filesystem::remove_all(dir);
    CertManager certs(dir);
    std::string error;
    assert(certs.ensureCertificate(&error));
    std::string cert;
    std::string certKey;
    assert(certs.loadCertificate(&cert, &certKey, &error));
    assert(!cert.empty());
    assert(!certKey.empty());
    std::filesystem::permissions(certs.privateKeyPath(),
                                  std::filesystem::perms::owner_read |
                                  std::filesystem::perms::owner_write,
                                  std::filesystem::perm_options::replace);
    std::filesystem::remove_all(dir);

    std::cout << "[PASS] test_batch2_platform_discovery\n";
    return 0;
}
