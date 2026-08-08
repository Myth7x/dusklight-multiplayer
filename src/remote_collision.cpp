#include "remote_collision.hpp"

#include "d/actor/d_a_npc_cd2.h"
#include "d/d_com_inf_game.h"

namespace dusk::multiplayer {

void RemotePlayerCollision::initialize() {
    m_status.Init(0xd9, 0xff, nullptr);
    m_status.SetRoomId(0);
    m_cylinder.SetStts(&m_status);
    m_cylinder.Set(daNpcCd2_c::m_cylDat);
    m_cylinder.SetR(35.0f);
    m_cylinder.SetH(120.0f);
    m_initialized = true;
}

bool RemotePlayerCollision::submit(wire::PlayerStatePayload& state) {
    if (!m_initialized) {
        initialize();
    }

    const cXyz correction = *m_status.GetCCMoveP();
    const bool collided = correction.x != 0.0f || correction.y != 0.0f || correction.z != 0.0f;
    state.pos_x += correction.x;
    state.pos_y += correction.y;
    state.pos_z += correction.z;
    m_status.ClrCcMove();
    m_status.SetRoomId(state.room);

    cXyz position{state.pos_x, state.pos_y, state.pos_z};
    m_cylinder.SetC(position);
    dComIfG_Ccsp()->Set(&m_cylinder);
    return collided;
}

} // namespace dusk::multiplayer
