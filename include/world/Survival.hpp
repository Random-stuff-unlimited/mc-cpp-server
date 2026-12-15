#ifndef SURVIVAL_HPP
#define SURVIVAL_HPP

#include <cstdint>

class Buffer;
class Level;
class Player;
class Server;
enum class Pose : uint8_t;

// Hunger, natural regeneration, breathing and the player's own state vanilla keeps in LivingEntity / Player /
// ServerPlayer: FoodData.tick, LivingEntity.baseTick (air, drowning), the water state of Entity.baseTick, the pose,
// the exhaustion of movements, jumps, attacks, damage and mining, and SET_HEALTH / SET_ENTITY_DATA when they change.
// Game thread only.
class Parrot;

namespace Survival {
	enum class Difficulty { Peaceful = 0, Easy = 1, Normal = 2, Hard = 3 };

	// Entity data entries sent when they change (SurvivalState.dirtyData bits)
	constexpr int DATA_AIR_SUPPLY	= 1; // Entity.DATA_AIR_SUPPLY_ID
	constexpr int DATA_LIVING_FLAGS = 2; // LivingEntity.DATA_LIVING_ENTITY_FLAGS
	constexpr int DATA_POSE			= 4; // Entity.DATA_POSE_ID
	constexpr int DATA_SHARED_FLAGS = 8; // Entity.DATA_SHARED_FLAGS_ID
	constexpr int DATA_EFFECTS		= 16; // LivingEntity.DATA_EFFECT_PARTICLES and DATA_EFFECT_AMBIENCE_ID
	constexpr int DATA_ABSORPTION	= 32; // Player.DATA_PLAYER_ABSORPTION_ID
	constexpr int DATA_SHOULDERS	= 64; // Player.DATA_SHOULDER_PARROT_LEFT / RIGHT
	constexpr int MAX_AIR_SUPPLY	= 300;

	// The world's difficulty (config "difficulty": peaceful, easy, normal, hard)
	Difficulty difficulty(Server& server);

	// Player.causeFoodExhaustion: nothing for invulnerable players (creative, spectator)
	void causeFoodExhaustion(Player& player, float exhaustion);
	// LivingEntity.heal
	void heal(Player& player, float amount);
	// Player.isHurt
	bool isHurt(const Player& player);
	// Entity.getEyeHeight of the current pose: 1.62 standing, 1.27 crouching, 0.4 swimming
	double eyeHeight(const Player& player);
	// Entity.igniteForTicks: burns at least this long
	void igniteForTicks(Player& player, int ticks);
	bool isOnFire(const Player& player);

	// ServerPlayer.jumpFromGround: the exhaustion of a jump
	void jumpFromGround(Level& level, Player& player);
	// ServerPlayer.checkMovementStatistics: exhaustion of the distance moved (sprinting, swimming, in water)
	void checkMovementStatistics(Level& level, Player& player, double dx, double dy, double dz);
	// ServerPlayer.checkRidingStatistics: each tick, the distance its vehicle took it (minecart_one_cm, horse_one_cm...)
	void checkRidingStatistics(Level& level, Player& player);
	// ServerGamePacketListenerImpl.handleMovePlayer's part: jump (on the ground, now in the air and going up), then the
	// movement. Called with the position already set, before onGround is updated
	void onMove(Level& level, Player& player, double dx, double dy, double dz, bool packetOnGround);

	// Every tick (ServerPlayer.doTick): water state, air and drowning, the used item, peaceful regeneration, pose,
	// FoodData.tick, then SET_HEALTH if health, food or "saturation is zero" changed
	void tick(Level& level, Player& player);
	// FoodData.tick alone
	void tickFood(Level& level, Player& player);
	// The entity data that changed this tick, to the player and the ones that see it (ServerEntity.sendDirtyEntityData)
	void sendDirtyData(Server& server, Player& player);
	// The syncable attributes that changed (UPDATE_ATTRIBUTES), to the viewers and the player
	void sendDirtyAttributes(Server& server, Player& player);
	// The entity data that isn't at its default value, for a new viewer (ADD_ENTITY's getNonDefaultValues). Writes
	// nothing and returns false when everything is at its default
	bool writeNonDefaultData(Buffer& data, const Player& player);
	// SET_HEALTH now, remembered like ServerPlayer.lastSentHealth / lastSentFood
	void sendHealth(Server& server, Player& player);
	// After a respawn: everything again (ServerPlayer.restoreFrom / reset: lastSentHealth = -1...)
	void reset(Player& player);
	// The player's pose, and the entity data to tell the viewers when it changed (sleeping, crouching...)
	void setPose(Player& player, Pose pose);
	// Player.setEntityOnShoulder: the parrot leaves the level for a free shoulder; false if both are taken
	bool setParrotOnShoulder(Level& level, Player& player, Parrot& parrot);
	// Player.removeEntitiesOnShoulder: the parrots fly off (falling, in water, flying, sleeping, hurt, leaving)
	void removeParrotsFromShoulders(Level& level, Player& player);
	// Player.getDestroySpeed: the held tool's speed on that block, efficiency, haste or conduit power, mining fatigue,
	// underwater (without aqua affinity) and off the ground
	float destroySpeed(Level& level, const Player& player, int state);
	// BlockState.getDestroyProgress: the part of the block broken per tick (1 or more: broken at once)
	float destroyProgress(Level& level, const Player& player, int state);
	// ServerPlayerGameMode.tick: the cracks of the block being mined, to the other players near it
	void tickDestroy(Level& level, Player& player);
} // namespace Survival

#endif
