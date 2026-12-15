#ifndef ADVANCEMENT_PREDICATES_HPP
#define ADVANCEMENT_PREDICATES_HPP

#include "lib/json.hpp"
#include "world/BlockPos.hpp"
#include "world/entity/Geometry.hpp"

#include <optional>

class Actor;
class Level;
class Player;
struct ItemStack;

// The predicates of advancement criteria, read from their JSON as they are checked. What isn't ported (structures,
// entity components, damage sources...) makes a predicate fail, so such criteria are never met by accident
namespace Predicates {
	// LootContext: what loot conditions look at. thisEntity: the entity of "entity": "this"; origin: where it
	// happened; state: the block (-1 if none); tool: the item used (null if none)
	struct Context {
		Level&			 level;
		Actor*			 thisEntity = nullptr;
		Vec3			 origin{};
		int				 state = -1;
		const ItemStack* tool  = nullptr;
	};

	// ContextAwarePredicate: a list of loot conditions, all to pass (an absent or empty list passes). Also takes a
	// bare EntityPredicate (the legacy form) for thisEntity
	bool conditions(const nlohmann::json& value, const Context& context);
	// A ContextAwarePredicate about an entity: its "this" is the entity, at its position. Absent: passes
	bool entity(const nlohmann::json& value, Level& level, Actor* entity);
	// EntityPredicate on an entity; relativeTo: the player, for "distance"
	bool entityPredicate(const nlohmann::json& predicate, Level& level, Actor* entity, const Vec3& relativeTo);
	// LocationPredicate at a position
	bool location(const nlohmann::json& predicate, Level& level, const Vec3& position);
	// BlockPredicate on the block at pos
	bool block(const nlohmann::json& predicate, Level& level, const BlockPos& pos);
	// StatePropertiesPredicate on a block state
	bool stateProperties(const nlohmann::json& properties, Level& level, int state);
	// ItemPredicate (absent: passes)
	bool item(const nlohmann::json& predicate, Level& level, const ItemStack& stack);
	// MinMaxBounds
	bool bounds(const nlohmann::json& value, double number);
} // namespace Predicates

#endif
