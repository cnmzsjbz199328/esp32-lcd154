#pragma once

// Keep the endpoint in one place.  A deployment-specific build may override
// COMPANION_BACKEND_BASE without changing any app or task code.
#ifndef COMPANION_BACKEND_BASE
#define COMPANION_BACKEND_BASE "https://esp32-cyber-backend.tj15982183241.workers.dev"
#endif

namespace companion {
namespace services {

static constexpr const char* backend_base_url() {
    return COMPANION_BACKEND_BASE;
}

}  // namespace services
}  // namespace companion
