#include "world_sync.hpp"

#include "d/actor/d_a_player.h"
#include "d/d_com_inf_game.h"
#include "f_op/f_op_actor.h"
#include "f_op/f_op_actor_iter.h"
#include "f_op/f_op_actor_mng.h"
#include "f_pc/f_pc_name.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dusk::multiplayer {
namespace {

uint64_t stage_id(const char* name) {
    uint64_t hash = 1469598103934665603ULL;
    if (name == nullptr) {
        return hash;
    }
    for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(name);
         *cursor != 0; ++cursor) {
        hash ^= *cursor;
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct FindContext {
    WorldSync* sync = nullptr;
    const wire::ActorStatePayload* state = nullptr;
    fopAc_ac_c* actor = nullptr;
    float distance = 0.0f;
};

} // namespace

uint32_t WorldSync::network_id(fopAc_ac_c* actor) {
    const auto [it, inserted] = m_actor_ids.emplace(actor, m_next_id);
    if (inserted) {
        ++m_next_id;
    }
    return it->second;
}

int WorldSync::capture_actor(void* actor_data, void* data) {
    auto* actor = static_cast<fopAc_ac_c*>(actor_data);
    auto* sync = static_cast<WorldSync*>(data);
    if (actor == nullptr || sync->m_capture == nullptr ||
        fopAcM_GetProfName(actor) == fpcNm_ALINK_e ||
        sync->m_capture->actors.size() >= wire::kMaxWorldActors) {
        return 0;
    }

    wire::ActorStatePayload state;
    state.net_id = sync->network_id(actor);
    state.profile = static_cast<uint16_t>(fopAcM_GetProfName(actor));
    state.set_id = actor->setID;
    state.parameters = fopAcM_GetParam(actor);
    state.room = actor->current.roomNo;
    state.argument = static_cast<uint8_t>(actor->argument);
    state.flags = static_cast<uint16_t>(actor->actor_status);
    state.health = actor->health;
    state.angle_x = actor->current.angle.x;
    state.angle_y = actor->current.angle.y;
    state.angle_z = actor->current.angle.z;
    state.pos_x = actor->current.pos.x;
    state.pos_y = actor->current.pos.y;
    state.pos_z = actor->current.pos.z;
    state.scale_x = actor->scale.x;
    state.scale_y = actor->scale.y;
    state.scale_z = actor->scale.z;
    state.speed_x = actor->speed.x;
    state.speed_y = actor->speed.y;
    state.speed_z = actor->speed.z;
    sync->m_capture->actors.push_back(state);
    return 0;
}

int WorldSync::find_actor(void* actor_data, void* data) {
    auto* actor = static_cast<fopAc_ac_c*>(actor_data);
    auto* context = static_cast<FindContext*>(data);
    if (actor == nullptr || context->sync == nullptr || context->state == nullptr ||
        fopAcM_GetProfName(actor) == fpcNm_ALINK_e ||
        context->sync->is_remote_process(fopAcM_GetID(actor))) {
        return 0;
    }
    const wire::ActorStatePayload& state = *context->state;
    if (fopAcM_GetProfName(actor) != static_cast<s16>(state.profile) ||
        actor->setID != state.set_id || fopAcM_GetParam(actor) != state.parameters ||
        actor->current.roomNo != state.room) {
        return 0;
    }

    const float dx = actor->current.pos.x - state.pos_x;
    const float dy = actor->current.pos.y - state.pos_y;
    const float dz = actor->current.pos.z - state.pos_z;
    const float distance = dx * dx + dy * dy + dz * dz;
    if (context->actor == nullptr || distance < context->distance) {
        context->actor = actor;
        context->distance = distance;
    }
    return 0;
}

bool WorldSync::is_remote_process(uint32_t process) const {
    return std::any_of(m_remote_ids.begin(), m_remote_ids.end(),
                       [process](const auto& entry) { return entry.second == process; });
}

fopAc_ac_c* WorldSync::find_local(const wire::ActorStatePayload& state) {
    FindContext context{this, &state, nullptr, 0.0f};
    fopAcIt_Executor(&WorldSync::find_actor, &context);
    return context.actor;
}

wire::WorldSnapshotPayload WorldSync::capture() {
    wire::WorldSnapshotPayload snapshot;
    snapshot.stage_id = stage_id(dComIfGp_getStartStageName());
    snapshot.room = static_cast<int8_t>(dComIfGp_roomControl_getStayNo());
    snapshot.event_mode = dComIfGp_event_getMode();
    snapshot.event_flag = dComIfGp_event_runCheck() ? 1 : 0;
    for (int bit = 0; bit < 32; ++bit) {
        if (dComIfGs_isZoneSwitch(bit, snapshot.room)) {
            snapshot.zone_switches |= 1U << bit;
        }
    }
    if (const char* event_name = dComIfGp_getEventManager().getRunEventName(); event_name != nullptr) {
        snapshot.event_name.assign(event_name,
                                   std::min(std::strlen(event_name), wire::kMaxEventNameBytes));
    }

    m_capture = &snapshot;
    fopAcIt_Executor(&WorldSync::capture_actor, this);
    m_capture = nullptr;
    return snapshot;
}

void WorldSync::apply(const wire::WorldSnapshotPayload& snapshot) {
    if (snapshot.stage_id != stage_id(dComIfGp_getStartStageName())) {
        return;
    }
    for (int bit = 0; bit < 32; ++bit) {
        const bool wanted = (snapshot.zone_switches & (1U << bit)) != 0;
        const bool current = dComIfGs_isZoneSwitch(bit, snapshot.room) != 0;
        if (wanted != current) {
            if (wanted) {
                dComIfGs_onZoneSwitch(bit, snapshot.room);
            } else {
                dComIfGs_offZoneSwitch(bit, snapshot.room);
            }
        }
    }

    std::unordered_map<uint32_t, bool> seen;
    seen.reserve(snapshot.actors.size());
    for (const wire::ActorStatePayload& state : snapshot.actors) {
        if (state.profile == static_cast<uint16_t>(fpcNm_ALINK_e)) {
            continue;
        }

        fopAc_ac_c* actor = nullptr;
        const auto existing = m_remote_ids.find(state.net_id);
        if (existing != m_remote_ids.end()) {
            actor = fopAcM_SearchByID(static_cast<fpc_ProcID>(existing->second));
            if (actor == nullptr) {
                m_remote_ids.erase(existing);
            }
        }
        if (actor == nullptr) {
            actor = find_local(state);
            if (actor != nullptr) {
                m_remote_ids[state.net_id] = static_cast<uint32_t>(fopAcM_GetID(actor));
            }
        }
        if (actor == nullptr) {
            cXyz position{state.pos_x, state.pos_y, state.pos_z};
            csXyz angle{state.angle_x, state.angle_y, state.angle_z};
            cXyz scale{state.scale_x, state.scale_y, state.scale_z};
            const fpc_ProcID process = fopAcM_create(
                static_cast<s16>(state.profile), state.set_id, state.parameters, &position,
                state.room, &angle, &scale, static_cast<s8>(state.argument), nullptr);
            if (process == fpcM_ERROR_PROCESS_ID_e) {
                continue;
            }
            m_remote_ids[state.net_id] = static_cast<uint32_t>(process);
            actor = fopAcM_SearchByID(process);
        }
        if (actor == nullptr) {
            continue;
        }

        actor->current.roomNo = state.room;
        actor->current.pos = cXyz{state.pos_x, state.pos_y, state.pos_z};
        actor->old.pos = actor->current.pos;
        actor->current.angle = {state.angle_x, state.angle_y, state.angle_z};
        actor->shape_angle = actor->current.angle;
        actor->scale = cXyz{state.scale_x, state.scale_y, state.scale_z};
        actor->speed = cXyz{state.speed_x, state.speed_y, state.speed_z};
        actor->health = state.health;
        seen[state.net_id] = true;
    }

    for (auto it = m_remote_ids.begin(); it != m_remote_ids.end();) {
        if (seen.contains(it->first)) {
            ++it;
            continue;
        }
        if (fopAc_ac_c* actor = fopAcM_SearchByID(static_cast<fpc_ProcID>(it->second));
            actor != nullptr) {
            fopAcM_delete(actor);
        }
        it = m_remote_ids.erase(it);
    }
}

void WorldSync::reset() {
    for (const auto& [network, process] : m_remote_ids) {
        (void)network;
        if (fopAc_ac_c* actor = fopAcM_SearchByID(static_cast<fpc_ProcID>(process));
            actor != nullptr) {
            fopAcM_delete(actor);
        }
    }
    m_remote_ids.clear();
    m_actor_ids.clear();
    m_next_id = 1;
}

} // namespace dusk::multiplayer
