#include "world/Stats.hpp"

#include "world/item/ItemStack.hpp"

#include "PacketIds.hpp"
#include "data/GameData.hpp"
#include "lib/json.hpp"
#include "logger.hpp"
#include "network/buffer.hpp"
#include "network/packet.hpp"
#include "network/server.hpp"
#include "player.hpp"

#include <vector>
#include <tuple>
#include <fstream>

namespace {
	const char* const TYPE_NAMES[] = {"minecraft:mined",  "minecraft:crafted", "minecraft:used",	  "minecraft:broken", "minecraft:picked_up",
									  "minecraft:dropped", "minecraft:killed", "minecraft:killed_by", "minecraft:custom"};
	constexpr int	  DATA_VERSION = 4556; // 1.21.10
} // namespace

const char* PlayerStats::registryOf(Type type) {
	switch (type) {
	case Mined: return "minecraft:block";
	case Killed:
	case KilledBy: return "minecraft:entity_type";
	case Custom: return "minecraft:custom_stat";
	default: return "minecraft:item";
	}
}

int PlayerStats::get(Type type, int id) const {
	auto it = _values.find({type, id});
	return it == _values.end() ? 0 : it->second;
}

void PlayerStats::award(Type type, int id, int amount) {
	if (id < 0 || amount == 0) return;
	int64_t value		  = static_cast<int64_t>(get(type, id)) + amount;
	_values[{type, id}] = static_cast<int>(std::min<int64_t>(value, 0x7FFFFFFF));
}

void PlayerStats::set(Type type, int id, int value) {
	if (id >= 0) _values[{type, id}] = value;
}

void PlayerStats::load(const std::filesystem::path& file, const GameData& gameData) {
	_values.clear();
	std::ifstream in(file);
	if (!in) return;
	try {
		nlohmann::json data = nlohmann::json::parse(in);
		for (int type = 0; type <= Custom; type++) {
			if (!data.contains("stats") || !data["stats"].contains(TYPE_NAMES[type])) continue;
			for (const auto& [name, value] : data["stats"][TYPE_NAMES[type]].items()) {
				int id = gameData.getStaticId(registryOf(static_cast<Type>(type)), name);
				if (id >= 0 && value.is_number_integer()) _values[{type, id}] = value.get<int>();
			}
		}
	} catch (const std::exception& e) {
		g_logger->logGameInfo(ERROR, "Couldn't read " + file.string() + ": " + e.what(), "Stats");
	}
}

std::string PlayerStats::toJson(const GameData& gameData) const {
	nlohmann::json data;
	data["stats"] = nlohmann::json::object();
	for (const auto& [key, value] : _values) {
		std::string name = gameData.getStaticName(registryOf(static_cast<Type>(key.first)), key.second);
		if (!name.empty()) data["stats"][TYPE_NAMES[key.first]][name] = value;
	}
	data["DataVersion"] = DATA_VERSION;
	return data.dump();
}

namespace Stats {
	void custom(Player& player, const GameData& gameData, const char* name, int amount) {
		player.stats().award(PlayerStats::Custom, gameData.getStaticId("minecraft:custom_stat", name), amount);
	}

	void send(Server& server, Player& player) {
		// ClientboundAwardStatsPacket: (stat type, stat id, value) for each
		const auto& values = player.stats().values();
		Buffer		data;
		data.writeVarInt(static_cast<int>(values.size()));
		for (const auto& [key, value] : values) {
			data.writeVarInt(key.first);
			data.writeVarInt(key.second);
			data.writeVarInt(value);
		}
		Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::AWARD_STATS, data, server);
	}
	void blockUsed(Player& player, const GameData& gameData, int block, bool menuOpened) {
		// The most specific class first (a trapped chest is a chest, a smithing table a crafting table...)
		static const std::vector<std::tuple<const char*, const char*, bool>> STATS = {
				{"TrappedChestBlock", "minecraft:trigger_trapped_chest", true},
				{"EnderChestBlock", "minecraft:open_enderchest", true},
				{"ChestBlock", "minecraft:open_chest", true},
				{"ShulkerBoxBlock", "minecraft:open_shulker_box", true},
				{"BarrelBlock", "minecraft:open_barrel", true},
				{"DropperBlock", "minecraft:inspect_dropper", true},
				{"DispenserBlock", "minecraft:inspect_dispenser", true},
				{"HopperBlock", "minecraft:inspect_hopper", true},
				{"BlastFurnaceBlock", "minecraft:interact_with_blast_furnace", true},
				{"SmokerBlock", "minecraft:interact_with_smoker", true},
				{"FurnaceBlock", "minecraft:interact_with_furnace", true},
				{"BrewingStandBlock", "minecraft:interact_with_brewingstand", true},
				{"BeaconBlock", "minecraft:interact_with_beacon", true},
				{"LecternBlock", "minecraft:interact_with_lectern", true},
				{"SmithingTableBlock", "minecraft:interact_with_smithing_table", true},
				{"CartographyTableBlock", "minecraft:interact_with_cartography_table", true},
				{"FletchingTableBlock", nullptr, true},
				{"CraftingTableBlock", "minecraft:interact_with_crafting_table", true},
				{"AnvilBlock", "minecraft:interact_with_anvil", true},
				{"GrindstoneBlock", "minecraft:interact_with_grindstone", true},
				{"StonecutterBlock", "minecraft:interact_with_stonecutter", true},
				{"LoomBlock", "minecraft:interact_with_loom", true},
				{"CampfireBlock", "minecraft:interact_with_campfire", false},
				{"NoteBlock", "minecraft:tune_noteblock", false},
				{"BellBlock", "minecraft:bell_ring", false},
				{"CakeBlock", "minecraft:eat_cake_slice", false},
				{"FlowerPotBlock", "minecraft:pot_flower", false},
				{"JukeboxBlock", "minecraft:play_record", false},
		};
		for (const auto& [javaClass, stat, needsMenu] : STATS) {
			if (!gameData.isInstanceOf(block, javaClass)) continue;
			if (stat && (!needsMenu || menuOpened)) custom(player, gameData, stat);
			return;
		}
	}

	void crafted(Player& player, const ItemStack& stack, int count) {
		if (stack.isEmpty() || count <= 0) return;
		player.stats().award(PlayerStats::Crafted, stack.item, count);
	}
} // namespace Stats
