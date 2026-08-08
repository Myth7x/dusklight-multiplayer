#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <unordered_map>

struct fopAc_ac_c;

namespace dusk::multiplayer {

class WorldSync {
public:
    wire::WorldSnapshotPayload capture();
    void apply(const wire::WorldSnapshotPayload& snapshot);
    void reset();

private:
    static int capture_actor(void* actor, void* data);
    static int find_actor(void* actor, void* data);
    fopAc_ac_c* find_local(const wire::ActorStatePayload& state);
    bool is_remote_process(uint32_t process) const;
    uint32_t network_id(fopAc_ac_c* actor);

    wire::WorldSnapshotPayload* m_capture = nullptr;
    std::unordered_map<fopAc_ac_c*, uint32_t> m_actor_ids;
    std::unordered_map<uint32_t, uint32_t> m_remote_ids;
    uint32_t m_next_id = 1;
};

} // namespace dusk::multiplayer
