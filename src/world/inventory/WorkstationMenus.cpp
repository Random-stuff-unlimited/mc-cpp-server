#include "world/Stats.hpp"
#include "world/inventory/WorkstationMenus.hpp"

#include "network/TextComponent.hpp"
#include "network/buffer.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/entity/ExperienceOrb.hpp"
#include "world/item/Components.hpp"
#include "world/item/Enchantments.hpp"
#include "world/item/PlayerInventory.hpp"
#include "world/item/Recipes.hpp"
#include "world/map/Maps.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace {
	constexpr int LEVEL_EVENT_GRINDSTONE_USED	   = 1042;
	constexpr int LEVEL_EVENT_SMITHING_TABLE_USED = 1044;

	// Player.canInteractWithBlock(pos, 4.0), and the block still the workstation
	bool stillUsable(Level& level, Player& player, const BlockPos& pos, const char* block) {
		if (level.gameData().getBlockOfState(level.getBlockState(pos)) != level.gameData().getStaticId("minecraft:block", block)) return false;
		double range = (player.getGameMode() == GameMode::Creative ? 5.0 : 4.5) + 4.0;
		double eyeY	 = player.getY() + 1.62;
		double dx	 = std::max({pos.x - player.getX(), 0.0, player.getX() - (pos.x + 1.0)});
		double dy	 = std::max({pos.y - eyeY, 0.0, eyeY - (pos.y + 1.0)});
		double dz	 = std::max({pos.z - player.getZ(), 0.0, player.getZ() - (pos.z + 1.0)});
		return dx * dx + dy * dy + dz * dz < range * range;
	}

	void addInventorySlots(Menu& menu, PlayerContainer& inventory, const std::function<void(Container&, int)>& add) {
		(void)menu;
		for (int i = 9; i < 36; i++) add(inventory, i);
		for (int i = 0; i < 9; i++) add(inventory, i);
	}

	// A VarInt component (damage, max_damage, repair_cost), `fallback` if absent
	int intComponent(const ItemStack& stack, const GameData& gameData, const char* name, int fallback = 0) {
		std::optional<std::vector<uint8_t>> value = Components::get(stack, gameData, name);
		if (!value) return fallback;
		int out = 0;
		for (size_t i = 0, shift = 0; i < value->size() && shift < 35; i++, shift += 7) {
			out |= static_cast<int>((*value)[i] & 0x7F) << shift;
			if (!((*value)[i] & 0x80)) return out;
		}
		return fallback;
	}
	void setIntComponent(ItemStack& stack, const GameData& gameData, const char* name, int value) {
		Buffer encoded;
		encoded.writeVarInt(value);
		Components::set(stack, gameData, name, encoded.getData());
	}
	int maxDamage(const ItemStack& stack, const GameData& gameData) {
		const GameData::ItemProperties* properties = gameData.getItemProperties(stack.item);
		return intComponent(stack, gameData, "minecraft:max_damage", properties ? properties->maxDamage : 0);
	}
	// ItemStack.isDamageableItem: a durability, not unbreakable
	bool isDamageable(const ItemStack& stack, const GameData& gameData) {
		return !stack.isEmpty() && maxDamage(stack, gameData) > 0 && !Components::get(stack, gameData, "minecraft:unbreakable");
	}
	bool isCurse(const GameData& gameData, int enchantment) {
		static std::map<std::pair<uint64_t, int>, bool> cache;
		auto key = std::make_pair(gameData.instanceId(), enchantment);
		auto it	 = cache.find(key);
		if (it != cache.end()) return it->second;
		std::vector<int> curses = Enchantments::tagEntries(gameData, "minecraft:curse");
		return cache[key] = std::find(curses.begin(), curses.end(), enchantment) != curses.end();
	}

	// The items that provide a trim material (their minecraft:provides_trim_material component), and the material
	const std::map<std::string, const char*>& trimMaterials() {
		static const std::map<std::string, const char*> MATERIALS = {
				{"minecraft:amethyst_shard", "minecraft:amethyst"}, {"minecraft:copper_ingot", "minecraft:copper"},
				{"minecraft:diamond", "minecraft:diamond"},			{"minecraft:emerald", "minecraft:emerald"},
				{"minecraft:gold_ingot", "minecraft:gold"},			{"minecraft:iron_ingot", "minecraft:iron"},
				{"minecraft:lapis_lazuli", "minecraft:lapis"},		{"minecraft:netherite_ingot", "minecraft:netherite"},
				{"minecraft:quartz", "minecraft:quartz"},			{"minecraft:redstone", "minecraft:redstone"},
				{"minecraft:resin_brick", "minecraft:resin"},
		};
		return MATERIALS;
	}

	bool testOptional(bool any, const Ingredient& ingredient, const ItemStack& stack) { return any ? stack.isEmpty() : ingredient.test(stack); }

	// SmithingRecipe.matches and assemble: the result for these three items, empty if no recipe takes them
	ItemStack smithingResult(const RecipeManager& recipes, const GameData& gameData, const ItemStack& templ, const ItemStack& base,
							 const ItemStack& addition) {
		for (const Recipe* recipe : recipes.byType(RecipeType::Smithing)) {
			if (recipe->kind != Recipe::Kind::SmithingTransform && recipe->kind != Recipe::Kind::SmithingTrim) continue;
			if (!testOptional(recipe->anyTemplate, recipe->smithingTemplate, templ) || !recipe->smithingBase.test(base) ||
				!testOptional(recipe->anyAddition, recipe->smithingAddition, addition)) {
				continue;
			}
			if (recipe->kind == Recipe::Kind::SmithingTransform) {
				// base.transmuteCopy(result): the base's components on the result item
				ItemStack result = base;
				result.item		 = recipe->result.item;
				result.count	 = recipe->result.count;
				return result;
			}
			// SmithingTrimRecipe.applyTrim: the material the addition provides and the recipe's pattern
			auto material = trimMaterials().find(gameData.getStaticName("minecraft:item", addition.item));
			if (material == trimMaterials().end()) return {};
			int materialId = gameData.getSyncedId("minecraft:trim_material", material->second);
			int patternId  = gameData.getSyncedId("minecraft:trim_pattern", recipe->trimPattern);
			if (materialId < 0 || patternId < 0) return {};
			Buffer trim; // ArmorTrim: the material and pattern holders (registry id + 1)
			trim.writeVarInt(materialId + 1);
			trim.writeVarInt(patternId + 1);
			std::optional<std::vector<uint8_t>> current = Components::get(base, gameData, "minecraft:trim");
			if (current && *current == trim.getData()) return {}; // Already this trim
			ItemStack result = base.copyWithCount(1);
			Components::set(result, gameData, "minecraft:trim", trim.getData());
			return result;
		}
		return {};
	}
} // namespace

// ===== Stonecutter =====

StonecutterMenu::StonecutterMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos)
	: Menu(level, player, containerId, "minecraft:stonecutter"), _inventory(inventory), _pos(pos) {
	addSlot(_input, 0);
	addSlot(_result, 0, Slot::Kind::Result);
	addInventorySlots(*this, _inventory, [this](Container& container, int slot) { addSlot(container, slot); });
	addDataSlots(1);
	_input.changed = [this] { slotsChanged(); };
}

void StonecutterMenu::slotsChanged() {
	const ItemStack& input = _input.item(0);
	int				 item  = input.isEmpty() ? 0 : input.item;
	if (item == _inputItem) return;
	_inputItem = item;
	// setupRecipeList
	_selected = -1;
	_result.setItem(0, ItemStack());
	_recipes = _level.recipes().stonecutterRecipesFor(input);
}

void StonecutterMenu::setupResult(int index) {
	if (!_recipes.empty() && index >= 0 && index < static_cast<int>(_recipes.size())) {
		_result.setItem(0, _recipes[static_cast<size_t>(index)]->result);
	} else {
		_result.setItem(0, ItemStack());
	}
	broadcastChanges();
}

bool StonecutterMenu::clickMenuButton(int id) {
	if (id < 0 || id >= static_cast<int>(_recipes.size())) return false;
	_selected = id;
	setupResult(id);
	return true;
}

void StonecutterMenu::onTake(Slot& slot, const ItemStack& stack) {
	if (slot.kind != Slot::Kind::Result) {
		Menu::onTake(slot, stack);
		return;
	}
	Stats::crafted(_player, stack, stack.count);
	ItemStack used = _input.removeItem(0, 1);
	if (_input.item(0).isEmpty()) _input.setItem(0, ItemStack());
	_input.setChanged();
	if (!used.isEmpty()) setupResult(_selected);
	int64_t time = _level.getGameTime();
	if (_lastSound != time) {
		_level.playSound(nullptr, _pos, "minecraft:ui.stonecutter.take_result", Level::SoundSource::Blocks);
		_lastSound = time;
	}
}

ItemStack StonecutterMenu::quickMoveStack(int index) {
	Slot& slot = _slots[index];
	if (!slot.hasItem()) return {};
	ItemStack& stack	= slot.item();
	ItemStack  original = stack;
	if (index == 1) {
		if (!moveItemStackTo(stack, 2, 38, true)) return {};
	} else if (index == 0) {
		if (!moveItemStackTo(stack, 2, 38, false)) return {};
	} else if (!_level.recipes().stonecutterRecipesFor(stack).empty()) {
		if (!moveItemStackTo(stack, 0, 1, false)) return {};
	} else if (index >= 2 && index < 29) {
		if (!moveItemStackTo(stack, 29, 38, false)) return {};
	} else if (index >= 29 && index < 38 && !moveItemStackTo(stack, 2, 29, false)) {
		return {};
	}
	if (stack.isEmpty()) slot.set(ItemStack());
	slot.setChanged();
	if (stack.count == original.count) return {};
	ItemStack taken = original; // Slot.onQuickCraft: what was moved
	taken.count		= original.count - stack.count;
	onTake(slot, taken);
	broadcastChanges();
	return original;
}

bool StonecutterMenu::stillValid() { return stillUsable(_level, _player, _pos, "minecraft:stonecutter"); }

void StonecutterMenu::removed() {
	Menu::removed();
	_result.removeItemNoUpdate(0);
	clearContainer(_input);
}

// ===== Smithing table =====

SmithingMenu::SmithingMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos)
	: Menu(level, player, containerId, "minecraft:smithing"), _inventory(inventory), _pos(pos) {
	// SmithingMenu.createInputSlotDefinitions: each input takes what some smithing recipe takes there
	for (int i = 0; i < 3; i++) {
		Slot& slot	   = addSlot(_inputs, i);
		slot.placeRule = [this, i](const ItemStack& stack) {
			for (const Recipe* recipe : _level.recipes().byType(RecipeType::Smithing)) {
				if (recipe->kind != Recipe::Kind::SmithingTransform && recipe->kind != Recipe::Kind::SmithingTrim) continue;
				if (i == 0 && !recipe->anyTemplate && recipe->smithingTemplate.test(stack)) return true;
				if (i == 1 && recipe->smithingBase.test(stack)) return true;
				if (i == 2 && !recipe->anyAddition && recipe->smithingAddition.test(stack)) return true;
			}
			return false;
		};
	}
	addSlot(_result, 0, Slot::Kind::Result);
	addInventorySlots(*this, _inventory, [this](Container& container, int slot) { addSlot(container, slot); });
	_inputs.changed = [this] { updateResult(); };
}

void SmithingMenu::updateResult() {
	_result.setItem(0, smithingResult(_level.recipes(), _gameData, _inputs.item(0), _inputs.item(1), _inputs.item(2)));
}

int SmithingMenu::inputSlotFor(const ItemStack& stack) const {
	for (int i = 0; i < 3; i++) {
		if (_slots[static_cast<size_t>(i)].mayPlace(stack, _gameData)) return i;
	}
	return -1;
}

void SmithingMenu::onTake(Slot& slot, const ItemStack& stack) {
	if (slot.kind != Slot::Kind::Result) {
		Menu::onTake(slot, stack);
		return;
	}
	Stats::crafted(_player, stack, stack.count);
	// shrinkStackInSlot: one of each input
	for (int i = 0; i < 3; i++) {
		ItemStack& input = _inputs.item(i);
		if (input.isEmpty()) continue;
		input.shrink(1);
		if (input.isEmpty()) input = ItemStack();
	}
	_inputs.setChanged();
	_level.levelEvent(nullptr, LEVEL_EVENT_SMITHING_TABLE_USED, _pos, 0);
}

ItemStack SmithingMenu::quickMoveStack(int index) {
	Slot& slot = _slots[index];
	if (!slot.hasItem()) return {};
	ItemStack& stack	= slot.item();
	ItemStack  original = stack;
	if (index == 3) {
		if (!moveItemStackTo(stack, 4, 40, true)) return {};
	} else if (index < 3) {
		if (!moveItemStackTo(stack, 4, 40, false)) return {};
	} else if (int target = inputSlotFor(stack); target >= 0) {
		if (!moveItemStackTo(stack, target, 3, false)) return {};
	} else if (index >= 4 && index < 31) {
		if (!moveItemStackTo(stack, 31, 40, false)) return {};
	} else if (index >= 31 && index < 40 && !moveItemStackTo(stack, 4, 31, false)) {
		return {};
	}
	if (stack.isEmpty()) slot.set(ItemStack());
	slot.setChanged();
	if (stack.count == original.count) return {};
	ItemStack taken = original; // Slot.onQuickCraft: what was moved
	taken.count		= original.count - stack.count;
	onTake(slot, taken);
	return original;
}

bool SmithingMenu::stillValid() { return stillUsable(_level, _player, _pos, "minecraft:smithing_table"); }

void SmithingMenu::removed() {
	Menu::removed();
	_result.removeItemNoUpdate(0);
	clearContainer(_inputs);
}

// ===== Grindstone =====

GrindstoneMenu::GrindstoneMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos)
	: Menu(level, player, containerId, "minecraft:grindstone"), _inventory(inventory), _pos(pos) {
	for (int i = 0; i < 2; i++) {
		Slot& slot	   = addSlot(_inputs, i);
		slot.placeRule = [this](const ItemStack& stack) {
			// stack.isDamageableItem() || EnchantmentHelper.hasAnyEnchantments(stack)
			return isDamageable(stack, _gameData) || !Enchantments::of(_gameData, stack).empty();
		};
	}
	addSlot(_result, 0, Slot::Kind::Result);
	addInventorySlots(*this, _inventory, [this](Container& container, int slot) { addSlot(container, slot); });
	_inputs.changed = [this] { updateResult(); };
}

void GrindstoneMenu::updateResult() {
	_result.setItem(0, computeResult(_inputs.item(0), _inputs.item(1)));
	broadcastChanges();
}

ItemStack GrindstoneMenu::computeResult(const ItemStack& top, const ItemStack& bottom) const {
	if (top.isEmpty() && bottom.isEmpty()) return {};
	if (top.count > 1 || bottom.count > 1) return {};
	if (top.isEmpty() || bottom.isEmpty()) {
		const ItemStack& single = top.isEmpty() ? bottom : top;
		if (Enchantments::of(_gameData, single).empty()) return {};
		return removeNonCurses(single);
	}
	return mergeItems(top, bottom);
}

ItemStack GrindstoneMenu::mergeItems(const ItemStack& top, const ItemStack& bottom) const {
	if (top.item != bottom.item) return {};
	int max	   = std::max(maxDamage(top, _gameData), maxDamage(bottom, _gameData));
	int left   = maxDamage(top, _gameData) - intComponent(top, _gameData, "minecraft:damage");
	int right  = maxDamage(bottom, _gameData) - intComponent(bottom, _gameData, "minecraft:damage");
	int total  = left + right + max * 5 / 100;
	int count  = 1;
	if (!isDamageable(top, _gameData)) {
		const GameData::ItemProperties* properties = _gameData.getItemProperties(top.item);
		if (!properties || properties->maxStackSize < 2 || !top.sameItemSameComponents(bottom)) return {};
		count = 2;
	}
	ItemStack result = top.copyWithCount(count);
	if (isDamageable(result, _gameData)) {
		setIntComponent(result, _gameData, "minecraft:max_damage", max);
		setIntComponent(result, _gameData, "minecraft:damage", std::max(max - total, 0));
	}
	// mergeEnchantsFrom: the bottom's enchantments upgrade the top's (a curse only when the top hasn't it)
	std::vector<std::pair<int, int>> enchantments = Enchantments::of(_gameData, result);
	for (auto [id, level] : Enchantments::of(_gameData, bottom)) {
		auto existing = std::find_if(enchantments.begin(), enchantments.end(), [id](const auto& entry) { return entry.first == id; });
		if (isCurse(_gameData, id) && existing != enchantments.end()) continue;
		if (existing == enchantments.end()) enchantments.emplace_back(id, level);
		else existing->second = std::max(existing->second, level);
	}
	Enchantments::set(_gameData, result, enchantments);
	return removeNonCurses(result);
}

ItemStack GrindstoneMenu::removeNonCurses(ItemStack stack) const {
	std::vector<std::pair<int, int>> curses;
	for (auto [id, level] : Enchantments::of(_gameData, stack)) {
		if (isCurse(_gameData, id)) curses.emplace_back(id, level);
	}
	Enchantments::set(_gameData, stack, curses);
	// An enchanted book left without enchantments is a book again
	if (curses.empty() && _gameData.getStaticName("minecraft:item", stack.item) == "minecraft:enchanted_book") {
		ItemStack book(_gameData.getStaticId("minecraft:item", "minecraft:book"), stack.count);
		book.components = stack.components;
		Components::set(book, _gameData, "minecraft:stored_enchantments", std::nullopt);
		stack = book;
	}
	// The repair cost of what is left: AnvilMenu.calculateIncreasedRepairCost once per curse
	int cost = 0;
	for (size_t i = 0; i < curses.size(); i++) cost = cost * 2 + 1;
	if (cost > 0) setIntComponent(stack, _gameData, "minecraft:repair_cost", cost);
	else Components::set(stack, _gameData, "minecraft:repair_cost", std::nullopt);
	return stack;
}

int GrindstoneMenu::experienceFrom(const ItemStack& stack) const {
	int total = 0;
	for (auto [id, level] : Enchantments::of(_gameData, stack)) {
		if (isCurse(_gameData, id)) continue;
		if (const nlohmann::json* definition = Enchantments::definition(_gameData, id)) total += Enchantments::cost_min(*definition, level);
	}
	return total;
}

void GrindstoneMenu::onTake(Slot& slot, const ItemStack& stack) {
	if (slot.kind != Slot::Kind::Result) {
		Menu::onTake(slot, stack);
		return;
	}
	// getExperienceAmount: half to all of the removed enchantments' minimum costs
	int xp = experienceFrom(_inputs.item(0)) + experienceFrom(_inputs.item(1));
	if (xp > 0) {
		int half = static_cast<int>(std::ceil(xp / 2.0));
		xp		 = half + _level.random().nextInt(half);
		if (auto orb = ExperienceOrb::create(_level, {_pos.x + 0.5, _pos.y + 0.5, _pos.z + 0.5}, xp)) _level.entities().add(std::move(orb));
	}
	_level.levelEvent(nullptr, LEVEL_EVENT_GRINDSTONE_USED, _pos, 0);
	_inputs.setItem(0, ItemStack());
	_inputs.setItem(1, ItemStack());
	_inputs.setChanged();
}

ItemStack GrindstoneMenu::quickMoveStack(int index) {
	Slot& slot = _slots[index];
	if (!slot.hasItem()) return {};
	ItemStack& stack	= slot.item();
	ItemStack  original = stack;
	if (index == 2) {
		if (!moveItemStackTo(stack, 3, 39, true)) return {};
	} else if (index != 0 && index != 1) {
		if (!_inputs.item(0).isEmpty() && !_inputs.item(1).isEmpty()) {
			if (index >= 3 && index < 30) {
				if (!moveItemStackTo(stack, 30, 39, false)) return {};
			} else if (index >= 30 && index < 39 && !moveItemStackTo(stack, 3, 30, false)) {
				return {};
			}
		} else if (!moveItemStackTo(stack, 0, 2, false)) {
			return {};
		}
	} else if (!moveItemStackTo(stack, 3, 39, false)) {
		return {};
	}
	if (stack.isEmpty()) slot.set(ItemStack());
	slot.setChanged();
	if (stack.count == original.count) return {};
	ItemStack taken = original; // Slot.onQuickCraft: what was moved
	taken.count		= original.count - stack.count;
	onTake(slot, taken);
	return original;
}

bool GrindstoneMenu::stillValid() { return stillUsable(_level, _player, _pos, "minecraft:grindstone"); }

void GrindstoneMenu::removed() {
	Menu::removed();
	clearContainer(_inputs);
}

// ===== Cartography table =====

CartographyTableMenu::CartographyTableMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos)
	: Menu(level, player, containerId, "minecraft:cartography_table"), _inventory(inventory), _pos(pos) {
	Slot& map	   = addSlot(_inputs, 0);
	map.placeRule  = [this](const ItemStack& stack) { return Maps::mapId(_gameData, stack).has_value(); };
	Slot& extra	   = addSlot(_inputs, 1);
	extra.placeRule = [this](const ItemStack& stack) {
		const std::string& name = _gameData.getStaticName("minecraft:item", stack.item);
		return name == "minecraft:paper" || name == "minecraft:map" || name == "minecraft:glass_pane";
	};
	addSlot(_result, 0, Slot::Kind::Result);
	addInventorySlots(*this, _inventory, [this](Container& container, int slot) { addSlot(container, slot); });
	_inputs.changed = [this] { setupResult(); };
}

void CartographyTableMenu::setupResult() {
	const ItemStack& map   = _inputs.item(0);
	const ItemStack& extra = _inputs.item(1);
	MapData*		 data  = map.isEmpty() ? nullptr : Maps::data(_level, map);
	if (!data) {
		_result.setItem(0, ItemStack());
		return;
	}
	const std::string& name = extra.isEmpty() ? std::string() : _gameData.getStaticName("minecraft:item", extra.item);
	ItemStack		   out;
	if (name == "minecraft:paper" && !data->locked && data->scale < 4) {
		out = map.copyWithCount(1);
		Components::set(out, _gameData, "minecraft:map_post_processing", std::vector<uint8_t>{1});
	} else if (name == "minecraft:glass_pane" && !data->locked) {
		out = map.copyWithCount(1);
		Components::set(out, _gameData, "minecraft:map_post_processing", std::vector<uint8_t>{0});
	} else if (name == "minecraft:map") {
		out = map.copyWithCount(2);
	}
	_result.setItem(0, out);
}

void CartographyTableMenu::onTake(Slot& slot, const ItemStack& stack) {
	if (slot.kind != Slot::Kind::Result) {
		Menu::onTake(slot, stack);
		return;
	}
	Stats::crafted(_player, stack, stack.count);
	for (int i = 0; i < 2; i++) {
		ItemStack& input = _inputs.item(i);
		if (input.isEmpty()) continue;
		input.shrink(1);
		if (input.isEmpty()) input = ItemStack();
	}
	_inputs.setChanged();
	int64_t time = _level.getGameTime();
	if (_lastSound != time) {
		_level.playSound(nullptr, _pos, "minecraft:ui.cartography_table.take_result", Level::SoundSource::Blocks);
		_lastSound = time;
	}
}

ItemStack CartographyTableMenu::quickMoveStack(int index) {
	Slot& slot = _slots[index];
	if (!slot.hasItem()) return {};
	ItemStack& stack	= slot.item();
	ItemStack  original = stack;
	if (index == 2) {
		// Item.onCraftedBy: the zoomed out or locked map is made before it moves
		Maps::postProcess(_level, stack);
		original = stack;
		if (!moveItemStackTo(stack, 3, 39, true)) return {};
	} else if (index != 0 && index != 1) {
		const std::string& name = _gameData.getStaticName("minecraft:item", stack.item);
		if (Maps::mapId(_gameData, stack)) {
			if (!moveItemStackTo(stack, 0, 1, false)) return {};
		} else if (name == "minecraft:paper" || name == "minecraft:map" || name == "minecraft:glass_pane") {
			if (!moveItemStackTo(stack, 1, 2, false)) return {};
		} else if (index >= 3 && index < 30) {
			if (!moveItemStackTo(stack, 30, 39, false)) return {};
		} else if (index >= 30 && index < 39 && !moveItemStackTo(stack, 3, 30, false)) {
			return {};
		}
	} else if (!moveItemStackTo(stack, 3, 39, false)) {
		return {};
	}
	if (stack.isEmpty()) slot.set(ItemStack());
	slot.setChanged();
	if (stack.count == original.count) return {};
	ItemStack taken = original;
	taken.count		= original.count - stack.count;
	onTake(slot, taken);
	broadcastChanges();
	return original;
}

bool CartographyTableMenu::stillValid() { return stillUsable(_level, _player, _pos, "minecraft:cartography_table"); }

void CartographyTableMenu::removed() {
	Menu::removed();
	_result.removeItemNoUpdate(0);
	clearContainer(_inputs);
}

// ===== Loom =====

namespace {
	const char* DYE_COLORS[] = {"white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
								"light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"};

	// minecraft:banner_patterns, as on the network: VarInt count, then per layer the pattern (holder: id + 1) and the color
	std::vector<std::pair<int, int>> decodeLayers(const std::vector<uint8_t>& value) {
		std::vector<std::pair<int, int>> layers;
		Buffer							 buf(value);
		try {
			int count = buf.readVarInt();
			for (int i = 0; i < count; i++) {
				int pattern = buf.readVarInt() - 1;
				if (pattern < 0) return {}; // An inline pattern: not ours
				layers.emplace_back(pattern, buf.readVarInt());
			}
		} catch (const std::exception&) {
			return {};
		}
		return layers;
	}
	std::vector<uint8_t> encodeLayers(const std::vector<std::pair<int, int>>& layers) {
		Buffer buf;
		buf.writeVarInt(static_cast<int32_t>(layers.size()));
		for (const auto& [pattern, color] : layers) {
			buf.writeVarInt(pattern + 1);
			buf.writeVarInt(color);
		}
		return buf.getData();
	}
} // namespace

LoomMenu::LoomMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos)
	: Menu(level, player, containerId, "minecraft:loom"), _inventory(inventory), _pos(pos) {
	addSlot(_inputs, 0).placeRule = [this](const ItemStack& stack) { return isBanner(stack); };
	addSlot(_inputs, 1).placeRule = [this](const ItemStack& stack) { return dyeColor(stack) >= 0; };
	addSlot(_inputs, 2).placeRule = [this](const ItemStack& stack) { return isPatternItem(stack); };
	addSlot(_result, 0, Slot::Kind::Result);
	addInventorySlots(*this, _inventory, [this](Container& container, int slot) { addSlot(container, slot); });
	addDataSlots(1);
	_inputs.changed = [this] { slotsChanged(); };
}

bool LoomMenu::isBanner(const ItemStack& stack) const { return !stack.isEmpty() && _gameData.isInTag("minecraft:item", "minecraft:banners", stack.item); }

int LoomMenu::dyeColor(const ItemStack& stack) const {
	if (stack.isEmpty()) return -1;
	const std::string& name = _gameData.getStaticName("minecraft:item", stack.item);
	for (int i = 0; i < 16; i++) {
		if (name == std::string("minecraft:") + DYE_COLORS[i] + "_dye") return i;
	}
	return -1;
}

bool LoomMenu::isPatternItem(const ItemStack& stack) const {
	if (stack.isEmpty()) return false;
	const std::string& name = _gameData.getStaticName("minecraft:item", stack.item);
	return name.size() > 15 && name.compare(name.size() - 15, 15, "_banner_pattern") == 0;
}

std::vector<int> LoomMenu::selectablePatterns(const ItemStack& patternItem) const {
	// The item's minecraft:provides_banner_patterns: the tag pattern_item/<name> ("flower" for flower_banner_pattern)
	std::string tag = "minecraft:no_item_required";
	if (!patternItem.isEmpty()) {
		std::string name = _gameData.getStaticName("minecraft:item", patternItem.item);
		name			 = name.substr(10, name.size() - 10 - 15);
		tag				 = "minecraft:pattern_item/" + name;
	}
	for (const GameData::RegistryTags& tags : _gameData.getTags()) {
		if (tags.registry != "minecraft:banner_pattern") continue;
		for (const auto& [tagName, entries] : tags.tags) {
			if (tagName == tag) return entries;
		}
	}
	return {};
}

void LoomMenu::slotsChanged() {
	const ItemStack& banner	 = _inputs.item(0);
	const ItemStack& dye	 = _inputs.item(1);
	const ItemStack& pattern = _inputs.item(2);
	if (banner.isEmpty() || dye.isEmpty()) {
		_result.setItem(0, ItemStack());
		_patterns.clear();
		_selected = -1;
		return;
	}
	bool			 valid	  = _selected >= 0 && _selected < static_cast<int>(_patterns.size());
	std::vector<int> previous = _patterns;
	_patterns				  = selectablePatterns(pattern);
	int chosen				  = -1;
	if (_patterns.size() == 1) {
		_selected = 0;
		chosen	  = _patterns[0];
	} else if (!valid) {
		_selected = -1;
	} else {
		// The same pattern, wherever it is in the new list
		auto it	  = std::find(_patterns.begin(), _patterns.end(), previous[static_cast<size_t>(_selected)]);
		_selected = it == _patterns.end() ? -1 : static_cast<int>(it - _patterns.begin());
		if (_selected >= 0) chosen = *it;
	}
	if (chosen >= 0) {
		std::optional<std::vector<uint8_t>> layers = Components::get(banner, _gameData, "minecraft:banner_patterns");
		if (layers && decodeLayers(*layers).size() >= 6) {
			_selected = -1;
			_result.setItem(0, ItemStack());
		} else {
			setupResult(chosen);
		}
	} else {
		_result.setItem(0, ItemStack());
	}
}

void LoomMenu::setupResult(int pattern) {
	ItemStack							banner = _inputs.item(0).copyWithCount(1);
	std::optional<std::vector<uint8_t>> value  = Components::get(banner, _gameData, "minecraft:banner_patterns");
	std::vector<std::pair<int, int>>	layers = value ? decodeLayers(*value) : std::vector<std::pair<int, int>>{};
	layers.emplace_back(pattern, dyeColor(_inputs.item(1)));
	Components::set(banner, _gameData, "minecraft:banner_patterns", encodeLayers(layers));
	if (!banner.sameItemSameComponents(_result.item(0)) || _result.item(0).count != 1) _result.setItem(0, banner);
}

bool LoomMenu::clickMenuButton(int id) {
	if (id < 0 || id >= static_cast<int>(_patterns.size())) return false;
	_selected = id;
	setupResult(_patterns[static_cast<size_t>(id)]);
	return true;
}

void LoomMenu::onTake(Slot& slot, const ItemStack& stack) {
	if (slot.kind != Slot::Kind::Result) {
		Menu::onTake(slot, stack);
		return;
	}
	for (int i = 0; i < 2; i++) {
		ItemStack& input = _inputs.item(i);
		if (input.isEmpty()) continue;
		input.shrink(1);
		if (input.isEmpty()) input = ItemStack();
	}
	if (_inputs.item(0).isEmpty() || _inputs.item(1).isEmpty()) _selected = -1;
	_inputs.setChanged();
	int64_t time = _level.getGameTime();
	if (_lastSound != time) {
		_level.playSound(nullptr, _pos, "minecraft:ui.loom.take_result", Level::SoundSource::Blocks);
		_lastSound = time;
	}
}

ItemStack LoomMenu::quickMoveStack(int index) {
	Slot& slot = _slots[index];
	if (!slot.hasItem()) return {};
	ItemStack& stack	= slot.item();
	ItemStack  original = stack;
	if (index == 3) {
		if (!moveItemStackTo(stack, 4, 40, true)) return {};
	} else if (index > 3) {
		if (isBanner(stack)) {
			if (!moveItemStackTo(stack, 0, 1, false)) return {};
		} else if (dyeColor(stack) >= 0) {
			if (!moveItemStackTo(stack, 1, 2, false)) return {};
		} else if (isPatternItem(stack)) {
			if (!moveItemStackTo(stack, 2, 3, false)) return {};
		} else if (index < 31) {
			if (!moveItemStackTo(stack, 31, 40, false)) return {};
		} else if (!moveItemStackTo(stack, 4, 31, false)) {
			return {};
		}
	} else if (!moveItemStackTo(stack, 4, 40, false)) {
		return {};
	}
	if (stack.isEmpty()) slot.set(ItemStack());
	slot.setChanged();
	if (stack.count == original.count) return {};
	ItemStack taken = original;
	taken.count		= original.count - stack.count;
	onTake(slot, taken);
	broadcastChanges();
	return original;
}

bool LoomMenu::stillValid() { return stillUsable(_level, _player, _pos, "minecraft:loom"); }

void LoomMenu::removed() {
	Menu::removed();
	_result.removeItemNoUpdate(0);
	clearContainer(_inputs);
}

namespace Menus {
	namespace {
		template <typename T> void openWorkstation(Player& player, Level& level, const BlockPos& pos, const char* title) {
			if (player.openMenuSlot()) closeContainer(player, level);
			int	   id = player.nextContainerCounter();
			Buffer name;
			TextComponent::writeTranslatable(name, title, {});
			open(player, level, std::make_unique<T>(level, player, player.inventory(), id, pos), name.getData());
		}
	} // namespace

	void openLoom(Player& player, Level& level, const BlockPos& pos) { openWorkstation<LoomMenu>(player, level, pos, "container.loom"); }
	void openCartographyTable(Player& player, Level& level, const BlockPos& pos) {
		openWorkstation<CartographyTableMenu>(player, level, pos, "container.cartography_table");
	}
	void openStonecutter(Player& player, Level& level, const BlockPos& pos) { openWorkstation<StonecutterMenu>(player, level, pos, "container.stonecutter"); }
	void openSmithing(Player& player, Level& level, const BlockPos& pos) { openWorkstation<SmithingMenu>(player, level, pos, "container.upgrade"); }
	void openGrindstone(Player& player, Level& level, const BlockPos& pos) { openWorkstation<GrindstoneMenu>(player, level, pos, "container.grindstone_title"); }
} // namespace Menus
