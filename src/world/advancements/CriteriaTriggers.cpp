#include "world/advancements/CriteriaTriggers.hpp"

#include "data/GameData.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/advancements/Advancements.hpp"
#include "world/advancements/Predicates.hpp"
#include "world/entity/Actor.hpp"

namespace {
	// A criterion's ContextAwarePredicate about an entity (absent: passes)
	bool entityMatches(Player& player, const nlohmann::json& conditions, const char* key, Actor* entity) {
		if (!conditions.contains(key)) return true;
		return player.level() && Predicates::entity(conditions[key], *player.level(), entity);
	}

	bool itemMatches(Player& player, const nlohmann::json& conditions, const char* key, const ItemStack& stack) {
		if (!conditions.contains(key)) return true;
		return player.level() && Predicates::item(conditions[key], *player.level(), stack);
	}

	// DamageSourcePredicate: the damage type's tags, its direct and responsible entities
	bool damageSourceMatches(Player& player, const nlohmann::json& predicate, const Combat::DamageSource& source) {
		if (predicate.is_null() || !player.level()) return true;
		Level&			level = *player.level();
		const GameData& data  = level.gameData();
		int				type  = data.getSyncedId("minecraft:damage_type", source.type);
		for (const auto& [key, value] : predicate.items()) {
			if (key == "tags") {
				for (const auto& tag : value) {
					std::string id = tag.value("id", std::string());
					if (!id.empty() && id[0] == '#') id = id.substr(1);
					if (data.isInTag("minecraft:damage_type", id, type) != tag.value("expected", true)) return false;
				}
			} else if (key == "is_direct") {
				if (source.isDirect() != value.get<bool>()) return false;
			} else if (key == "direct_entity") {
				if (!Predicates::entityPredicate(value, level, source.directEntity(), player.position())) return false;
			} else if (key == "source_entity") {
				if (!Predicates::entityPredicate(value, level, source.causing, player.position())) return false;
			} else {
				return false;
			}
		}
		return true;
	}

	// The block events (placed_block, item_used_on_block): a "location" condition list on the block, with the item as
	// the tool
	bool blockMatches(Player& player, const nlohmann::json& conditions, const BlockPos& pos, const ItemStack& stack) {
		if (!conditions.contains("location")) return true;
		if (!player.level()) return false;
		Level&					level = *player.level();
		Predicates::Context context{level, &player, {pos.x + 0.5, pos.y + 0.5, pos.z + 0.5}, level.getBlockState(pos), &stack};
		return Predicates::conditions(conditions["location"], context);
	}

	void simple(Player& player, const char* trigger) {
		Advancements::trigger(player, trigger, [](const nlohmann::json&) { return true; });
	}
} // namespace

namespace CriteriaTriggers {
	void location(Player& player) { simple(player, "minecraft:location"); }
	void sleptInBed(Player& player) { simple(player, "minecraft:slept_in_bed"); }
	void heroOfTheVillage(Player& player) { simple(player, "minecraft:hero_of_the_village"); }
	void startedRiding(Player& player) { simple(player, "minecraft:started_riding"); }

	void tameAnimal(Player& player, Actor& animal) {
		Advancements::trigger(player, "minecraft:tame_animal", [&](const nlohmann::json& c) { return entityMatches(player, c, "entity", &animal); });
	}

	// BredAnimalsTrigger: the child, and the parents in either order
	void bredAnimals(Player& player, Actor& parent, Actor& partner, Actor* child) {
		Advancements::trigger(player, "minecraft:bred_animals", [&](const nlohmann::json& c) {
			if (c.contains("child") && !(child && entityMatches(player, c, "child", child))) return false;
			return (entityMatches(player, c, "parent", &parent) && entityMatches(player, c, "partner", &partner)) ||
				   (entityMatches(player, c, "parent", &partner) && entityMatches(player, c, "partner", &parent));
		});
	}

	void playerKilledEntity(Player& player, Actor& victim, const Combat::DamageSource& source) {
		Advancements::trigger(player, "minecraft:player_killed_entity", [&](const nlohmann::json& c) {
			return entityMatches(player, c, "entity", &victim) && damageSourceMatches(player, c.value("killing_blow", nlohmann::json()), source);
		});
	}

	void entityKilledPlayer(Player& player, Actor* killer, const Combat::DamageSource& source) {
		Advancements::trigger(player, "minecraft:entity_killed_player", [&](const nlohmann::json& c) {
			if (c.contains("entity") && !killer) return false;
			return entityMatches(player, c, "entity", killer) && damageSourceMatches(player, c.value("killing_blow", nlohmann::json()), source);
		});
	}

	void changedDimension(Player& player, const std::string& from, const std::string& to) {
		Advancements::trigger(player, "minecraft:changed_dimension", [&](const nlohmann::json& c) {
			return (!c.contains("from") || c["from"] == from) && (!c.contains("to") || c["to"] == to);
		});
	}

	void consumeItem(Player& player, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:consume_item", [&](const nlohmann::json& c) { return itemMatches(player, c, "item", stack); });
	}

	void placedBlock(Player& player, const BlockPos& pos, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:placed_block", [&](const nlohmann::json& c) { return blockMatches(player, c, pos, stack); });
	}

	void itemUsedOnBlock(Player& player, const BlockPos& pos, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:item_used_on_block", [&](const nlohmann::json& c) { return blockMatches(player, c, pos, stack); });
	}

	// RecipeCraftedTrigger: the recipe, and each ingredient predicate matching one ingredient of its own
	void recipeCrafted(Player& player, const std::string& recipe, const std::vector<ItemStack>& ingredients) {
		Advancements::trigger(player, "minecraft:recipe_crafted", [&](const nlohmann::json& c) {
			if (c.value("recipe_id", std::string()) != recipe) return false;
			if (!c.contains("ingredients") || !player.level()) return true;
			std::vector<ItemStack> left = ingredients;
			for (const auto& predicate : c["ingredients"]) {
				bool found = false;
				for (auto it = left.begin(); it != left.end(); ++it) {
					if (Predicates::item(predicate, *player.level(), *it)) {
						left.erase(it);
						found = true;
						break;
					}
				}
				if (!found) return false;
			}
			return true;
		});
	}

	void summonedEntity(Player& player, Actor& entity) {
		Advancements::trigger(player, "minecraft:summoned_entity", [&](const nlohmann::json& c) { return entityMatches(player, c, "entity", &entity); });
	}

	void summonedNear(Level& level, Actor& entity, double inflate) {
		AABB box = entity.boundingBox();
		AABB area{box.minX - inflate, box.minY - inflate, box.minZ - inflate, box.maxX + inflate, box.maxY + inflate, box.maxZ + inflate};
		for (Actor* actor : level.actorsIn(area)) {
			if (Player* player = actor->asPlayer()) summonedEntity(*player, entity);
		}
	}

	void filledBucket(Player& player, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:filled_bucket", [&](const nlohmann::json& c) { return itemMatches(player, c, "item", stack); });
	}

	void enchantedItem(Player& player, const ItemStack& stack, int levels) {
		Advancements::trigger(player, "minecraft:enchanted_item", [&](const nlohmann::json& c) {
			return itemMatches(player, c, "item", stack) && (!c.contains("levels") || Predicates::bounds(c["levels"], levels));
		});
	}

	void villagerTrade(Player& player, Actor& villager, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:villager_trade", [&](const nlohmann::json& c) {
			return entityMatches(player, c, "villager", &villager) && itemMatches(player, c, "item", stack);
		});
	}

	void constructBeacon(Player& player, int level) {
		Advancements::trigger(player, "minecraft:construct_beacon", [&](const nlohmann::json& c) { return !c.contains("level") || Predicates::bounds(c["level"], level); });
	}

	void usedTotem(Player& player, const ItemStack& stack) {
		Advancements::trigger(player, "minecraft:used_totem", [&](const nlohmann::json& c) { return itemMatches(player, c, "item", stack); });
	}

	void playerInteractedWithEntity(Player& player, const ItemStack& stack, Actor& entity) {
		Advancements::trigger(player, "minecraft:player_interacted_with_entity", [&](const nlohmann::json& c) {
			return itemMatches(player, c, "item", stack) && entityMatches(player, c, "entity", &entity);
		});
	}

	void curedZombieVillager(Player& player, Actor& zombie, Actor& villager) {
		Advancements::trigger(player, "minecraft:cured_zombie_villager", [&](const nlohmann::json& c) {
			return entityMatches(player, c, "zombie", &zombie) && entityMatches(player, c, "villager", &villager);
		});
	}

	void brewedPotion(Player& player, const std::string& potion) {
		Advancements::trigger(player, "minecraft:brewed_potion", [&](const nlohmann::json& c) { return !c.contains("potion") || c["potion"] == potion; });
	}

	// LightningStrikeTrigger: the bolt, and one of the entities around it
	void lightningStrike(Player& player, Actor& lightning, const std::vector<Actor*>& bystanders) {
		Advancements::trigger(player, "minecraft:lightning_strike", [&](const nlohmann::json& c) {
			if (!entityMatches(player, c, "lightning", &lightning)) return false;
			if (!c.contains("bystander")) return true;
			for (Actor* bystander : bystanders) {
				if (entityMatches(player, c, "bystander", bystander)) return true;
			}
			return false;
		});
	}
} // namespace CriteriaTriggers
