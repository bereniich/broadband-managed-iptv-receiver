// AL-OUT module tests (step 6): TST-121 – TST-127. The synthetic stream has 25 frames per second with a
// key frame every 25 frames (closed GOP of 1 s, Section 2.2.1) and a PCR on every frame start (40 ms),
// so the expected cuts and durations follow from REQ-23 / REQ-24 directly. The content tests use
// content/svc-1.ts and ffprobe (Section 5.1.6) and fail while the content is missing.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "content.hpp"
#include "fakes/call_log.hpp"
#include "fakes/fake_hls_store.hpp"
#include "fakes/fake_logger.hpp"
#include "hls_packager.hpp"
#include "psi_builder.hpp"
#include "stream_gen.hpp"
#include "ts_builder.hpp"
#include "ts_packet.hpp"

namespace {

using testutil::Bytes;
using testutil::StreamGen;
using testutil::kFrameTicks;

al::StreamDescription reference_stream() {
    al::StreamDescription d;
    d.program_number = 1;
    d.pmt_pid = 4096;
    d.pcr_pid = 256;
    d.video_pid = 256;
    d.video_stream_type = 0x1B;
    d.audio_pid = 257;
    d.audio_stream_type = 0x0F;
    return d;
}

std::vector<Bytes> split(const std::vector<std::uint8_t>& bytes) {
    std::vector<Bytes> packets;
    for (std::size_t i = 0; i + 188 <= bytes.size(); i += 188) packets.emplace_back(bytes.begin() + i, bytes.begin() + i + 188);
    return packets;
}

std::vector<std::string> lines_of(const std::vector<std::uint8_t>& bytes) {
    std::vector<std::string> lines;
    std::istringstream in(std::string(bytes.begin(), bytes.end()));
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

int frame_of(const Bytes& video_start) {   // frame number written into the synthetic PES header
    const std::size_t o = al::ts_payload_offset(video_start.data());
    return (video_start[o + 4] << 8) | video_start[o + 5];
}

struct Harness {
    fakes::CallLog calls;
    fakes::FakeHlsStore store{&calls};
    fakes::FakeLogger logger;
    al::HlsPackager out{store, logger};
    int first_segment = 0;
    int errors = 0;
    std::vector<Bytes> fed;
    std::map<std::uint64_t, std::vector<Bytes>> written;   // every segment at the moment it was written
    std::vector<std::string> playlists;                     // every playlist written, in order
    std::function<void(std::uint64_t, const std::string&)> extra_hook;

    explicit Harness(bool write_enabled = true) {
        store.set_write_hook([this](std::uint64_t session, const std::string& name) {
            const std::vector<std::uint8_t> bytes = store.read(session, name);
            if (name == "index.m3u8") {
                playlists.emplace_back(bytes.begin(), bytes.end());
            } else if (name.rfind("seg-", 0) == 0) {
                written[std::stoull(name.substr(4))] = split(bytes);
            }
            if (extra_hook) extra_hook(session, name);
        });
        al::HlsPackager::Events events;
        events.on_first_segment = [this] { ++first_segment; };
        events.on_error = [this] { ++errors; };
        EXPECT_TRUE(out.open(1, 1, events));
        out.set_stream(reference_stream());
        out.set_write_enabled(write_enabled);
    }

    void feed(const std::vector<Bytes>& packets) {
        for (const Bytes& p : packets) {
            out.feed(p.data());
            fed.push_back(p);
        }
    }

    std::vector<std::string> playlist() const { return lines_of(store.read(1, "index.m3u8")); }
    std::vector<Bytes> segment(std::uint64_t k) const {
        auto it = written.find(k);
        return it == written.end() ? std::vector<Bytes>{} : it->second;
    }

    std::vector<std::string> extinf() const {
        std::vector<std::string> d;
        for (const std::string& l : playlist()) {
            if (l.rfind("#EXTINF:", 0) == 0) d.push_back(l.substr(8, l.size() - 9));
        }
        return d;
    }
};

// Checks REQ-23: PAT, PMT, then a key-frame start; returns the frame number of the key frame.
int check_segment_start(const std::vector<Bytes>& seg) {
    EXPECT_GE(seg.size(), 3u);
    if (seg.size() < 3) return -1;
    EXPECT_EQ(al::ts_pid(seg[0].data()), 0);
    EXPECT_EQ(al::ts_pid(seg[1].data()), 4096);
    EXPECT_EQ(al::ts_pid(seg[2].data()), 256);
    EXPECT_TRUE(al::ts_pusi(seg[2].data()));
    EXPECT_TRUE(al::ts_random_access(seg[2].data()));
    return frame_of(seg[2]);
}

// The packets of a segment after its PAT / PMT copies appear in the input in the same order and
// unchanged (REQ-22: received order; REQ-24: timestamps not rewritten).
void check_subsequence(const std::vector<Bytes>& seg, const std::vector<Bytes>& input) {
    std::size_t at = 0;
    for (std::size_t i = 2; i < seg.size(); ++i) {
        while (at < input.size() && input[at] != seg[i]) ++at;
        ASSERT_LT(at, input.size()) << "packet " << i << " of the segment is not in the input order";
        ++at;
    }
}

bool ffprobe_available() {
    if (std::system("ffprobe -version > /dev/null 2>&1") == 0) return true;
    ADD_FAILURE() << "ffprobe missing: install ffmpeg (Section 2.2.8)";
    return false;
}

// Output of ffprobe for one file (stdout and stderr), or nullopt if it exits with an error.
std::optional<std::string> ffprobe(const std::filesystem::path& file, const std::string& args) {
    const std::filesystem::path out = file.string() + ".probe";
    const std::string command = "ffprobe -v error " + args + " '" + file.string() + "' > '" + out.string() + "' 2>&1";
    const int status = std::system(command.c_str());
    std::ifstream in(out);
    std::stringstream text;
    text << in.rdbuf();
    std::filesystem::remove(out);
    if (status != 0) return std::nullopt;
    return text.str();
}

// "TST-xxx measured: #EXTINF a, b, … (min …, max …, limit …)" for Section 5.9.1.
void print_extinf(const char* test, const std::vector<std::string>& durations, const char* limit) {
    std::string list;
    double lo = 1e9, hi = 0;
    for (const std::string& d : durations) {
        list += (list.empty() ? "" : ", ") + d;
        lo = std::min(lo, std::stod(d));
        hi = std::max(hi, std::stod(d));
    }
    std::printf("%s measured: #EXTINF %s (%zu segments, min %.3f, max %.3f, limit %s)\n", test, list.c_str(),
                durations.size(), lo, hi, limit);
}

// ---------------------------------------------------------------- TST-121, TST-122

TEST(Tst121, SegmentsStartWithPatPmtKeyFrame) {
    Harness h;
    StreamGen gen;
    h.feed(gen.frames(300));   // 12 s
    // Key frames at 0, 25, …, 275: 11 complete segments, the 12th still open.
    ASSERT_TRUE(h.store.session_exists(1));
    for (std::uint64_t k = 0; k < 11; ++k) {
        SCOPED_TRACE(k);
        const std::vector<Bytes> seg = h.segment(k);
        EXPECT_EQ(check_segment_start(seg), static_cast<int>(25 * k));
        check_subsequence(seg, h.fed);
    }
    EXPECT_EQ(h.written.size(), 11u);   // seg-11 is not complete yet
    const std::vector<std::string> durations = h.extinf();
    ASSERT_EQ(durations.size(), 6u);
    for (const std::string& d : durations) EXPECT_EQ(d, "1.000");
    EXPECT_EQ(h.first_segment, 1);
    EXPECT_TRUE(h.logger.contains("segment seg-0.ts duration=1.000 session=1 generation=1"));
}

TEST(Tst121, CutToleranceOfOnePcrInterval) {
    // P3 (decided 2026-11-26): the key frames of FFmpeg content are 0.996 – 1.004 s apart by PCR; a
    // segment is cut at the first key frame at least 1 s - 20 ms after its start.
    {
        Harness h;   // GOP of 0.9995 s (25 frames of 39.98 ms): every key frame cuts, about 1 s each
        StreamGen gen;
        gen.frame_ticks = 26986500 / 25;
        h.feed(gen.frames(300));
        EXPECT_EQ(h.written.size(), 11u);
        for (std::uint64_t k = 0; k < 11; ++k) EXPECT_EQ(check_segment_start(h.segment(k)), static_cast<int>(25 * k));
        for (const std::string& d : h.extinf()) EXPECT_EQ(d, "1.000");
    }
    {
        Harness h;   // GOP of 0.981 s: still above 1 s - 20 ms, every key frame cuts
        StreamGen gen;
        gen.frame_ticks = 26487000 / 25;
        h.feed(gen.frames(300));
        EXPECT_EQ(h.written.size(), 11u);
        for (const std::string& d : h.extinf()) EXPECT_EQ(d, "0.981");
    }
    {
        Harness h;   // GOP of 0.979 s: below the tolerance, segments of 2 GOPs (1.958 s)
        StreamGen gen;
        gen.frame_ticks = 26433000 / 25;
        h.feed(gen.frames(300));
        EXPECT_EQ(h.written.size(), 5u);
        for (const std::string& d : h.extinf()) EXPECT_EQ(d, "1.958");
    }
}

TEST(Tst122, OnlyStreamPids) {
    Harness h;
    StreamGen gen;
    std::vector<Bytes> input = gen.frames(60);
    // A packet of another PID and a packet still scrambled ('10') are never output.
    input.insert(input.begin() + 40, gen.make(300, 0, true, Bytes(184, 0x01)));
    Bytes scrambled = gen.make(257, 3, true, Bytes(184, 0x02));
    scrambled[3] = static_cast<std::uint8_t>(scrambled[3] | 0x80);
    input.insert(input.begin() + 41, scrambled);
    h.feed(input);
    const std::set<std::uint16_t> allowed = {0, 4096, 256, 257};
    for (std::uint64_t k = 0; k < 2; ++k) {
        for (const Bytes& p : h.segment(k)) {
            EXPECT_EQ(allowed.count(al::ts_pid(p.data())), 1u);
            EXPECT_EQ((p[3] >> 6) & 0x3, 0);
        }
    }
}

// ---------------------------------------------------------------- TST-123

TEST(Tst123, PlaylistAndBound) {
    Harness h;
    int playlist_writes = 0;
    h.extra_hook = [&](std::uint64_t session, const std::string& name) {
        EXPECT_LE(h.store.segment_files(session), 8u) << "after " << name;   // B7
        if (name != "index.m3u8") return;
        ++playlist_writes;
        const std::vector<std::string> lines = lines_of(h.store.read(session, name));
        ASSERT_GE(lines.size(), 6u);
        EXPECT_EQ(lines[0], "#EXTM3U");
        EXPECT_EQ(lines[1], "#EXT-X-VERSION:3");
        EXPECT_EQ(lines[2], "#EXT-X-TARGETDURATION:2");
        ASSERT_EQ(lines[3].rfind("#EXT-X-MEDIA-SEQUENCE:", 0), 0u);
        const std::uint64_t first = std::stoull(lines[3].substr(22));
        std::vector<std::uint64_t> listed;
        for (std::size_t i = 4; i < lines.size(); ++i) {
            EXPECT_NE(lines[i], "#EXT-X-ENDLIST");
            if (lines[i].rfind("#EXTINF:", 0) == 0) {
                EXPECT_EQ(lines[i].size(), std::string("#EXTINF:1.000,").size()) << lines[i];   // 3 decimals
            } else if (lines[i].rfind("seg-", 0) == 0) {
                listed.push_back(std::stoull(lines[i].substr(4)));
                // Listed only when complete: the file exists with whole packets.
                const std::vector<std::uint8_t> file = h.store.read(session, lines[i]);
                EXPECT_FALSE(file.empty()) << lines[i];
                EXPECT_EQ(file.size() % 188, 0u) << lines[i];
            }
        }
        ASSERT_FALSE(listed.empty());
        EXPECT_LE(listed.size(), 6u);
        EXPECT_EQ(listed.front(), first);
        if (first >= 3) {
            EXPECT_FALSE(std::filesystem::exists(h.store.dir(session) / al::segment_name(first - 3)));
        }
    };
    StreamGen gen;
    h.feed(gen.frames(500));   // 20 s: 19 complete segments
    EXPECT_EQ(playlist_writes, 19);
    EXPECT_EQ(h.store.max_segment_files(1), 8u);
    EXPECT_EQ(h.store.segment_files(1), 8u);   // seg-11 … seg-18
    // Remove before write (Section 4.2.4): remove_file of seg-(k-8) right before write_file of seg-k.
    const std::vector<std::string> entries = h.calls.entries();
    for (std::uint64_t k = 8; k < 19; ++k) {
        const std::string write = "write_file 1 " + al::segment_name(k);
        std::size_t i = 0;
        while (i < entries.size() && entries[i].rfind(write, 0) != 0) ++i;
        ASSERT_LT(i, entries.size()) << write;
        ASSERT_GT(i, 0u);
        EXPECT_EQ(entries[i - 1], "remove_file 1 " + al::segment_name(k - 8));
    }
}

// ---------------------------------------------------------------- TST-124

TEST(Tst124, LoopBoundary) {   // first input: the loop boundary of D-08
    Harness h;
    const std::vector<std::string>& playlists = h.playlists;
    StreamGen gen;
    gen.pcr = 590 * 27000000ull;
    h.feed(gen.frames(125));   // 5 s: key frames 0 … 100
    gen.pcr = 0;               // loop boundary of D-08: the PCR goes back by 600 s
    h.feed(gen.frames(225));   // 9 s after the boundary

    // seg-4 (frames 100 – 124) is closed at the boundary, 24 frames long.
    EXPECT_EQ(check_segment_start(h.segment(4)), 100);
    EXPECT_NE(playlists[4].find("#EXTINF:0.960,\nseg-4.ts\n"), std::string::npos);
    // seg-5 starts at the first key frame after the boundary and is marked.
    EXPECT_EQ(check_segment_start(h.segment(5)), 125);
    EXPECT_NE(playlists[5].find("#EXT-X-DISCONTINUITY\n#EXTINF:1.000,\nseg-5.ts\n"), std::string::npos);
    EXPECT_EQ(playlists[5].find("#EXT-X-DISCONTINUITY-SEQUENCE"), std::string::npos);
    // While seg-5 is listed (seg-5 … seg-10 as the last window) the tag stays.
    EXPECT_NE(playlists[10].find("#EXT-X-DISCONTINUITY\n"), std::string::npos);
    // When seg-5 leaves the playlist: #EXT-X-DISCONTINUITY-SEQUENCE:1 and no tag.
    ASSERT_GE(playlists.size(), 12u);
    EXPECT_NE(playlists[11].find("#EXT-X-MEDIA-SEQUENCE:6\n#EXT-X-DISCONTINUITY-SEQUENCE:1\n"), std::string::npos)
        << playlists[11];
    EXPECT_EQ(playlists[11].find("#EXT-X-DISCONTINUITY\n"), std::string::npos);
    // Timestamps are not rewritten: every segment consists of input packets in input order.
    for (std::uint64_t k = 6; k < 12; ++k) check_subsequence(h.segment(k), h.fed);
    EXPECT_TRUE(h.logger.contains("#EXT-X-DISCONTINUITY before seg-5.ts"));
    EXPECT_FALSE(h.logger.contains("segment discarded"));
}

// Frame numbers of the video PES starts of a segment.
std::vector<int> frames_in(const std::vector<Bytes>& seg) {
    std::vector<int> frames;
    for (const Bytes& p : seg) {
        if (al::ts_pid(p.data()) == 256 && al::ts_pusi(p.data())) frames.push_back(frame_of(p));
    }
    return frames;
}

TEST(Tst124, ForwardJumpDiscardsTheSegmentBeingBuilt) {   // second input: a gap of 2 s (specification 1.5)
    Harness h;
    const std::vector<std::string>& playlists = h.playlists;
    StreamGen gen;
    gen.pcr = 590 * 27000000ull;
    h.feed(gen.frames(125));   // 5 s: key frames 0 … 100; frames 100 – 124 are being built at the gap
    gen.skip(50);              // 2 s of content removed: the PCR jumps forward by 2.04 s (head-end skip)
    h.feed(gen.frames(225));   // frames 175 … 399

    // seg-0 … seg-3 (frames 0 – 99) are listed as before the gap.
    for (std::uint64_t k = 0; k < 4; ++k) EXPECT_EQ(check_segment_start(h.segment(k)), static_cast<int>(25 * k));
    // The segment being built at the gap (frames 100 – 124) is discarded with a warning, not listed.
    EXPECT_TRUE(h.logger.contains("segment discarded: forward PCR jump"));
    for (const auto& [k, seg] : h.written) {
        for (int f : frames_in(seg)) EXPECT_TRUE(f < 100 || f >= 175) << "seg-" << k << " has frame " << f;
    }
    // The next segment, seg-4, starts at the next key frame (175) and is marked.
    EXPECT_EQ(check_segment_start(h.segment(4)), 175);
    ASSERT_GE(playlists.size(), 11u);
    EXPECT_NE(playlists[4].find("#EXT-X-DISCONTINUITY\n#EXTINF:1.000,\nseg-4.ts\n"), std::string::npos)
        << playlists[4];
    EXPECT_NE(playlists[9].find("#EXT-X-DISCONTINUITY\n"), std::string::npos);   // seg-4 … seg-9 listed
    // When seg-4 leaves the playlist: #EXT-X-DISCONTINUITY-SEQUENCE:1 and no tag.
    EXPECT_NE(playlists[10].find("#EXT-X-MEDIA-SEQUENCE:5\n#EXT-X-DISCONTINUITY-SEQUENCE:1\n"), std::string::npos)
        << playlists[10];
    EXPECT_EQ(playlists[10].find("#EXT-X-DISCONTINUITY\n"), std::string::npos);
    // Every listed segment is 1.000 s (IF-INT-02), none of 0.000 s.
    for (const std::string& text : playlists) EXPECT_EQ(text.find("#EXTINF:0."), std::string::npos) << text;
    // Timestamps are not rewritten.
    for (const auto& [k, seg] : h.written) check_subsequence(seg, h.fed);
    EXPECT_TRUE(h.logger.contains("#EXT-X-DISCONTINUITY before seg-4.ts"));
}

// ---------------------------------------------------------------- TST-125

TEST(Tst125, HeldUntilWriteEnabled) {
    {
        Harness h(false);
        StreamGen gen;
        h.feed(gen.frames(125));   // 5 s: 4 complete segments
        EXPECT_TRUE(h.store.files(1).empty());   // no segment and no playlist
        EXPECT_EQ(h.out.held_segments(), 4u);
        EXPECT_EQ(h.first_segment, 0);
        h.out.set_write_enabled(true);
        EXPECT_EQ(h.out.held_segments(), 0u);
        for (std::uint64_t k = 0; k < 4; ++k) EXPECT_EQ(check_segment_start(h.segment(k)), static_cast<int>(25 * k));
        EXPECT_EQ(h.first_segment, 1);
        EXPECT_EQ(h.extinf().size(), 4u);
    }
    {
        Harness h(false);   // B6: a fifth held segment drops the oldest one
        StreamGen gen;
        h.feed(gen.frames(150));
        EXPECT_EQ(h.out.held_segments(), 4u);
        EXPECT_EQ(h.logger.count_containing("held segment dropped"), 1u);
        h.out.set_write_enabled(true);
        EXPECT_EQ(check_segment_start(h.segment(0)), 25);
    }
}

// ---------------------------------------------------------------- TST-126

TEST(Tst126, NoKeyFrameWithin2s) {
    Harness h;
    StreamGen gen;
    gen.is_key = [](int f) { return f % 25 == 0 && (f < 25 || f > 87); };   // key frames 1 s – 3.5 s cleared
    h.feed(gen.frames(151));
    EXPECT_EQ(h.logger.count_containing("segment discarded: no key-frame start within 2 s of content"), 1u);
    EXPECT_EQ(check_segment_start(h.segment(0)), 100);   // the next key-frame start
    EXPECT_EQ(check_segment_start(h.segment(1)), 125);
    EXPECT_EQ(h.out.discarded_segments(), 1u);   // counted for the statistics of Section 4.8.1
    print_extinf("TST-126", h.extinf(), "at most 2.000");
    for (const std::string& d : h.extinf()) EXPECT_LE(std::stod(d), 2.0);
}

// ---------------------------------------------------------------- TST-127

TEST(Tst127, WriteFailure) {
    Harness h;
    h.store.fail_writes_from(3);   // seg-0 and the playlist succeed, seg-1 fails
    StreamGen gen;
    h.feed(gen.frames(60));
    EXPECT_EQ(h.first_segment, 1);
    EXPECT_EQ(h.errors, 1);
    h.feed(gen.frames(100));
    EXPECT_EQ(h.errors, 1);                 // once
    EXPECT_EQ(h.store.write_calls(), 3u);   // nothing written afterwards
    EXPECT_TRUE(h.logger.contains("cannot write seg-1.ts"));

    fakes::FakeHlsStore failing;
    failing.fail_open(true);
    fakes::FakeLogger logger;
    al::HlsPackager out(failing, logger);
    EXPECT_FALSE(out.open(2, 1, {}));       // open_session false: AL-SES makes it EV-OUT-ERR
}

// ---------------------------------------------------------------- content: TST-121, TST-124

// Feeds packets of the four PIDs of the reference set (what the TS filters of REQ-19 deliver).
// Feeds packets of a content file as the TS filters deliver them (REQ-19: PIDs 0, 4096, 256, 257), or
// every packet of the file with `all_pids` (AL-OUT then has to drop the other PIDs itself, REQ-22).
void feed_file(Harness& h, const std::string& path, std::size_t first, std::size_t count, bool all_pids = false) {
    std::ifstream file(path, std::ios::binary);
    file.seekg(static_cast<std::streamoff>(first * 188));
    Bytes p(188);
    for (std::size_t i = 0; i < count && file.read(reinterpret_cast<char*>(p.data()), 188); ++i) {
        const std::uint16_t pid = al::ts_pid(p.data());
        if (all_pids || pid == 0 || pid == 4096 || pid == 256 || pid == 257) h.feed({p});
    }
}

// Number k of the segment preceded by #EXT-X-DISCONTINUITY (from the AL-OUT log), or -1.
long marked_segment(const Harness& h) {
    for (const auto& l : h.logger.lines()) {
        const std::string tag = "#EXT-X-DISCONTINUITY before seg-";
        const std::size_t at = l.message.find(tag);
        if (at != std::string::npos) return std::stol(l.message.substr(at + tag.size()));
    }
    return -1;
}

// Index of `packet` in the fed input, at or after `from`.
std::size_t fed_index(const Harness& h, const Bytes& packet, std::size_t from = 0) {
    for (std::size_t i = from; i < h.fed.size(); ++i) {
        if (h.fed[i] == packet) return i;
    }
    return h.fed.size();
}

// REQ-24 on content: the segment before the marked one ends before the boundary (index `boundary` of
// the input), the marked one starts after it with a key frame; every segment consists of input
// packets in input order (timestamps not rewritten); when the marked segment has left the playlist,
// #EXT-X-DISCONTINUITY-SEQUENCE:1 is listed.
void check_boundary(const Harness& h, std::size_t boundary) {
    const long k = marked_segment(h);
    ASSERT_GE(k, 1) << "no #EXT-X-DISCONTINUITY";
    const std::vector<Bytes> before = h.segment(static_cast<std::uint64_t>(k - 1));
    const std::vector<Bytes> marked = h.segment(static_cast<std::uint64_t>(k));
    ASSERT_FALSE(before.empty());
    check_segment_start(marked);
    EXPECT_LT(fed_index(h, before.back()), boundary);   // closed at the boundary / the gap
    EXPECT_GE(fed_index(h, marked[2], boundary), boundary);
    EXPECT_LT(fed_index(h, marked[2], boundary), h.fed.size());
    for (const auto& [n, seg] : h.written) {
        SCOPED_TRACE("seg-" + std::to_string(n));
        check_subsequence(seg, h.fed);
    }
    bool left = false;
    for (const std::string& text : h.playlists) {
        const std::size_t at = text.find("#EXT-X-MEDIA-SEQUENCE:");
        if (at == std::string::npos || std::stol(text.substr(at + 22)) <= k) continue;
        left = true;
        EXPECT_NE(text.find("#EXT-X-DISCONTINUITY-SEQUENCE:1\n"), std::string::npos) << text;
    }
    std::printf("marked segment seg-%ld.ts, %s the playlist\n", k, left ? "has left" : "has not left");
}

TEST(Tst121, ContentFirst12s) {
    const std::string path = testutil::content_path("svc-1.ts");
    if (!testutil::content_exists(path) || !ffprobe_available()) return;
    Harness h;
    feed_file(h, path, 0, testutil::packets_for_seconds(12));
    std::vector<std::string> durations;
    for (const std::string& text : h.playlists) {   // every #EXTINF ever listed
        for (const std::string& l : lines_of(Bytes(text.begin(), text.end()))) {
            if (l.rfind("#EXTINF:", 0) == 0) durations.push_back(l.substr(8, l.size() - 9));
        }
    }
    std::sort(durations.begin(), durations.end());
    ASSERT_FALSE(durations.empty());
    std::vector<std::string> per_segment;
    for (const auto& [n, seg] : h.written) {
        (void)seg;
        for (const std::string& text : h.playlists) {
            const std::string name = "seg-" + std::to_string(n) + ".ts\n";
            const std::size_t at = text.find(name);
            if (at == std::string::npos) continue;
            const std::size_t line = text.rfind("#EXTINF:", at);
            per_segment.push_back(text.substr(line + 8, text.find(',', line) - line - 8));
            break;
        }
    }
    // TST-121 of 1.1 expects 1.000 – 2.000; the cut at PCR >= 1 s minus one PCR interval (decision P3,
    // proposed for 1.2 in issue #26) gives 0.999 on this content, so the bound is that of the proposal
    // and Section 5.9 records the deviation from 1.1.
    print_extinf("TST-121", per_segment, "0.980 - 2.000 (issue #26; 1.1: 1.000 - 2.000)");
    for (const std::string& d : durations) {
        EXPECT_GE(std::stod(d), 0.98);
        EXPECT_LE(std::stod(d), 2.0);
    }
    for (const std::string& name : h.store.files(1)) {
        if (name.rfind("seg-", 0) != 0) continue;
        SCOPED_TRACE(name);
        check_segment_start(split(h.store.read(1, name)));
        // ffprobe reads every segment on its own; its first video frame is a key frame.
        const auto frames = ffprobe(h.store.dir(1) / name,
                                    "-select_streams v:0 -show_entries frame=key_frame -of csv=p=0");
        ASSERT_TRUE(frames.has_value());
        EXPECT_EQ(frames->substr(0, 1), "1") << *frames;
    }
}

TEST(Tst122, ContentOutputOfTst121) {
    const std::string path = testutil::content_path("svc-1.ts");
    if (!testutil::content_exists(path)) return;
    Harness filtered;   // the output of TST-121: first 12 s as TS filter packets
    feed_file(filtered, path, 0, testutil::packets_for_seconds(12));
    std::set<std::uint16_t> pids;
    std::size_t packets = 0;
    ASSERT_FALSE(filtered.written.empty());
    for (const auto& [n, seg] : filtered.written) {
        for (const Bytes& p : seg) {
            pids.insert(al::ts_pid(p.data()));
            EXPECT_EQ((p[3] >> 6) & 0x3, 0) << "seg-" << n;
            ++packets;
        }
    }
    EXPECT_EQ(pids, (std::set<std::uint16_t>{0, 4096, 256, 257}));   // no null packets (8191)
    // The same 12 s with every PID of the file (null packets, SDT): AL-OUT drops the others itself.
    Harness all;
    feed_file(all, path, 0, testutil::packets_for_seconds(12), true);
    EXPECT_EQ(all.written, filtered.written);
    std::printf("TST-122 measured: %zu segments, %zu packets, PIDs 0, 4096, 256, 257 only, all '00'\n",
                filtered.written.size(), packets);
}

TEST(Tst124, ContentGap) {   // second input: 5 s, a gap of 2 s of content removed, 5 s
    const std::string path = testutil::content_path("svc-1.ts");
    if (!testutil::content_exists(path) || !ffprobe_available()) return;
    Harness h;
    feed_file(h, path, 0, testutil::packets_for_seconds(5));
    const std::size_t boundary = h.fed.size();
    feed_file(h, path, testutil::packets_for_seconds(7), testutil::packets_for_seconds(5));
    check_boundary(h, boundary);
    // Specification 1.5: the segment being built at the gap is discarded, so the segment before the
    // marked one was closed at a key-frame start that lies before the gap (REQ-23), not at the gap.
    EXPECT_TRUE(h.logger.contains("segment discarded: forward PCR jump"));
    const long k = marked_segment(h);
    if (k >= 1) {
        const std::vector<Bytes> before = h.segment(static_cast<std::uint64_t>(k - 1));
        ASSERT_GE(before.size(), 3u);
        // The last video packet of the segment, searched from its key frame on (PAT and PMT packets
        // repeat byte for byte, so they cannot be located in the input).
        auto last_video = std::find_if(before.rbegin(), before.rend(),
                                       [](const Bytes& p) { return al::ts_pid(p.data()) == 256; });
        std::size_t next = fed_index(h, *last_video, fed_index(h, before[2])) + 1;
        while (next < h.fed.size() && al::ts_pid(h.fed[next].data()) != 256) ++next;
        ASSERT_LT(next, boundary) << "the segment before the marked one ends at the gap";
        EXPECT_TRUE(al::ts_pusi(h.fed[next].data()) && al::ts_random_access(h.fed[next].data()))
            << "the next video packet after seg-" << k - 1 << " is not a key-frame start";
    }
    for (const std::string& name : h.store.files(1)) {
        if (name.rfind("seg-", 0) != 0) continue;
        SCOPED_TRACE(name);
        EXPECT_TRUE(ffprobe(h.store.dir(1) / name, "-show_programs -show_streams").has_value());
    }
}

TEST(Tst124, ContentLoop) {
    const std::string path = testutil::content_path("svc-1.ts");
    if (!testutil::content_exists(path) || !ffprobe_available()) return;
    Harness h;
    const std::size_t total = static_cast<std::size_t>(std::filesystem::file_size(path) / 188);
    const std::size_t last5 = testutil::packets_for_seconds(5);
    feed_file(h, path, total - last5, last5);                 // last 5 s of the file
    const std::size_t boundary = h.fed.size();
    feed_file(h, path, 0, testutil::packets_for_seconds(8));  // then its first 8 s (D-08)
    check_boundary(h, boundary);
    // The marked segment is listed (#EXT-X-DISCONTINUITY) or has left (#EXT-X-DISCONTINUITY-SEQUENCE:1).
    std::string text;
    for (const std::string& l : h.playlist()) text += l + "\n";
    EXPECT_NE(text.find("#EXT-X-DISCONTINUITY"), std::string::npos) << text;
    EXPECT_TRUE(h.logger.contains("#EXT-X-DISCONTINUITY before"));
    for (const std::string& name : h.store.files(1)) {
        if (name.rfind("seg-", 0) != 0) continue;
        SCOPED_TRACE(name);
        EXPECT_TRUE(ffprobe(h.store.dir(1) / name, "-show_programs -show_streams").has_value());
    }
}

}  // namespace
