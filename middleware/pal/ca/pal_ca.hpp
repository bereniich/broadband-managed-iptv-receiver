// PAL-CA: the CA SDK of the platform (ICaSystem, IF-INT-04; specification 1.7, issue #63).
//
// A separate library (`pal_ca`) that depends only on the IF-INT-04 headers: it reaches the
// descrambler through the key slot of the DTV SDK (IDemux::set_key / clear_keys), never through the
// HAL. It keeps no copy of the key and never logs it (HLR-16).
#pragma once

#include "pal/ca_sdk.hpp"
#include "pal/platform.hpp"

namespace pal {

class CaSystem : public ICaSystem {
public:
    // `logger` may be null (no log lines).
    CaSystem(IDemux& demux, ILogger* logger);

    bool start_descrambling(const std::uint16_t* pids, std::size_t pid_count, const std::uint8_t key[16]) override;
    void stop_descrambling() override;

private:
    IDemux& demux_;
    ILogger* logger_;
};

}  // namespace pal
