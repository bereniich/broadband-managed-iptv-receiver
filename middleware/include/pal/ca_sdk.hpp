// middleware/include/pal/ca_sdk.hpp — IF-INT-04, CA SDK part (since 1.7)
// The conditional-access SDK of the platform (Lecture 5: key delivery, authorization and
// descrambling, usually from a separate vendor). The AL hands the key of a protected service to
// the CA SDK; the CA SDK loads it into the descrambler of the DTV SDK (IDemux::set_key, the key
// slot) and removes it again. The AL sets keys only through this interface (rule R6).
#pragma once
#include <cstddef>
#include <cstdint>

namespace pal {

class ICaSystem {
public:
    virtual ~ICaSystem() = default;
    // Authorizes descrambling of these elementary-stream PIDs with a 128-bit key (D-04) and loads
    // the key into the descrambler of the DTV SDK; replaces an earlier key of these PIDs. Returns
    // false and loads nothing for an empty list, a missing key or a PID above 0x1FFF.
    virtual bool start_descrambling(const std::uint16_t* pids, std::size_t pid_count,
                                    const std::uint8_t key[16]) = 0;
    // Ends all descrambling: the keys are removed from the descrambler.
    virtual void stop_descrambling() = 0;
};

}  // namespace pal
