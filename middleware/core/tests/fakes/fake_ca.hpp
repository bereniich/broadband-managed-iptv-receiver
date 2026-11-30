// Fake CA SDK of the AL unit tests (Sections 2.2.7 and 5.3.1, "AL fakes"; specification 1.7, #63):
// records start_descrambling / stop_descrambling in the call log and loads the key into the key slot
// of the fake demux, as PAL-CA does over IDemux (rule R6). The arguments are checked as the contract of
// ICaSystem says (Section 3.9.2); the test can make it refuse (TST-134 (g)).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "fakes/call_log.hpp"
#include "fakes/fake_demux.hpp"
#include "pal/ca_sdk.hpp"

namespace fakes {

class FakeCa : public pal::ICaSystem {
public:
    static constexpr std::uint16_t kMaxPid = 0x1FFF;

    explicit FakeCa(FakeDemux& demux, CallLog* log = nullptr) : demux_(demux), log_(log) {}

    bool start_descrambling(const std::uint16_t* pids, std::size_t pid_count,
                            const std::uint8_t key[16]) override {
        std::string entry = "start_descrambling";
        for (std::size_t i = 0; pids != nullptr && i < pid_count; ++i) {
            entry += (i == 0 ? " " : ",") + std::to_string(pids[i]);
        }
        bool valid = pids != nullptr && pid_count != 0 && key != nullptr && !refuse_;
        for (std::size_t i = 0; valid && i < pid_count; ++i) valid = pids[i] <= kMaxPid;
        if (!valid) {
            record(log_, entry + " -> false");
            return false;
        }
        demux_.load_key(pids, pid_count, key);
        record(log_, entry);   // the key bytes are never recorded (REQ-55)
        return true;
    }

    void stop_descrambling() override {
        record(log_, "stop_descrambling");
        demux_.unload_keys();
    }

    // ---- test side: start_descrambling returns false while set (EV-FILTER-FAIL, T-34, ER-26).
    void refuse(bool on) { refuse_ = on; }

private:
    FakeDemux& demux_;
    CallLog* log_;
    bool refuse_ = false;
};

}  // namespace fakes
