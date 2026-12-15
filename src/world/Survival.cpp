#include "world/Stats.hpp"
#include "world/Survival.hpp"

#include "PacketIds.hpp"
#include "data/GameData.hpp"
#include "network/buffer.hpp"
#include "network/packet.hpp"
#include "network/server.hpp"
#include "player.hpp"
#include "world/Combat.hpp"
#include "world/Level.hpp"
#include "world/blocks/Fire.hpp"
#include "world/PlayerTracker.hpp"
#include "world/item/ItemUse.hpp"
#include "world/item/Enchantments.hpp"
#include "world/entity/mobs/FlyingAnimals.hpp"
#include "world/entity/EntityManager.hpp"
#include "world/entity/Vehicles.hpp"
#include "world/entity/mobs/FarmAnimals.hpp"
#include "world/entity/mobs/HelperMobs.hpp"
#include "world/entity/mobs/Horses.hpp"
#include "world/entity/mobs/Strider.hpp"

#include <cmath>
#include <optional>

namespace {
	constexpr int	ENTITY_EVENT_DROWN	= 67; // EntityEvent: bubbles around a drowning entity
	constexpr int	AIR_DATA_INDEX		= 1;  // Entity.DATA_AIR_SUPPLY_ID
	constexpr int	POSE_DATA_INDEX		= 6;  // Entity.DATA_POSE_ID
	constexpr int	LIVING_FLAGS_INDEX	= 8;  // LivingEntity.DATA_LIVING_ENTITY_FLAGS
	constexpr int	BYTE_SERIALIZER		= 0;  // EntityDataSerializers.BYTE
	constexpr int	INT_SERIALIZER		= 1;  // EntityDataSerializers.INT
	constexpr int	POSE_SERIALIZER		= 20; // EntityDataSerializers.POSE
	constexpr int	FLOAT_SERIALIZER	= 3;  // EntityDataSerializers.FLOAT
	constexpr int	BOOLEAN_SERIALIZER	= 8;  // EntityDataSerializers.BOOLEAN
	constexpr int	PARTICLES_SERIALIZER = 17; // EntityDataSerializers.PARTICLES
	constexpr int	EFFECT_PARTICLES_INDEX = 10; // LivingEntity.DATA_EFFECT_PARTICLES
	constexpr int	EFFECT_AMBIENCE_INDEX  = 11; // LivingEntity.DATA_EFFECT_AMBIENCE_ID
	constexpr int	ABSORPTION_INDEX	   = 17; // Player.DATA_PLAYER_ABSORPTION_ID
	constexpr int	HEAD_SLOT			= 5;  // Inventory window slot of the helmet

	bool invulnerable(const Player& player) { return player.getGameMode() == GameMode::Creative || player.getGameMode() == GameMode::Spectator; }

	// Avatar.POSES: height and eye height of each pose the player takes
	double poseHeight(Pose pose) { return pose == Pose::Swimming ? 0.6F : pose == Pose::Crouching ? 1.5F : 1.8F; }
	double poseEyeHeight(Pose pose) { return pose == Pose::Swimming ? 0.4F : pose == Pose::Crouching ? 1.27F : 1.62F; }

	AABB boxAt(const Player& player, Pose pose) {
		double half = Player::BB_WIDTH / 2.0;
		return {player.getX() - half, player.getY(), player.getZ() - half, player.getX() + half, player.getY() + poseHeight(pose), player.getZ() + half};
	}

	// Entity.updateInWaterStateAndDoWaterCurrentPushing / updateFluidHeightAndDoFluidPushing(WATER): water reaches the box
	bool touchesWater(Level& level, const AABB& entityBox) {
		AABB box = entityBox.deflate(0.001);
		for (int x = Mth::floor(box.minX); x < Mth::ceil(box.maxX); x++) {
			for (int y = Mth::floor(box.minY); y < Mth::ceil(box.maxY); y++) {
				for (int z = Mth::floor(box.minZ); z < Mth::ceil(box.maxZ); z++) {
					FluidState fluid = level.getFluidState({x, y, z});
					if (level.fluids().isWater(fluid.type) && y + level.fluids().height(fluid, {x, y, z}) >= box.minY) return true;
				}
			}
		}
		return false;
	}

	// Entity.updateFluidOnEyes: the water's surface is above the eyes
	bool eyeInWater(Level& level, const Player& player) {
		double	   eyeY = player.getY() + Survival::eyeHeight(player);
		BlockPos   pos{Mth::floor(player.getX()), Mth::floor(eyeY), Mth::floor(player.getZ())};
		FluidState fluid = level.getFluidState(pos);
		return level.fluids().isWater(fluid.type) && pos.y + level.fluids().height(fluid, pos) > eyeY;
	}

	// LivingEntity.onClimbable: in a #climbable block, or an open trapdoor above a ladder facing the same way
	bool onClimbable(Level& level, const Player& player) {
		if (player.getGameMode() == GameMode::Spectator) return false;
		const GameData&		 gameData = level.gameData();
		const BlockRegistry& blocks	  = level.blocks();
		BlockPos			 pos{Mth::floor(player.getX()), Mth::floor(player.getY()), Mth::floor(player.getZ())};
		int					 state = level.getBlockState(pos);
		int					 block = blocks.blockOf(state);
		if (gameData.isInTag("minecraft:block", "minecraft:climbable", block)) return true;
		if (!gameData.isInstanceOf(block, "TrapDoorBlock") || !blocks.getBool(state, blocks.property("open"))) return false;
		int below = level.getBlockState(pos.below());
		return blocks.blockOf(below) == gameData.getStaticId("minecraft:block", "minecraft:ladder") &&
			   blocks.get(below, blocks.property("facing")) == blocks.get(state, blocks.property("facing"));
	}

	// The level of Respiration on the helmet (the OXYGEN_BONUS attribute it gives: 1 per level), 0 if none
	int respirationLevel(const GameData& gameData, const Player& player) {
		return ItemUse::enchantmentLevel(gameData, player.inventory().get(HEAD_SLOT), "minecraft:respiration");
	}

	// LivingEntity.decreaseAirSupply: with an oxygen bonus, a chance to keep the air
	int decreaseAirSupply(const GameData& gameData, Player& player, int air) {
		double bonus = respirationLevel(gameData, player);
		return bonus > 0.0 && player.random().nextDouble() >= 1.0 / (bonus + 1.0) ? air : air - 1;
	}

	// LivingEntity.increaseAirSupply
	int increaseAirSupply(int air) { return std::min(air + 4, Survival::MAX_AIR_SUPPLY); }

	// Entity.baseTick's water state and LivingEntity.baseTick's air
	void baseTick(Level& level, Player& player) {
		SurvivalState& state = player.survival();
		state.inWater		 = touchesWater(level, boxAt(player, state.pose));
		if (state.inWater) player.combat().fallDistance = 0; // resetFallDistance
		// Entity.baseTick: burning, 1 damage a second (not in lava, which hurts on its own)
		if (state.remainingFireTicks > 0) {
			if (state.remainingFireTicks % 20 == 0) {
				bool inLava = level.fluids().isLava(level.getFluidState({Mth::floor(player.getX()), Mth::floor(player.getY()), Mth::floor(player.getZ())}).type);
				if (!inLava) Combat::damage(level.server(), player, 1.0F, {"minecraft:on_fire", nullptr});
			}
			state.remainingFireTicks--;
		}
		bool wasEyeInWater = state.eyeInWater;
		state.eyeInWater   = eyeInWater(level, player);
		// Entity.updateSwimming (isUnderWater: wasEyeInWater && isInWater)
		BlockPos feet{Mth::floor(player.getX()), Mth::floor(player.getY()), Mth::floor(player.getZ())};
		if (state.swimming) {
			state.swimming = player.isSprinting() && state.inWater;
		} else {
			state.swimming = player.isSprinting() && wasEyeInWater && state.inWater && level.fluids().isWater(level.getFluidState(feet).type);
		}

		// LivingEntity.baseTick: air under water (not in a bubble column), drowning at -20
		double	 eyeY = player.getY() + Survival::eyeHeight(player);
		BlockPos eye{Mth::floor(player.getX()), Mth::floor(eyeY), Mth::floor(player.getZ())};
		if (state.eyeInWater && level.blocks().blockOf(level.getBlockState(eye)) != level.bubbleColumnBlock()) {
			// canBreatheUnderwater: MobEffectUtil.hasWaterBreathing, and not invulnerable (abilities)
			if (!invulnerable(player) && !player.hasEffect(MobEffects::WaterBreathing) && !player.hasEffect(MobEffects::ConduitPower)) {
				player.setAirSupply(decreaseAirSupply(level.gameData(), player, player.getAirSupply()));
				if (player.getAirSupply() <= -20) { // shouldTakeDrowningDamage
					player.setAirSupply(0);
					Buffer event;
					event.writeInt(player.getPlayerID());
					event.writeByte(ENTITY_EVENT_DROWN);
					level.server().getPlayerTracker().broadcast(&player, PacketId::Play::Clientbound::ENTITY_EVENT, event, true);
					Combat::damage(level.server(), player, 2.0F, {"minecraft:drown", nullptr});
				}
			} else if (player.getAirSupply() < Survival::MAX_AIR_SUPPLY) {
				player.setAirSupply(increaseAirSupply(player.getAirSupply()));
			}
		} else if (player.getAirSupply() < Survival::MAX_AIR_SUPPLY) {
			player.setAirSupply(increaseAirSupply(player.getAirSupply()));
		}
		player.effects().tick(player); // LivingEntity.tickEffects
	}

	// ServerPlayer.tickRegeneration: in peaceful, health and saturation every second, food every half second
	void tickRegeneration(Level& level, Player& player) {
		if (Survival::difficulty(level.server()) != Survival::Difficulty::Peaceful) return; // naturalRegeneration: always on
		FoodData& food = player.foodData();
		int64_t	  tick = player.survival().tickCount;
		if (tick % 20 == 0) {
			if (player.combat().health < player.maxHealth()) Survival::heal(player, 1.0F);
			float saturation = food.getSaturationLevel();
			if (saturation < FoodData::MAX_SATURATION) food.setSaturation(saturation + 1.0F);
		}
		if (tick % 10 == 0 && food.needsFood()) food.setFoodLevel(food.getFoodLevel() + 1);
	}

	// Player.updatePlayerPose: swimming, crouching (sneaking, not flying) or standing, if the player fits. While
	// sleeping the sleeping pose is kept
	void updatePose(Level& level, Player& player) {
		SurvivalState& state = player.survival();
		if (state.sleeping) return;
		auto		   fits	 = [&](Pose pose) { return !level.hasBlockCollision(boxAt(player, pose).deflate(1.0E-7)); };
		if (!fits(Pose::Swimming)) return;
		Pose desired = state.swimming ? Pose::Swimming : player.isShiftKeyDown() && !state.flying ? Pose::Crouching : Pose::Standing;
		if (player.getGameMode() == GameMode::Spectator || fits(desired)) {
			Survival::setPose(player, desired);
		} else {
			Survival::setPose(player, fits(Pose::Crouching) ? Pose::Crouching : Pose::Swimming);
		}
	}

	void writeAir(Buffer& data, const Player& player) {
		data.writeUByte(AIR_DATA_INDEX);
		data.writeVarInt(INT_SERIALIZER);
		data.writeVarInt(player.getAirSupply());
	}
	void writeLivingFlags(Buffer& data, const Player& player) {
		data.writeUByte(LIVING_FLAGS_INDEX);
		data.writeVarInt(BYTE_SERIALIZER);
		data.writeUByte(player.survival().livingFlags);
	}
	void writeSharedFlags(Buffer& data, const Player& player) {
		data.writeUByte(0); // Entity.DATA_SHARED_FLAGS_ID
		data.writeVarInt(BYTE_SERIALIZER);
		data.writeUByte(player.survival().sharedFlags);
	}
	void writeEffects(Buffer& data, const Player& player) {
		data.writeUByte(EFFECT_PARTICLES_INDEX);
		data.writeVarInt(PARTICLES_SERIALIZER);
		player.effects().writeParticles(data, player.effectGameData());
		data.writeUByte(EFFECT_AMBIENCE_INDEX);
		data.writeVarInt(BOOLEAN_SERIALIZER);
		data.writeBool(player.survival().effectAmbience);
	}
	void writeAbsorption(Buffer& data, const Player& player) {
		data.writeUByte(ABSORPTION_INDEX);
		data.writeVarInt(FLOAT_SERIALIZER);
		data.writeFloat(player.absorptionAmount());
	}
	// Player.DATA_SHOULDER_PARROT_LEFT (19) and RIGHT (20): OPTIONAL_UNSIGNED_INT, the parrot's variant + 1 (0: none)
	void writeShoulders(Buffer& data, const Player& player) {
		for (int side = 0; side < 2; side++) {
			const auto& parrot = player.survival().shoulders[side];
			data.writeUByte(static_cast<uint8_t>(19 + side));
			data.writeVarInt(19); // OPTIONAL_UNSIGNED_INT
			data.writeVarInt(parrot ? parrot->variant + 1 : 0);
		}
	}
	// Entity's shared flags: 1 on fire, 2 crouching, 8 sprinting, 16 swimming, 32 invisible, 64 glowing (the effects)
	uint8_t computeSharedFlags(const Player& player) {
		const SurvivalState& state = player.survival();
		return static_cast<uint8_t>((state.remainingFireTicks > 0 && !invulnerable(player) ? 1 : 0) | (state.pose == Pose::Crouching ? 2 : 0) |
									(const_cast<Player&>(player).isSprinting() ? 8 : 0) | (state.swimming ? 16 : 0) |
									(player.hasEffect(MobEffects::Invisibility) ? 32 : 0) | (player.hasEffect(MobEffects::Glowing) ? 64 : 0));
	}

	// LivingEntity.applyEffectsFromBlocks for the player: fire and lava burn it, water puts it out (its box moves on its
	// client: the blocks around its last known position)
	void applyFireEffectsFromBlocks(Level& level, Player& player) {
		SurvivalState& state = player.survival();
		AABB		   box	 = boxAt(player, state.pose).deflate(1.0E-5);
		float		   fire	 = 0.0F;
		bool		   lava = false, water = false;
		Fluids&		   fluids = level.fluids();
		for (int x = Mth::floor(box.minX); x <= Mth::floor(box.maxX); x++) {
			for (int y = Mth::floor(box.minY); y <= Mth::floor(box.maxY); y++) {
				for (int z = Mth::floor(box.minZ); z <= Mth::floor(box.maxZ); z++) {
					BlockPos   pos{x, y, z};
					int		   s	 = level.getBlockState(pos);
					int		   block = level.blocks().blockOf(s);
					if (block == level.fireBlock()) fire = std::max(fire, 1.0F);
					if (block == level.soulFireBlock()) fire = std::max(fire, 2.0F);
					FluidState fluid = fluids.stateOf(s);
					if (fluid.type == 0 || y + fluids.height(fluid, pos) < box.minY) continue;
					if (fluids.isLava(fluid.type)) lava = true;
					if (fluids.isWater(fluid.type)) water = true;
				}
			}
		}
		if (fire > 0.0F) {
			BaseFireBlock::fireIgnite(level, player);
			Combat::damage(level.server(), player, fire, {"minecraft:in_fire", nullptr});
		}
		if (lava && !player.combat().dead) {
			Survival::igniteForTicks(player, 300); // Entity.lavaIgnite: 15 seconds
			if (Combat::damage(level.server(), player, 4.0F, {"minecraft:lava", nullptr})) {
				level.playSoundAt(nullptr, player.getX(), player.getY(), player.getZ(), "minecraft:entity.generic.burn", Level::SoundSource::Players, 0.4F,
								  2.0F + player.random().nextFloat() * 0.4F);
			}
		}
		// In water or in the rain: put out (clearFire)
		BlockPos feet{Mth::floor(player.getX()), Mth::floor(player.getY()), Mth::floor(player.getZ())};
		bool	 rain = level.isRainingAt(feet) || level.isRainingAt({feet.x, Mth::floor(box.maxY), feet.z});
		if (water || rain) state.remainingFireTicks = std::min(0, state.remainingFireTicks);
		// Out of the fire and not burning anymore: it takes a second in fire again to catch it (getFireImmuneTicks)
		if (fire <= 0.0F && !lava && state.remainingFireTicks <= 0) state.remainingFireTicks = -20;
	}

	void writePose(Buffer& data, const Player& player) {
		data.writeUByte(POSE_DATA_INDEX);
		data.writeVarInt(POSE_SERIALIZER);
		data.writeVarInt(static_cast<int>(player.survival().pose));
	}
} // namespace

namespace Survival {

	Difficulty difficulty(Server& server) {
		const std::string name = server.getConfig().getDifficulty();
		if (name == "peaceful") return Difficulty::Peaceful;
		if (name == "easy") return Difficulty::Easy;
		if (name == "hard") return Difficulty::Hard;
		return Difficulty::Normal;
	}

	void causeFoodExhaustion(Player& player, float exhaustion) {
		if (!invulnerable(player)) player.foodData().addExhaustion(exhaustion);
	}

	void heal(Player& player, float amount) {
		CombatState& combat = player.combat();
		if (combat.health > 0.0F) combat.health = std::clamp(combat.health + amount, 0.0F, player.maxHealth());
	}

	void setPose(Player& player, Pose pose) {
		SurvivalState& state = player.survival();
		if (state.pose == pose) return;
		state.pose	   = pose;
		state.dirtyData |= DATA_POSE; // The viewers are told (SET_ENTITY_DATA)
	}

	bool isHurt(const Player& player) {
		float health = player.combat().health;
		return health > 0.0F && health < const_cast<Player&>(player).maxHealth();
	}

	double eyeHeight(const Player& player) { return poseEyeHeight(player.survival().pose); }

	void jumpFromGround(Level& level, Player& player) {
		Stats::custom(player, level.gameData(), "minecraft:jump");
		causeFoodExhaustion(player, player.isSprinting() ? FoodData::EXHAUSTION_SPRINT_JUMP : FoodData::EXHAUSTION_JUMP);
	}

	void checkMovementStatistics(Level& level, Player& player, double dx, double dy, double dz) {
		if (dx == 0.0 && dy == 0.0 && dz == 0.0) return; // didNotMove
		const SurvivalState& state = player.survival();
		// Distances in cm, Math.round of a float
		auto centimeters = [](double squared) { return static_cast<int>(std::lround(static_cast<float>(std::sqrt(squared)) * 100.0F)); };
		const GameData& data = level.gameData();
		if (state.swimming || state.eyeInWater) {
			int distance = centimeters(dx * dx + dy * dy + dz * dz);
			if (distance > 0) {
				Stats::custom(player, data, state.swimming ? "minecraft:swim_one_cm" : "minecraft:walk_under_water_one_cm", distance);
				causeFoodExhaustion(player, FoodData::EXHAUSTION_SWIM * distance * 0.01F);
			}
		} else if (state.inWater) {
			int distance = centimeters(dx * dx + dz * dz);
			if (distance > 0) {
				Stats::custom(player, data, "minecraft:walk_on_water_one_cm", distance);
				causeFoodExhaustion(player, FoodData::EXHAUSTION_SWIM * distance * 0.01F);
			}
		} else if (onClimbable(level, player)) {
			if (dy > 0.0) Stats::custom(player, data, "minecraft:climb_one_cm", static_cast<int>(std::lround(dy * 100.0)));
		} else if (player.isOnGround()) {
			int distance = centimeters(dx * dx + dz * dz);
			if (distance > 0) {
				Stats::custom(player, data, player.isSprinting() ? "minecraft:sprint_one_cm" : player.isShiftKeyDown() ? "minecraft:crouch_one_cm" : "minecraft:walk_one_cm",
							  distance);
			}
			// Walking and crouching cost nothing (EXHAUSTION_WALK, EXHAUSTION_CROUCH are 0)
			if (distance > 0 && player.isSprinting()) causeFoodExhaustion(player, FoodData::EXHAUSTION_SPRINT * distance * 0.01F);
		} else if (state.pose == Pose::FallFlying) {
			Stats::custom(player, data, "minecraft:aviate_one_cm", centimeters(dx * dx + dy * dy + dz * dz));
		} else if (state.flying) {
			int distance = centimeters(dx * dx + dy * dy + dz * dz);
			if (distance > 25) Stats::custom(player, data, "minecraft:fly_one_cm", distance);
		} else if (dy < 0.0) {
			Stats::custom(player, data, "minecraft:fall_one_cm", static_cast<int>(std::lround(-dy * 100.0)));
		}
	}

	// ServerPlayer.checkRidingStatistics: the distance ridden, by what it rides
	void checkRidingStatistics(Level& level, Player& player) {
		SurvivalState& state   = player.survival();
		Entity*		   vehicle = player.vehicleId() >= 0 ? level.entities().byId(player.vehicleId()) : nullptr;
		if (!vehicle) {
			state.ridingFrom.reset();
			return;
		}
		std::array<double, 3> now{player.getX(), player.getY(), player.getZ()};
		std::optional<std::array<double, 3>> from = state.ridingFrom;
		state.ridingFrom = now;
		if (!from) return;
		double dx = now[0] - (*from)[0], dy = now[1] - (*from)[1], dz = now[2] - (*from)[2];
		int	   distance = static_cast<int>(std::lround(static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz)) * 100.0F));
		if (distance <= 0) return;
		const char* stat = nullptr;
		if (dynamic_cast<Minecart*>(vehicle)) stat = "minecraft:minecart_one_cm";
		else if (dynamic_cast<Boat*>(vehicle)) stat = "minecraft:boat_one_cm";
		else if (dynamic_cast<Pig*>(vehicle)) stat = "minecraft:pig_one_cm";
		else if (dynamic_cast<AbstractHorse*>(vehicle)) stat = "minecraft:horse_one_cm";
		else if (dynamic_cast<Strider*>(vehicle)) stat = "minecraft:strider_one_cm";
		else if (dynamic_cast<HappyGhast*>(vehicle)) stat = "minecraft:happy_ghast_one_cm";
		if (stat) Stats::custom(player, level.gameData(), stat, distance);
	}

	void onMove(Level& level, Player& player, double dx, double dy, double dz, bool packetOnGround) {
		if (player.isOnGround() && !packetOnGround && dy > 0.0) jumpFromGround(level, player);
		player.setOnGround(packetOnGround);
		checkMovementStatistics(level, player, dx, dy, dz);
	}

	void tickFood(Level& level, Player& player) {
		FoodData&  food		  = player.foodData();
		Difficulty difficulty = Survival::difficulty(level.server());
		if (food.getExhaustionLevel() > FoodData::EXHAUSTION_DROP) {
			food.setExhaustion(food.getExhaustionLevel() - FoodData::EXHAUSTION_DROP);
			if (food.getSaturationLevel() > 0.0F) {
				food.setSaturation(std::max(food.getSaturationLevel() - 1.0F, 0.0F));
			} else if (difficulty != Difficulty::Peaceful) {
				food.setFoodLevel(std::max(food.getFoodLevel() - 1, 0));
			}
		}
		// The naturalRegeneration game rule isn't there yet: always on
		if (food.getSaturationLevel() > 0.0F && isHurt(player) && food.getFoodLevel() >= FoodData::MAX_FOOD) {
			food.setTickTimer(food.getTickTimer() + 1);
			if (food.getTickTimer() >= 10) {
				float saturation = std::min(food.getSaturationLevel(), 6.0F);
				heal(player, saturation / 6.0F);
				food.addExhaustion(saturation);
				food.setTickTimer(0);
			}
		} else if (food.getFoodLevel() >= FoodData::HEAL_LEVEL && isHurt(player)) {
			food.setTickTimer(food.getTickTimer() + 1);
			if (food.getTickTimer() >= 80) {
				heal(player, 1.0F);
				food.addExhaustion(FoodData::EXHAUSTION_HEAL);
				food.setTickTimer(0);
			}
		} else if (food.getFoodLevel() <= 0) {
			food.setTickTimer(food.getTickTimer() + 1);
			if (food.getTickTimer() >= 80) {
				float health = player.combat().health;
				if (health > 10.0F || difficulty == Difficulty::Hard || (health > 1.0F && difficulty == Difficulty::Normal)) {
					Combat::damage(level.server(), player, 1.0F, {"minecraft:starve", nullptr});
				}
				food.setTickTimer(0);
			}
		} else {
			food.setTickTimer(0);
		}
	}

	void tick(Level& level, Player& player) {
		SurvivalState& state = player.survival();
		state.tickCount++;
		{
			// ServerPlayer.tick's stats
			const GameData& data = level.gameData();
			Stats::custom(player, data, "minecraft:play_time");
			Stats::custom(player, data, "minecraft:total_world_time");
			if (!player.combat().dead) Stats::custom(player, data, "minecraft:time_since_death");
			if (!state.sleeping) Stats::custom(player, data, "minecraft:time_since_rest");
			if (player.isShiftKeyDown()) Stats::custom(player, data, "minecraft:sneak_time");
		}
		checkRidingStatistics(level, player);
		if (!player.combat().dead) state.timeSinceRest++;
		if (!player.combat().dead) {
			// A sleeping player just waits: no baseTick (but its effects), no used item, no regeneration, no pose update
			if (state.sleeping) player.effects().tick(player);
			if (!state.sleeping) {
				// Player.tick: LivingEntity.baseTick, LivingEntity.tick's updatingUsingItem, aiStep's tickRegeneration, the pose
				baseTick(level, player);
				// Player.aiStep: the shoulder parrots fly off when falling, in water, flying or sleeping
				if (player.combat().fallDistance > 0.5 || state.inWater || state.flying || state.sleeping) removeParrotsFromShoulders(level, player);
				// LivingEntity.baseTick: beyond the world border (and its safe zone), damage per block outside
				const WorldBorder& border  = level.world().border();
				double			   outside = border.distanceToBorder(player.getX(), player.getZ(), level.getGameTime()) + border.safeZone;
				if (outside < 0.0 && border.damagePerBlock > 0.0 && !player.combat().dead) {
					Combat::damage(level.server(), player, static_cast<float>(std::max(1, Mth::floor(-outside * border.damagePerBlock))),
								   {"minecraft:outside_border", nullptr, nullptr, std::nullopt});
				}
				if (!player.combat().dead) applyFireEffectsFromBlocks(level, player);
				if (!player.combat().dead) ItemUse::updatingUsingItem(level, player);
				if (!player.combat().dead) tickRegeneration(level, player);
				updatePose(level, player);
			}
			// ServerPlayer.doTick
			if (!player.combat().dead) tickFood(level, player);
		}
		uint8_t flags = computeSharedFlags(player);
		if (flags != state.sharedFlags) {
			state.sharedFlags = flags;
			state.dirtyData |= DATA_SHARED_FLAGS;
		}
		const FoodData& food = player.foodData();
		if (player.combat().health != state.lastSentHealth || state.lastSentFood != food.getFoodLevel() ||
			(food.getSaturationLevel() == 0.0F) != state.lastFoodSaturationZero) {
			sendHealth(level.server(), player);
		}
	}

	void sendHealth(Server& server, Player& player) {
		SurvivalState&	state = player.survival();
		const FoodData& food  = player.foodData();
		Buffer			buf;
		buf.writeFloat(player.combat().health);
		buf.writeVarInt(food.getFoodLevel());
		buf.writeFloat(food.getSaturationLevel());
		Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::SET_HEALTH, buf, server);
		state.lastSentHealth		 = player.combat().health;
		state.lastSentFood			 = food.getFoodLevel();
		state.lastFoodSaturationZero = food.getSaturationLevel() == 0.0F;
	}

	void sendDirtyData(Server& server, Player& player) {
		SurvivalState& state = player.survival();
		sendDirtyAttributes(server, player);
		if (!state.dirtyData) return;
		Buffer data;
		data.writeVarInt(player.getPlayerID());
		if (state.dirtyData & DATA_AIR_SUPPLY) writeAir(data, player);
		if (state.dirtyData & DATA_LIVING_FLAGS) writeLivingFlags(data, player);
		if (state.dirtyData & DATA_POSE) writePose(data, player);
		if (state.dirtyData & DATA_SHARED_FLAGS) writeSharedFlags(data, player);
		if (state.dirtyData & DATA_EFFECTS) writeEffects(data, player);
		if (state.dirtyData & DATA_ABSORPTION) writeAbsorption(data, player);
		if (state.dirtyData & DATA_SHOULDERS) writeShoulders(data, player);
		data.writeUByte(0xFF); // End of the entity data
		state.dirtyData = 0;
		// ServerEntity.sendDirtyEntityData: to the viewers and the player itself
		server.getPlayerTracker().broadcast(&player, PacketId::Play::Clientbound::SET_ENTITY_DATA, data, true);
	}

	void sendDirtyAttributes(Server& server, Player& player) {
		// ServerEntity.sendDirtyEntityData: the syncable attributes that changed (the effects' speed...), to the viewers
		// and the player itself
		AttributeMap& attributes = player.attributes();
		if (!attributes.hasDirtySyncable()) return;
		Buffer buf;
		buf.writeVarInt(player.getPlayerID());
		attributes.writeSyncable(buf, true);
		attributes.clearDirty();
		server.getPlayerTracker().broadcast(&player, PacketId::Play::Clientbound::UPDATE_ATTRIBUTES, buf, true);
	}

	bool writeNonDefaultData(Buffer& data, const Player& player) {
		bool air = player.getAirSupply() != MAX_AIR_SUPPLY, flags = player.survival().livingFlags != 0,
			 pose = player.survival().pose != Pose::Standing, shared = player.survival().sharedFlags != 0;
		bool particles = false;
		for (const MobEffects::Instance& i : player.effects().all()) particles |= i.visible;
		bool effects = particles || player.survival().effectAmbience, absorption = player.absorptionAmount() != 0.0F;
		bool shoulders = player.survival().shoulders[0] || player.survival().shoulders[1];
		if (!air && !flags && !pose && !shared && !effects && !absorption && !shoulders) return false;
		data.writeVarInt(player.getPlayerID());
		if (air) writeAir(data, player);
		if (flags) writeLivingFlags(data, player);
		if (pose) writePose(data, player);
		if (shared) writeSharedFlags(data, player);
		if (effects) writeEffects(data, player);
		if (absorption) writeAbsorption(data, player);
		if (shoulders) writeShoulders(data, player);
		data.writeUByte(0xFF);
		return true;
	}

	void igniteForTicks(Player& player, int ticks) {
		if (player.survival().remainingFireTicks < ticks) player.survival().remainingFireTicks = ticks;
	}

	bool isOnFire(const Player& player) { return player.survival().remainingFireTicks > 0; }

	void reset(Player& player) {
		SurvivalState& state = player.survival();
		state.remainingFireTicks = -20;
		player.foodData()	 = FoodData();
		player.setAirSupply(MAX_AIR_SUPPLY);
		ItemUse::stopUsingItem(player);
		state.sleeping	 = false;
		state.sleepTimer = 0;
		state.pose		   = Pose::Standing;
		state.inWater	   = false;
		state.eyeInWater   = false;
		state.swimming	   = false;
		state.lastSentHealth = -1.0F;
		state.lastSentFood	 = -1;
		state.effectAmbience = false;
		state.timeSinceRest	 = 0;
	}

} // namespace Survival

float Survival::destroySpeed(Level& level, const Player& player, int state) {
	const GameData& data  = level.gameData();
	const ItemStack& held = player.getStackInHand(0);
	// ItemStack.getDestroySpeed: the tool component's first rule with a speed for that block, else its default
	float speed = 1.0F;
	if (const GameData::ItemProperties* item = held.isEmpty() ? nullptr : data.getItemProperties(held.item)) {
		speed	  = item->defaultMiningSpeed;
		int block = data.getBlockOfState(state);
		for (const auto& rule : item->toolRules) {
			if (rule.speed && rule.blocks[block]) {
				speed = *rule.speed;
				break;
			}
		}
	}
	// The mining_efficiency attribute: efficiency gives level² + 1
	if (speed > 1.0F) {
		int efficiency = held.isEmpty() ? 0 : Enchantments::level(data, held, "minecraft:efficiency");
		if (efficiency > 0) speed += static_cast<float>(efficiency * efficiency + 1);
	}
	// MobEffectUtil.getDigSpeedAmplification: the best of haste and conduit power
	int dig = std::max(player.effects().amplifier(MobEffects::Effect::Haste), player.effects().amplifier(MobEffects::Effect::ConduitPower));
	if (dig >= 0) speed *= 1.0F + static_cast<float>(dig + 1) * 0.2F;
	int fatigue = player.effects().amplifier(MobEffects::Effect::MiningFatigue);
	if (fatigue >= 0) speed *= fatigue == 0 ? 0.3F : fatigue == 1 ? 0.09F : fatigue == 2 ? 0.0027F : 8.1E-4F;
	// submerged_mining_speed: 0.2, 1 with aqua affinity on the helmet
	if (player.survival().eyeInWater) {
		const ItemStack& helmet = player.inventory().get(5);
		if (helmet.isEmpty() || Enchantments::level(data, helmet, "minecraft:aqua_affinity") <= 0) speed *= 0.2F;
	}
	if (!player.isOnGround() && !player.survival().flying) speed /= 5.0F;
	return speed;
}

float Survival::destroyProgress(Level& level, const Player& player, int state) {
	const GameData& data	 = level.gameData();
	float			hardness = data.getDestroyTime(state);
	if (hardness < 0.0F) return 0.0F;
	if (hardness == 0.0F) return 1.0F;
	bool correct = !data.getStateProperties(state).requiresCorrectTool || data.isCorrectToolForDrops(player.getItemInHand(0), state);
	return destroySpeed(level, player, state) / hardness / (correct ? 30.0F : 100.0F);
}

void Survival::tickDestroy(Level& level, Player& player) {
	if (!player.isDigging()) {
		if (player.digLastStage() >= 0) {
			level.destroyBlockProgress(player.id(), player.digPos(), -1);
			player.setDigLastStage(-1);
		}
		return;
	}
	BlockPos pos   = player.digPos();
	int		 state = level.getBlockState(pos);
	if (level.blocks().isAir(state)) {
		player.stopDigging();
		return; // Cleared next tick
	}
	float progress = destroyProgress(level, player, state) * static_cast<float>(level.getGameTime() - player.digStartTick() + 1);
	int	  stage	   = static_cast<int>(progress * 10.0F);
	if (stage != player.digLastStage()) {
		level.destroyBlockProgress(player.id(), pos, stage);
		player.setDigLastStage(stage);
	}
}

bool Survival::setParrotOnShoulder(Level& level, Player& player, Parrot& parrot) {
	SurvivalState& state = player.survival();
	if (level.getGameTime() < state.shoulderCooldownUntil) return false;
	int side = !state.shoulders[0] ? 0 : !state.shoulders[1] ? 1 : -1;
	if (side < 0) return false;
	SurvivalState::ShoulderParrot held;
	held.typeId	 = parrot.typeId();
	held.variant = parrot.variant();
	Buffer data;
	parrot.save(data);
	held.data			 = data.getData();
	state.shoulders[side] = std::move(held);
	state.shoulderCooldownUntil = level.getGameTime() + 20;
	state.dirtyData |= DATA_SHOULDERS;
	parrot.discard();
	return true;
}

void Survival::removeParrotsFromShoulders(Level& level, Player& player) {
	SurvivalState& state = player.survival();
	if (!state.shoulders[0] && !state.shoulders[1]) return;
	for (int side = 0; side < 2; side++) {
		if (!state.shoulders[side]) continue;
		// respawnEntityOnShoulder: back in the level where the player is, a little above
		std::unique_ptr<Mob> mob = level.mobs().create(level, state.shoulders[side]->typeId);
		if (mob) {
			Buffer in(state.shoulders[side]->data);
			try {
				mob->load(in);
			} catch (const std::exception&) {
			}
			mob->snapTo({player.getX() + (side == 0 ? 0.4 : -0.4), player.getY() + 0.7, player.getZ()}, player.getYaw(), 0.0F);
			level.addFreshEntity(std::move(mob));
		}
		state.shoulders[side].reset();
	}
	state.shoulderCooldownUntil = level.getGameTime() + 20;
	state.dirtyData |= DATA_SHOULDERS;
}
