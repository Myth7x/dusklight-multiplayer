#pragma once

#include "protocol.hpp"

#include "d/d_cc_d.h"

namespace dusk::multiplayer {

class RemotePlayerCollision {
public:
    bool submit(wire::PlayerStatePayload& state);

private:
    void initialize();

    bool m_initialized = false;
    dCcD_Stts m_status;
    dCcD_Cyl m_cylinder;
};

} // namespace dusk::multiplayer
