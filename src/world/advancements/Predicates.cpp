#include "world/advancements/Predicates.hpp"

#include "data/GameData.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/advancements/Advancements.hpp"
#include "world/entity/Actor.hpp"
#include "world/entity/Entity.hpp"
#include "world/entity/LivingEntity.hpp"

#include <algorithm>
#include <cmath>

namespace {
	// A HolderSet of a synced registry (biomes...), as synced ids
	std::vector<int> syncedSet(const GameData& gameData, const std::string& registry, const nlohmann::json& value) {
		std::vector<int> ids;
		auto			 add = [&](const std::string& entry) {
			if (!entry.empty() && entry[0] == '#') {
				for (const GameData::RegistryTags& tags : gameData.getTags()) {
					if (tags.registry != registry) continue;
					for (const auto& [name, entries] : tags.tags) {
						if (name == entry.substr(1)) ids.insert(ids.end(), entries.begin(), entries.end());
					}
				}
			} else {
				int id = gameData.getSyncedId(registry, entry);
				if (id >= 0) ids.push_back(id);
			}
		};
		if (value.is_string()) add(value.get<std::string>());
		if (value.is_array()) {
			for (const auto& entry : value) {
				if (entry.is_string()) add(entry.get<std::string>());
			}
		}
		return ids;
	}

	bool contains(const std::vector<int>& ids, int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

	BlockPos blockAt(const Vec3& position) {
		return {static_cast<int>(std::floor(position.x)), static_cast<int>(std::floor(position.y)), static_cast<int>(std::floor(position.z))};
	}

	// What an entity wears or holds in an EntityEquipmentPredicate slot
	const ItemStack* equipment(Actor* actor, const std::string& slot) {
		if (Player* player = actor->asPlayer()) {
			int index = slot == "head" ? 5 : slot == "chest" ? 6 : slot == "legs" ? 7 : slot == "feet" ? 8 : slot == "offhand" ? PlayerInventory::OFFHAND
																											 : slot == "mainhand" ? player->handSlot(0)
																																  : -1;
			return index >= 0 ? &player->inventory().get(index) : nullptr;
		}
		if (LivingEntity* living = actor->asLiving()) {
			static const std::pair<const char*, EquipmentSlot> SLOTS[] = {{"mainhand", EquipmentSlot::MainHand}, {"offhand", EquipmentSlot::OffHand},
																		   {"feet", EquipmentSlot::Feet},		  {"legs", EquipmentSlot::Legs},
																		   {"chest", EquipmentSlot::Chest},		  {"head", EquipmentSlot::Head},
																		   {"body", EquipmentSlot::Body},		  {"saddle", EquipmentSlot::Saddle}};
			for (const auto& [name, equipmentSlot] : SLOTS) {
				if (slot == name) return &living->getItemBySlot(equipmentSlot);
			}
		}
		return nullptr;
	}

	// EntityFlagsPredicate; a flag the entity can't tell fails
	bool flags(const nlohmann::json& value, Actor* actor) {
		for (const auto& [flag, expected] : value.items()) {
			std::optional<bool> actual;
			Player*				player = actor->asPlayer();
			Entity*				entity = actor->asEntity();
			if (flag == "is_on_ground") actual = player ? player->isOnGround() : entity ? std::optional<bool>(entity->onGround()) : std::nullopt;
			if (flag == "is_sneaking" && player) actual = player->isShiftKeyDown();
			if (flag == "is_sprinting") actual = player ? player->isSprinting() : actor->asLiving() ? std::optional<bool>(actor->asLiving()->isSprinting()) : std::nullopt;
			if (flag == "is_swimming" && player) actual = player->survival().swimming;
			if (flag == "is_flying" && player) actual = player->survival().flying || player->survival().pose == Pose::FallFlying;
			if (flag == "is_fall_flying" && player) actual = player->survival().pose == Pose::FallFlying;
			if (flag == "is_baby") actual = actor->asLiving() ? actor->asLiving()->isBaby() : false;
			if (flag == "is_on_fire" && entity) actual = entity->isOnFire();
			if (!actual || *actual != expected.get<bool>()) return false;
		}
		return true;
	}

	// DistancePredicate: x, y, z (absolute differences), horizontal and absolute distances
	bool distance(const nlohmann::json& value, const Vec3& from, const Vec3& to) {
		double dx = from.x - to.x, dy = from.y - to.y, dz = from.z - to.z;
		if (value.contains("x") && !Predicates::bounds(value["x"], std::abs(dx))) return false;
		if (value.contains("y") && !Predicates::bounds(value["y"], std::abs(dy))) return false;
		if (value.contains("z") && !Predicates::bounds(value["z"], std::abs(dz))) return false;
		if (value.contains("horizontal") && !Predicates::bounds(value["horizontal"], std::sqrt(dx * dx + dz * dz))) return false;
		if (value.contains("absolute") && !Predicates::bounds(value["absolute"], std::sqrt(dx * dx + dy * dy + dz * dz))) return false;
		return true;
	}
} // namespace

namespace Predicates {

	bool bounds(const nlohmann::json& value, double number) { return IntBounds::parse(value).matches(number); }

	bool item(const nlohmann::json& predicate, Level& level, const ItemStack& stack) {
		if (predicate.is_null()) return true;
		return ItemPredicate::parse(level.gameData(), predicate).matches(level.gameData(), stack);
	}

	bool stateProperties(const nlohmann::json& properties, Level& level, int state) {
		const BlockRegistry& blocks = level.blocks();
		for (const auto& [name, expected] : properties.items()) {
			int property = blocks.property(name);
			if (property < 0 || !blocks.has(state, property)) return false;
			const std::string& value = blocks.valueName(blocks.get(state, property));
			if (expected.is_string()) {
				if (value != expected.get<std::string>()) return false;
			} else if (expected.is_boolean()) {
				if (value != (expected.get<bool>() ? "true" : "false")) return false;
			} else if (expected.is_number()) {
				if (value != std::to_string(expected.get<int>())) return false;
			} else if (expected.is_object()) {
				// A range: numbers compared, other values as text
				int number = blocks.valueAsInt(blocks.get(state, property));
				if (number < 0) return false;
				if (expected.contains("min") && number < std::stoi(expected["min"].is_string() ? expected["min"].get<std::string>() : std::to_string(expected["min"].get<int>()))) return false;
				if (expected.contains("max") && number > std::stoi(expected["max"].is_string() ? expected["max"].get<std::string>() : std::to_string(expected["max"].get<int>()))) return false;
			}
		}
		return true;
	}

	bool block(const nlohmann::json& predicate, Level& level, const BlockPos& pos) {
		if (!level.hasChunkAt(pos)) return false;
		int state = level.getBlockState(pos);
		for (const auto& [key, value] : predicate.items()) {
			if (key == "blocks") {
				if (!contains(holderSet(level.gameData(), "minecraft:block", value), level.blocks().blockOf(state))) return false;
			} else if (key == "state") {
				if (!stateProperties(value, level, state)) return false;
			} else {
				return false; // nbt, components
			}
		}
		return true;
	}

	bool location(const nlohmann::json& predicate, Level& level, const Vec3& position) {
		BlockPos pos = blockAt(position);
		for (const auto& [key, value] : predicate.items()) {
			if (key == "position") {
				if (value.contains("x") && !bounds(value["x"], position.x)) return false;
				if (value.contains("y") && !bounds(value["y"], position.y)) return false;
				if (value.contains("z") && !bounds(value["z"], position.z)) return false;
			} else if (key == "dimension") {
				if (level.dimensionName() != value.get<std::string>()) return false;
			} else if (key == "biomes") {
				if (!level.hasChunkAt(pos) || !contains(syncedSet(level.gameData(), "minecraft:worldgen/biome", value), level.getBiomeId(pos))) return false;
			} else if (key == "block") {
				if (!block(value, level, pos)) return false;
			} else if (key == "fluid") {
				// FluidPredicate: by the fluid of the block's state
				int fluid = level.gameData().getStateProperties(level.getBlockState(pos)).fluid;
				if (value.contains("fluids") && !contains(holderSet(level.gameData(), "minecraft:fluid", value["fluids"]), fluid)) return false;
			} else if (key == "light") {
				if (!value.contains("light") || !bounds(value["light"], level.getMaxLocalRawBrightness(pos))) return false;
			} else if (key == "can_see_sky") {
				if (level.canSeeSky(pos) != value.get<bool>()) return false;
			} else {
				return false; // structures, smokey
			}
		}
		return true;
	}

	bool entityPredicate(const nlohmann::json& predicate, Level& level, Actor* entity, const Vec3& relativeTo) {
		if (!entity) return false;
		const GameData& data = level.gameData();
		for (const auto& [key, value] : predicate.items()) {
			if (key == "type") {
				if (!contains(holderSet(data, "minecraft:entity_type", value), entity->typeId())) return false;
			} else if (key == "location") {
				if (!location(value, level, entity->position())) return false;
			} else if (key == "stepping_on") {
				// Entity.getOnPos: the block under its feet
				const Vec3& at = entity->position();
				if (!location(value, level, {at.x, at.y - 0.2, at.z})) return false;
			} else if (key == "distance") {
				if (!distance(value, relativeTo, entity->position())) return false;
			} else if (key == "flags") {
				if (!flags(value, entity)) return false;
			} else if (key == "equipment") {
				for (const auto& [slot, itemPredicate] : value.items()) {
					const ItemStack* worn = equipment(entity, slot);
					if (!worn || !item(itemPredicate, level, *worn)) return false;
				}
			} else if (key == "vehicle") {
				int	   vehicleId = entity->asPlayer() ? entity->asPlayer()->vehicleId() : entity->asEntity() ? entity->asEntity()->vehicleId() : -1;
				Actor* vehicle	 = vehicleId >= 0 ? level.actorById(vehicleId) : nullptr;
				if (!entityPredicate(value, level, vehicle, relativeTo)) return false;
			} else {
				return false; // components, type_specific, effects, nbt, team, targeted_entity, passenger, movement...
			}
		}
		return true;
	}

	bool conditions(const nlohmann::json& value, const Context& context) {
		if (value.is_null()) return true;
		if (value.is_object()) return entityPredicate(value, context.level, context.thisEntity, context.origin); // Legacy: an entity predicate
		if (!value.is_array()) return false;
		for (const auto& condition : value) {
			std::string type = condition.value("condition", std::string());
			bool		passed;
			if (type == "minecraft:entity_properties") {
				if (condition.value("entity", std::string("this")) != "this") return false;
				passed = entityPredicate(condition.value("predicate", nlohmann::json::object()), context.level, context.thisEntity, context.origin);
			} else if (type == "minecraft:location_check") {
				Vec3 at{context.origin.x + condition.value("offsetX", 0), context.origin.y + condition.value("offsetY", 0), context.origin.z + condition.value("offsetZ", 0)};
				passed = location(condition.value("predicate", nlohmann::json::object()), context.level, at);
			} else if (type == "minecraft:block_state_property") {
				passed = context.state >= 0 && contains(holderSet(context.level.gameData(), "minecraft:block", condition.value("block", nlohmann::json())),
														context.level.blocks().blockOf(context.state));
				if (passed && condition.contains("properties")) passed = stateProperties(condition["properties"], context.level, context.state);
			} else if (type == "minecraft:match_tool") {
				passed = context.tool && item(condition.value("predicate", nlohmann::json::object()), context.level, *context.tool);
			} else if (type == "minecraft:inverted") {
				passed = !conditions(nlohmann::json::array({condition.value("term", nlohmann::json())}), context);
			} else if (type == "minecraft:any_of") {
				passed = false;
				for (const auto& term : condition.value("terms", nlohmann::json::array())) passed |= conditions(nlohmann::json::array({term}), context);
			} else if (type == "minecraft:all_of") {
				passed = conditions(condition.value("terms", nlohmann::json::array()), context);
			} else {
				return false;
			}
			if (!passed) return false;
		}
		return true;
	}

	bool entity(const nlohmann::json& value, Level& level, Actor* actor) {
		if (value.is_null()) return true;
		if (!actor) return false;
		return conditions(value, {level, actor, actor->position(), -1, nullptr});
	}

} // namespace Predicates
