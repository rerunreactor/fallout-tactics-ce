// encounter.h -- the forces of a random encounter: what `RollEncounter` picks on
// the world map and `Scene::PlaceEncounter` puts on the encounter's map.

#ifndef GAME_ENCOUNTER_H
#define GAME_ENCOUNTER_H

#include <cstdint>
#include <string>
#include <vector>

namespace game {

struct EncounterUnit {
    std::string entPath;
    int32_t level = 1;
};

struct EncounterForce {
    std::string name;
    std::string align;    // "good", "bad" or "critter"
    std::vector<EncounterUnit> units;
};

}  // namespace game

#endif  // GAME_ENCOUNTER_H
