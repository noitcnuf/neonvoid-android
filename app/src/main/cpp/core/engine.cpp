#include "engine.h"

GameConfig cfg;
GameContext ctx;
std::vector<EntityState> entityStates;
std::vector<EntityGeometry> entityGeometries;
std::vector<InstanceDataColorCompressed> instanceBufferCPU;
std::vector<size_t> activeEntityIndices;
std::vector<size_t> freeEntityIndices;
EntityState playerState;
EntityGeometry playerGeo;
std::mt19937 rng;
std::uniform_real_distribution<float> dist01(0.0f, 1.0f);

