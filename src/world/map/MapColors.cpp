#include "world/map/MapColors.hpp"

#include "data/GameData.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapColors {
	namespace {
		struct Named {
			const char* name;
			uint8_t		color;
		};
		const Named dyes[] = {
				{"white", SNOW},		  {"orange", COLOR_ORANGE},	   {"magenta", COLOR_MAGENTA},	  {"light_blue", COLOR_LIGHT_BLUE},
				{"yellow", COLOR_YELLOW}, {"lime", COLOR_LIGHT_GREEN}, {"pink", COLOR_PINK},		  {"light_gray", COLOR_LIGHT_GRAY},
				{"gray", COLOR_GRAY},	  {"cyan", COLOR_CYAN},		   {"purple", COLOR_PURPLE},	  {"blue", COLOR_BLUE},
				{"brown", COLOR_BROWN},	  {"green", COLOR_GREEN},	   {"red", COLOR_RED},			  {"black", COLOR_BLACK},
		};
		// Terracotta of a dye color (TERRACOTTA_* follow the dye order)
		const Named terracottas[] = {
				{"white", TERRACOTTA_WHITE},	   {"orange", TERRACOTTA_ORANGE}, {"magenta", TERRACOTTA_MAGENTA}, {"light_blue", TERRACOTTA_LIGHT_BLUE},
				{"yellow", TERRACOTTA_YELLOW},	   {"lime", TERRACOTTA_LIGHT_GREEN}, {"pink", TERRACOTTA_PINK},	   {"light_gray", TERRACOTTA_LIGHT_GRAY},
				{"gray", TERRACOTTA_GRAY},		   {"cyan", TERRACOTTA_CYAN},		 {"purple", TERRACOTTA_PURPLE}, {"blue", TERRACOTTA_BLUE},
				{"brown", TERRACOTTA_BROWN},	   {"green", TERRACOTTA_GREEN},		 {"red", TERRACOTTA_RED},		{"black", TERRACOTTA_BLACK},
		};
		// Wood types: the planks' color (and stripped logs', log tops'), the bark's
		struct Wood {
			const char* name;
			uint8_t		planks, bark;
		};
		const Wood woods[] = {
				{"pale_oak", QUARTZ, STONE},		{"dark_oak", COLOR_BROWN, COLOR_BROWN}, {"oak", WOOD, PODZOL},
				{"spruce", PODZOL, COLOR_BROWN},	{"birch", SAND, QUARTZ},				{"jungle", DIRT, PODZOL},
				{"acacia", COLOR_ORANGE, STONE},	{"mangrove", COLOR_RED, PODZOL},		{"cherry", TERRACOTTA_WHITE, TERRACOTTA_GRAY},
				{"bamboo", COLOR_YELLOW, COLOR_YELLOW}, {"crimson", CRIMSON_STEM, CRIMSON_STEM}, {"warped", WARPED_STEM, WARPED_STEM},
		};
		// Exact names (without the namespace), then name parts: the first match wins
		const Named exact[] = {
				{"air", NONE}, {"cave_air", NONE}, {"void_air", NONE}, {"glass", NONE}, {"glass_pane", NONE}, {"light", NONE},
				{"structure_void", NONE}, {"barrier", NONE}, {"grass_block", GRASS}, {"podzol", PODZOL}, {"mycelium", COLOR_PURPLE},
				{"sand", SAND}, {"suspicious_sand", SAND}, {"red_sand", COLOR_ORANGE}, {"gravel", STONE}, {"suspicious_gravel", STONE},
				{"clay", CLAY}, {"water", WATER}, {"bubble_column", WATER}, {"lava", FIRE}, {"fire", FIRE}, {"soul_fire", COLOR_LIGHT_BLUE},
				{"bedrock", STONE}, {"obsidian", COLOR_BLACK}, {"crying_obsidian", COLOR_BLACK}, {"netherrack", NETHER},
				{"soul_sand", COLOR_BROWN}, {"soul_soil", COLOR_BROWN}, {"glowstone", SAND}, {"end_stone", SAND},
				{"gold_block", GOLD}, {"raw_gold_block", GOLD}, {"iron_block", METAL}, {"raw_iron_block", RAW_IRON},
				{"raw_copper_block", COLOR_ORANGE}, {"diamond_block", DIAMOND}, {"emerald_block", EMERALD}, {"lapis_block", LAPIS},
				{"redstone_block", FIRE}, {"coal_block", COLOR_BLACK}, {"netherite_block", COLOR_BLACK}, {"ancient_debris", COLOR_BLACK},
				{"granite", DIRT}, {"polished_granite", DIRT}, {"diorite", QUARTZ}, {"polished_diorite", QUARTZ}, {"calcite", TERRACOTTA_WHITE},
				{"terracotta", COLOR_ORANGE}, {"mud", TERRACOTTA_CYAN}, {"packed_mud", DIRT}, {"melon", COLOR_LIGHT_GREEN},
				{"pumpkin", COLOR_ORANGE}, {"carved_pumpkin", COLOR_ORANGE}, {"jack_o_lantern", COLOR_ORANGE}, {"hay_block", COLOR_YELLOW},
				{"sponge", COLOR_YELLOW}, {"wet_sponge", COLOR_YELLOW}, {"tnt", FIRE}, {"jukebox", DIRT}, {"cobweb", WOOL},
				{"slime_block", GRASS}, {"honey_block", COLOR_ORANGE}, {"honeycomb_block", COLOR_ORANGE}, {"bone_block", SAND},
				{"nether_wart_block", COLOR_RED}, {"warped_wart_block", WARPED_WART_BLOCK}, {"crimson_nylium", CRIMSON_NYLIUM},
				{"warped_nylium", WARPED_NYLIUM}, {"shroomlight", COLOR_RED}, {"brown_mushroom_block", DIRT}, {"red_mushroom_block", COLOR_RED},
				{"mushroom_stem", WOOL}, {"magma_block", NETHER}, {"beacon", DIAMOND}, {"target", QUARTZ}, {"lodestone", METAL},
				{"respawn_anchor", COLOR_BLACK}, {"tinted_glass", COLOR_GRAY}, {"dried_kelp_block", COLOR_GREEN}, {"moss_block", COLOR_GREEN},
				{"moss_carpet", COLOR_GREEN}, {"pale_moss_block", COLOR_LIGHT_GRAY}, {"pale_moss_carpet", COLOR_LIGHT_GRAY},
				{"glow_lichen", GLOW_LICHEN}, {"sea_lantern", QUARTZ}, {"prismarine", COLOR_CYAN}, {"amethyst_block", COLOR_PURPLE},
				{"budding_amethyst", COLOR_PURPLE}, {"dripstone_block", TERRACOTTA_BROWN}, {"pointed_dripstone", TERRACOTTA_BROWN},
				{"snow", SNOW}, {"snow_block", SNOW}, {"powder_snow", SNOW}, {"ice", ICE}, {"packed_ice", ICE}, {"blue_ice", ICE},
				{"frosted_ice", ICE}, {"farmland", DIRT}, {"dirt_path", DIRT}, {"rooted_dirt", DIRT}, {"coarse_dirt", DIRT}, {"dirt", DIRT},
				{"cactus", PLANT}, {"sugar_cane", PLANT}, {"lily_pad", PLANT}, {"kelp", WATER}, {"kelp_plant", WATER}, {"seagrass", WATER},
				{"tall_seagrass", WATER}, {"anvil", METAL}, {"chipped_anvil", METAL}, {"damaged_anvil", METAL}, {"cauldron", STONE},
				{"hopper", STONE}, {"iron_door", METAL}, {"iron_trapdoor", METAL}, {"heavy_core", METAL}, {"cake", NONE},
				{"bookshelf", WOOD}, {"crafting_table", WOOD}, {"chest", WOOD}, {"trapped_chest", WOOD}, {"barrel", WOOD},
				{"note_block", WOOD}, {"lectern", WOOD}, {"loom", WOOD}, {"cartography_table", WOOD}, {"fletching_table", WOOD},
				{"smithing_table", WOOD}, {"composter", WOOD}, {"beehive", WOOD}, {"bee_nest", COLOR_YELLOW}, {"enchanting_table", COLOR_RED},
				{"end_portal_frame", COLOR_GREEN}, {"ender_chest", STONE}, {"sculk", COLOR_BLACK}, {"sculk_catalyst", COLOR_BLACK},
				{"sculk_shrieker", COLOR_BLACK}, {"sculk_sensor", COLOR_CYAN}, {"reinforced_deepslate", DEEPSLATE}, {"exposed_copper", TERRACOTTA_LIGHT_GRAY},
				{"weathered_copper", WARPED_STEM}, {"oxidized_copper", WARPED_NYLIUM},
		};
		const Named parts[] = {
				{"glazed_terracotta", NONE}, // Handled with the dyes (their dye color)
				{"glass_pane", NONE},		 {"torch", NONE},		  {"redstone_wire", NONE},		{"rail", NONE},
				{"button", NONE},			 {"lever", NONE},		  {"potted_", NONE},			{"flower_pot", NONE},
				{"tripwire", NONE},			 {"ladder", NONE},		  {"repeater", NONE},			{"comparator", NONE},
				{"head", NONE},				 {"skull", NONE},		  {"iron_bars", NONE},			{"chain", NONE},
				{"lantern", METAL},			 {"deepslate", DEEPSLATE}, {"tuff", TERRACOTTA_GRAY},	{"blackstone", COLOR_BLACK},
				{"basalt", COLOR_BLACK},	 {"nether_brick", NETHER}, {"end_stone_brick", SAND},	{"purpur", COLOR_MAGENTA},
				{"quartz", QUARTZ},			 {"dark_prismarine", DIAMOND}, {"prismarine_brick", DIAMOND}, {"prismarine", COLOR_CYAN},
				{"red_sandstone", COLOR_ORANGE}, {"sandstone", SAND},	{"mud_brick", TERRACOTTA_LIGHT_GRAY}, {"resin", TERRACOTTA_ORANGE},
				{"oxidized_", WARPED_NYLIUM}, {"weathered_", WARPED_STEM}, {"exposed_", TERRACOTTA_LIGHT_GRAY}, {"copper", COLOR_ORANGE},
				{"tube_coral", COLOR_BLUE},	 {"brain_coral", COLOR_PINK}, {"bubble_coral", COLOR_PURPLE}, {"fire_coral", COLOR_RED},
				{"horn_coral", COLOR_YELLOW}, {"dead_", COLOR_GRAY},	 {"leaves", PLANT},			{"sapling", PLANT},
				{"_ore", STONE},			 {"stone", STONE},		  {"cobble", STONE},			{"andesite", STONE},
				{"furnace", STONE},			 {"smoker", STONE},		  {"dispenser", STONE},			{"dropper", STONE},
				{"observer", STONE},		 {"piston", STONE},		  {"crafter", STONE},			{"brick", COLOR_RED},
				{"amethyst", COLOR_PURPLE},	 {"sculk", COLOR_BLACK},
		};

		bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
		bool hasClass(const GameData::BlockProperties& props, const char* name) {
			return std::find(props.classes.begin(), props.classes.end(), name) != props.classes.end();
		}

		uint8_t guess(const GameData& gameData, int stateId) {
			const GameData::BlockProperties& props = gameData.getBlockProperties(stateId);
			std::string						 name  = gameData.getBlockStateName(stateId);
			name = name.substr(0, name.find('['));
			if (name.rfind("minecraft:", 0) == 0) name = name.substr(10);
			for (const Named& n : exact)
				if (name == n.name) return n.color;
			// Dyed blocks: wool, carpets, concrete, stained glass, shulker boxes, beds, banners, candles; terracotta
			static const char* dyedSuffixes[] = {"_wool", "_carpet", "_concrete", "_concrete_powder", "_stained_glass", "_stained_glass_pane",
												 "_shulker_box", "_bed", "_banner", "_wall_banner", "_candle", "_candle_cake", "_terracotta",
												 "_glazed_terracotta"};
			for (size_t i = 0; i < std::size(dyes); i++) {
				std::string prefix = std::string(dyes[i].name) + "_";
				if (name.rfind(prefix, 0) != 0) continue;
				std::string rest = name.substr(prefix.size() - 1);
				if (std::find_if(std::begin(dyedSuffixes), std::end(dyedSuffixes), [&](const char* s) { return rest == s; }) == std::end(dyedSuffixes)) continue;
				if (rest == "_terracotta") return terracottas[i].color;
				if (rest == "_stained_glass_pane") return NONE;
				return dyes[i].color;
			}
			// Wood
			for (const Wood& w : woods) {
				if (name.rfind(w.name, 0) != 0 && name.rfind(std::string("stripped_") + w.name, 0) != 0) continue;
				bool stripped = name.rfind("stripped_", 0) == 0;
				if (has(name, "leaves") || has(name, "sapling") || has(name, "propagule") || has(name, "fungus") || has(name, "roots")) return PLANT;
				if (w.name == std::string("crimson") || w.name == std::string("warped")) {
					bool crimson = w.name[0] == 'c';
					if (has(name, "hyphae")) return crimson ? CRIMSON_HYPHAE : WARPED_HYPHAE;
				}
				if (!stripped && (has(name, "_wood") || has(name, "_hyphae"))) return w.bark;
				if (!stripped && (has(name, "_log") || has(name, "_stem"))) {
					return gameData.getProperty(stateId, "axis") == "y" ? w.planks : w.bark;
				}
				return w.planks;
			}
			for (const Named& n : parts)
				if (has(name, n.name)) return n.color;
			// By what the block is
			const GameData::StateProperties& state = gameData.getStateProperties(stateId);
			if (state.fluid != 0 && state.liquid) return WATER;
			if (hasClass(props, "VegetationBlock") || hasClass(props, "BushBlock") || hasClass(props, "CropBlock") ||
				hasClass(props, "VineBlock") || hasClass(props, "MultifaceBlock"))
				return PLANT;
			if (hasClass(props, "SignBlock") || hasClass(props, "BedBlock")) return WOOD;
			if (state.occludes || state.solid) return STONE;
			return NONE;
		}

		std::mutex											   cacheMutex;
		std::unordered_map<uint64_t, std::vector<uint8_t>> cache; // By GameData::instanceId, per state
	} // namespace

	uint8_t of(const GameData& gameData, int stateId) {
		uint8_t known = gameData.getStateProperties(stateId).mapColor;
		if (known != GameData::StateProperties::MAP_COLOR_UNKNOWN) return known;
		std::lock_guard<std::mutex> lock(cacheMutex);
		std::vector<uint8_t>&		colors = cache[gameData.instanceId()];
		if (colors.empty()) {
			colors.resize(static_cast<size_t>(gameData.getBlockStateCount()));
			for (int id = 0; id < gameData.getBlockStateCount(); id++) colors[static_cast<size_t>(id)] = guess(gameData, id);
		}
		return colors[static_cast<size_t>(stateId)];
	}

	uint8_t ofDye(const char* dye) {
		for (const Named& n : dyes)
			if (std::strcmp(n.name, dye) == 0) return n.color;
		return NONE;
	}
} // namespace MapColors
