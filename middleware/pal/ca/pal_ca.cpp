#include "pal_ca.hpp"

#include <string>

namespace pal {

namespace {

constexpr const char* kModule = "PAL-CA";
constexpr std::uint16_t kMaxPid = 0x1FFF;

std::string pid_list(const std::uint16_t* pids, std::size_t pid_count) {
    std::string list;
    for (std::size_t i = 0; pids != nullptr && i < pid_count; ++i) list += (i > 0 ? "," : "") + std::to_string(pids[i]);
    return list;
}

}  // namespace

CaSystem::CaSystem(IDemux& demux, ILogger* logger) : demux_(demux), logger_(logger) {}

bool CaSystem::start_descrambling(const std::uint16_t* pids, std::size_t pid_count, const std::uint8_t key[16]) {
    bool valid = pids != nullptr && pid_count > 0 && key != nullptr;
    for (std::size_t i = 0; valid && i < pid_count; ++i) valid = pids[i] <= kMaxPid;
    if (!valid) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Error, kModule, "descrambling refused for PIDs [" + pid_list(pids, pid_count) + "]");
        }
        return false;
    }
    demux_.set_key(pids, pid_count, key);  // the key slot of the DTV SDK
    if (logger_ != nullptr) logger_->log(LogLevel::Info, kModule, "descrambling started for PIDs " + pid_list(pids, pid_count));
    return true;
}

void CaSystem::stop_descrambling() {
    demux_.clear_keys();
    if (logger_ != nullptr) logger_->log(LogLevel::Info, kModule, "descrambling stopped");
}

}  // namespace pal
