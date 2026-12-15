#ifndef ADVANCEMENTS_HPP
#define ADVANCEMENTS_HPP

#include "lib/json.hpp"
#include "world/item/ItemStack.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class GameData;
class Player;
class Server;

// MinMaxBounds (count, level...): a number, or {"min": a, "max": b} with either side open
struct IntBounds {
	std::optional<double> min, max;
	static IntBounds parse(const nlohmann::json& value);
	bool			 matches(double value) const { return (!min || value >= *min) && (!max || value <= *max); }
};

// ItemPredicate: the items it takes (an id, a #tag or a list; any item without), a count, and components or
// sub-predicates (enchantments, damage...): the ones not ported make it match nothing
struct ItemPredicate {
	std::vector<int> items; // Sorted; empty: any item
	bool			 anyItem = true;
	IntBounds		 count;
	nlohmann::json	 components, predicates; // Null if none
	bool			 supported = true;

	static ItemPredicate parse(const GameData& gameData, const nlohmann::json& value);
	bool				 matches(const GameData& gameData, const ItemStack& stack) const;
};

// A HolderSet of a registry ("minecraft:stone", "#minecraft:logs" or a list of them) as sorted ids
std::vector<int> holderSet(const GameData& gameData, const std::string& registry, const nlohmann::json& value);

// An advancement (vanilla's Advancement and its AdvancementNode): the tree it is in, its display, criteria,
// requirements and rewards
struct Advancement {
	struct Display {
		nlohmann::json title, description; // Components as in the data
		ItemStack	   icon;
		int			   frame = 0; // AdvancementType: task, challenge, goal
		std::string	   background;
		bool		   showToast = true, announceChat = true, hidden = false;
		float		   x = 0.0F, y = 0.0F; // TreeNodePosition
	};
	struct Criterion {
		std::string	   name, trigger;
		nlohmann::json conditions;
	};

	std::string							  id;
	int									  parent = -1, root = -1;
	std::vector<int>					  children;
	std::optional<Display>				  display;
	std::vector<Criterion>				  criteria;
	std::vector<std::vector<std::string>> requirements; // Every list needs one of its criteria
	bool								  sendsTelemetry = false;
	// AdvancementRewards (loot tables and functions aren't ported)
	int						 experience = 0;
	std::vector<std::string> recipes;

	int criterionIndex(const std::string& name) const;
};

// ServerAdvancementManager: every advancement of gamedata/advancements.json, the trees laid out
class AdvancementTree {
  public:
	// The advancements of this game data, loaded once
	static const AdvancementTree& of(const GameData& gameData);

	void load(const nlohmann::json& data, const GameData& gameData);
	const std::vector<Advancement>& all() const { return _advancements; }
	int								indexOf(const std::string& id) const;
	// The criteria listening to a trigger ("minecraft:tick"): (advancement, criterion) pairs
	const std::vector<std::pair<int, int>>& listeners(const std::string& trigger) const;
	// inventory_changed criteria by item they may match (their item predicates), then those any item may
	const std::vector<std::pair<int, int>>& inventoryListeners(int item) const;
	const std::vector<std::pair<int, int>>& inventoryListenersAnyItem() const { return _inventoryAny; }
	// The compiled item predicates of an inventory_changed criterion
	const std::vector<ItemPredicate>& inventoryItems(int advancement, int criterion) const;

  private:
	std::vector<Advancement>										  _advancements;
	std::unordered_map<std::string, int>							  _byId;
	std::unordered_map<std::string, std::vector<std::pair<int, int>>> _listeners;
	std::unordered_map<int, std::vector<std::pair<int, int>>>		  _inventoryByItem;
	std::vector<std::pair<int, int>>								  _inventoryAny;
	std::map<std::pair<int, int>, std::vector<ItemPredicate>>		  _inventoryItems;
};

// A player's advancements (PlayerAdvancements) and recipe book (ServerRecipeBook)
struct AdvancementState {
	// Criteria obtained, by advancement: when (milliseconds since the epoch)
	std::unordered_map<int, std::map<std::string, int64_t>> progress;
	std::set<int>											 visible, rootsToUpdate, progressChanged;
	bool													 firstPacket = true;
	int														 selectedTab = -1;
	// The recipes known (by recipe id), and those to highlight in the book
	std::set<std::string> recipes, highlight;
};

namespace Advancements {
	// AdvancementProgress.isDone: every requirement has one of its criteria obtained
	bool isDone(const Advancement& advancement, int index, const AdvancementState& state);
	// <world>/advancements/<uuid>.json in vanilla's layout; unknown advancements are dropped
	void		load(Player& player, const GameData& gameData, const std::filesystem::path& file);
	std::string toJson(const Player& player, const GameData& gameData);

	// PlayerAdvancements.award: the criterion obtained; done, the rewards are given and the chat told. False if it
	// already was (or doesn't exist)
	bool award(Player& player, int advancement, const std::string& criterion);
	bool revoke(Player& player, int advancement, const std::string& criterion);
	// PlayerAdvancements.flushDirty: the changes to the client (Update Advancements), each tick
	void flush(Player& player);
	// SimpleCriterionTrigger.trigger: every criterion of this trigger not obtained yet whose conditions match
	void trigger(Player& player, const std::string& trigger, const std::function<bool(const nlohmann::json& conditions)>& matches);
	// InventoryChangeTrigger: an inventory slot now holds this stack
	void inventoryChanged(Player& player, const ItemStack& stack);
	// Seen Advancements: a tab opened (the client is told it is selected), or the screen closed
	void handleSeen(Player& player, int action, const std::string& tab);

	// ServerRecipeBook.addRecipes: added to the book (shown with a toast), then recipe_unlocked. The number added
	int addRecipes(Player& player, const std::vector<std::string>& recipes);
	int removeRecipes(Player& player, const std::vector<std::string>& recipes);
	// The display entries (RecipeDisplayEntry) of the recipes the player knows, for the initial recipe book
	std::vector<int> knownDisplays(const Player& player);
} // namespace Advancements

#endif
