#include "dm.hpp"

namespace datamodel {

// Windows has no DataModel::InstanceOffset (0 = unavailable): gov::game()
// already returns the DataModel base, and the fields are read from it
// directly. The offset subtraction is kept for completeness if it ever
// becomes available.
static uptr dataModel(uptr game) {
    if (!memory::valid(game) || gov::game(memory::base()) != game)
        return 0;

    const auto offset = static_cast<uintptr_t>(Offsets::DataModel::InstanceOffset);
    if (!offset)
        return game;
    return game >= offset ? game - offset : 0;
}

uint64_t gameId(uptr game) {
    auto base = dataModel(game);
    if (!base || !Offsets::DataModel::GameId)
        return 0;

    uint64_t id = 0;
    if (!memory::read(base + Offsets::DataModel::GameId, &id, sizeof(id)))
        return 0;

    return id;
}

uint64_t placeId(uptr game) {
    auto base = dataModel(game);
    if (!base || !Offsets::DataModel::PlaceId)
        return 0;

    uint64_t id = 0;
    if (!memory::read(base + Offsets::DataModel::PlaceId, &id, sizeof(id)))
        return 0;

    return id;
}

}
