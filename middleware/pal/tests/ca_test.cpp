// Unit tests of PAL-CA, the CA SDK of IF-INT-04 (TST-227, specification 1.7, issue #63).
// Step 1 uses a recording DTV SDK demux, so that the calls of the CA SDK on the key slot are seen
// exactly. Step 2 takes the CA SDK from a Platform of create_platform, as the AL gets it, and feeds
// D-04 packets through the real tuner (as in TST-221). Expected values: K3 of Section 5.2.2, the
// D-04 reference encryption of the test helper (Section 5.3.1), the interface text of ca_sdk.hpp.
#include <gtest/gtest.h>

#include <array>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "ca/pal_ca.hpp"
#include "platform_fixture.hpp"
#include "ts_helper.hpp"

namespace {

using pal::FilterType;
using pal::IDemux;
using pal::LogLevel;
using Key = std::array<std::uint8_t, 16>;
using testhelp::Bytes;
using testhelp::Packet;
using testutil::wait_until;

constexpr std::uint32_t kSsrc = 1180331842;
const char* const kK3Hex = "3A7F1C9E5B2D8046A1E3C5079B4D6F28";  // K3, Section 5.2.2

// A DTV SDK demux that records the key-slot calls (the filters are not used by the CA SDK).
class RecordingDemux : public IDemux {
public:
    struct SetKey {
        std::vector<std::uint16_t> pids;
        Bytes key;
    };
    FilterId open_filter(const pal::FilterConfig&, DataCallback) override { return 0; }
    bool start_filter(FilterId) override { return false; }
    void stop_filter(FilterId) override {}
    void close_filter(FilterId) override {}
    void set_key(const std::uint16_t* pids, std::size_t pid_count, const std::uint8_t key[16]) override {
        set_keys.push_back({std::vector<std::uint16_t>(pids, pids + pid_count), Bytes(key, key + 16)});
    }
    void clear_keys() override { ++clear_count; }
    Stats stats() const override { return {}; }

    std::vector<SetKey> set_keys;
    int clear_count = 0;
};

class RecordingLogger : public pal::ILogger {
public:
    void log(LogLevel level, const char* module, const std::string& message) override {
        lines.push_back(std::string(level == LogLevel::Error ? "ERROR" : level == LogLevel::Info ? "INFO" : "OTHER") +
                        " [" + module + "] " + message);
    }
    int count(const std::string& prefix) const {
        int n = 0;
        for (const auto& l : lines) n += l.rfind(prefix, 0) == 0 ? 1 : 0;
        return n;
    }
    std::vector<std::string> lines;
};

void expect_no_key_material(const std::string& log, const Key& key) {
    for (const std::string& secret : {std::string(kK3Hex), std::string("3a7f1c9e5b2d8046a1e3c5079b4d6f28"),
                                      std::string("3A7F1"), std::string(key.begin(), key.end())}) {
        EXPECT_EQ(log.find(secret), std::string::npos) << "key material in the log";
    }
}

// Step 1: invalid arguments are refused without a key-slot call; a valid call loads exactly the given
// PIDs and key; stop_descrambling clears the key slot.
TEST(Tst227, RefusesInvalidArgumentsAndLoadsTheKeyIntoTheKeySlotOfTheDtvSdk) {
    const Key k3 = testhelp::key_from_hex(kK3Hex);
    RecordingDemux demux;
    RecordingLogger logger;
    pal::CaSystem ca(demux, &logger);

    const std::uint16_t av[] = {256, 257};
    const std::uint16_t too_large[] = {256, 8192};   // 0x2000 > 0x1FFF
    EXPECT_FALSE(ca.start_descrambling(av, 0, k3.data()));        // empty list
    EXPECT_FALSE(ca.start_descrambling(nullptr, 2, k3.data()));   // no list
    EXPECT_FALSE(ca.start_descrambling(too_large, 2, k3.data()));
    EXPECT_FALSE(ca.start_descrambling(av, 2, nullptr));          // no key
    EXPECT_TRUE(demux.set_keys.empty()) << "a refused call loaded a key";
    EXPECT_EQ(logger.count("ERROR [PAL-CA] descrambling refused"), 4);

    const std::uint16_t largest[] = {0x1FFF};
    EXPECT_TRUE(ca.start_descrambling(largest, 1, k3.data()));    // the largest PID is valid
    EXPECT_TRUE(ca.start_descrambling(av, 2, k3.data()));
    ASSERT_EQ(demux.set_keys.size(), 2u);
    EXPECT_EQ(demux.set_keys[0].pids, std::vector<std::uint16_t>({0x1FFF}));
    EXPECT_EQ(demux.set_keys[1].pids, std::vector<std::uint16_t>({256, 257}));
    EXPECT_EQ(demux.set_keys[1].key, Bytes(k3.begin(), k3.end()));
    EXPECT_EQ(demux.clear_count, 0);
    EXPECT_EQ(logger.count("INFO [PAL-CA] descrambling started for PIDs 256,257"), 1);

    ca.stop_descrambling();
    EXPECT_EQ(demux.clear_count, 1);
    EXPECT_EQ(demux.set_keys.size(), 2u);
    EXPECT_EQ(logger.count("INFO [PAL-CA] descrambling stopped"), 1);

    std::string all;
    for (const auto& l : logger.lines) all += l + "\n";
    expect_no_key_material(all, k3);

    pal::CaSystem quiet(demux, nullptr);   // no logger: no crash, same behaviour
    EXPECT_TRUE(quiet.start_descrambling(av, 2, k3.data()));
    EXPECT_FALSE(quiet.start_descrambling(av, 0, k3.data()));
    quiet.stop_descrambling();
    EXPECT_EQ(demux.set_keys.size(), 3u);
    EXPECT_EQ(demux.clear_count, 2);
}

// Collects TS filter data (copied, Section 3.9.1 rule 3).
struct Sink {
    std::mutex mutex;
    std::vector<Bytes> items;
    IDemux::DataCallback callback() {
        return [this](const IDemux::FilterData& d) {
            std::lock_guard<std::mutex> lock(mutex);
            items.emplace_back(d.data, d.data + d.len);
        };
    }
    std::size_t size() {
        std::lock_guard<std::mutex> lock(mutex);
        return items.size();
    }
    std::vector<Bytes> take() {
        std::lock_guard<std::mutex> lock(mutex);
        return std::move(items);
    }
};

// Sends TS packets as RTP datagrams of up to 7 packets with consecutive sequence numbers.
class Sender {
public:
    explicit Sender(std::uint16_t port) : port_(port) {}
    void send(const std::vector<Packet>& packets) {
        for (std::size_t i = 0; i < packets.size(); i += 7) {
            std::vector<Packet> block(packets.begin() + static_cast<std::ptrdiff_t>(i),
                                      packets.begin() + static_cast<std::ptrdiff_t>(std::min(i + 7, packets.size())));
            testhelp::RtpHeader h;
            h.sequence = sequence_++;
            h.ssrc = kSsrc;
            udp_.send(port_, testhelp::rtp_datagram(h, block));
        }
    }

private:
    std::uint16_t port_;
    std::uint16_t sequence_ = 2000;
    testhelp::UdpSender udp_;
};

std::vector<Packet> clear_packets(std::uint16_t pid, int count, std::uint8_t& cc, std::uint8_t fill) {
    std::vector<Packet> out;
    for (int i = 0; i < count; ++i) {
        out.push_back(testhelp::packet(pid, cc, false, Bytes(184, static_cast<std::uint8_t>(fill + i))));
        cc = static_cast<std::uint8_t>((cc + 1) & 0x0F);
    }
    return out;
}

std::vector<Packet> encrypted(std::vector<Packet> packets, const Key& key) {
    for (Packet& p : packets) {
        if (!testhelp::d04_encrypt(p, key)) throw std::runtime_error("d04_encrypt failed");
    }
    return packets;
}

// Step 2: through Platform::ca() of create_platform, the key reaches the descrambler (video and audio
// decrypted, bits '00'); after stop_descrambling the same packets stay scrambled (bits '10').
TEST(Tst227, KeyThroughTheCaSdkOfThePlatformDecryptsAndStopLeavesPacketsScrambled) {
    const Key k3 = testhelp::key_from_hex(kK3Hex);
    testutil::TestPlatform t;
    pal::Platform& p = t.create();
    ASSERT_TRUE(p.start());
    ASSERT_TRUE(p.tuner().tune({0, kSsrc}));
    Sender sender(t.linux_platform().tuner_port());
    Sink video, audio;
    const auto fv = p.demux().open_filter({FilterType::Ts, 256}, video.callback());
    const auto fa = p.demux().open_filter({FilterType::Ts, 257}, audio.callback());
    ASSERT_TRUE(p.demux().start_filter(fv));
    ASSERT_TRUE(p.demux().start_filter(fa));

    std::uint8_t cc_v = 0, cc_a = 0;
    const std::uint16_t av[] = {256, 257};
    ASSERT_TRUE(p.ca().start_descrambling(av, 2, k3.data()));
    const auto v1 = clear_packets(256, 7, cc_v, 0x10);
    const auto a1 = clear_packets(257, 7, cc_a, 0x60);
    sender.send(encrypted(v1, k3));
    sender.send(encrypted(a1, k3));
    ASSERT_TRUE(wait_until([&] { return video.size() == 7 && audio.size() == 7; }));
    const auto gv = video.take(), ga = audio.take();
    for (std::size_t i = 0; i < 7; ++i) {
        EXPECT_EQ(gv[i], Bytes(v1[i].begin(), v1[i].end())) << "video " << i;   // decrypted, bits '00'
        EXPECT_EQ(ga[i], Bytes(a1[i].begin(), a1[i].end())) << "audio " << i;
    }

    p.ca().stop_descrambling();
    const auto v2 = encrypted(clear_packets(256, 7, cc_v, 0x30), k3);
    sender.send(v2);
    ASSERT_TRUE(wait_until([&] { return video.size() == 7; }));
    const auto gv2 = video.take();
    for (std::size_t i = 0; i < 7; ++i) {
        EXPECT_EQ(gv2[i], Bytes(v2[i].begin(), v2[i].end())) << i;   // unchanged
        EXPECT_EQ(gv2[i][3] & 0xC0, 0x80) << i;                        // transport_scrambling_control '10'
    }

    p.tuner().untune();
    p.stop();
    const std::string log = t.log_text();
    EXPECT_NE(log.find(" INFO [PAL-CA] descrambling started for PIDs 256,257"), std::string::npos) << log;
    EXPECT_NE(log.find(" INFO [PAL-CA] descrambling stopped"), std::string::npos) << log;
    expect_no_key_material(log, k3);
}

}  // namespace
