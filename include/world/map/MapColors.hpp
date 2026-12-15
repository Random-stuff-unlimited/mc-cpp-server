#ifndef MAP_COLORS_HPP
#define MAP_COLORS_HPP

#include <cstdint>

class GameData;

// MapColor: the color of a block state on a map, and the shades of a pixel (MapColor.Brightness)
namespace MapColors {
	// MapColor ids (MapColor.id)
	enum : uint8_t {
		NONE = 0, GRASS, SAND, WOOL, FIRE, ICE, METAL, PLANT, SNOW, CLAY, DIRT, STONE, WATER, WOOD, QUARTZ, COLOR_ORANGE,
		COLOR_MAGENTA, COLOR_LIGHT_BLUE, COLOR_YELLOW, COLOR_LIGHT_GREEN, COLOR_PINK, COLOR_GRAY, COLOR_LIGHT_GRAY, COLOR_CYAN,
		COLOR_PURPLE, COLOR_BLUE, COLOR_BROWN, COLOR_GREEN, COLOR_RED, COLOR_BLACK, GOLD, DIAMOND, LAPIS, EMERALD, PODZOL,
		NETHER, TERRACOTTA_WHITE, TERRACOTTA_ORANGE, TERRACOTTA_MAGENTA, TERRACOTTA_LIGHT_BLUE, TERRACOTTA_YELLOW,
		TERRACOTTA_LIGHT_GREEN, TERRACOTTA_PINK, TERRACOTTA_GRAY, TERRACOTTA_LIGHT_GRAY, TERRACOTTA_CYAN, TERRACOTTA_PURPLE,
		TERRACOTTA_BLUE, TERRACOTTA_BROWN, TERRACOTTA_GREEN, TERRACOTTA_RED, TERRACOTTA_BLACK, CRIMSON_NYLIUM, CRIMSON_STEM,
		CRIMSON_HYPHAE, WARPED_NYLIUM, WARPED_STEM, WARPED_HYPHAE, WARPED_WART_BLOCK, DEEPSLATE, RAW_IRON, GLOW_LICHEN
	};
	// MapColor.Brightness, in the order of their ids
	enum class Brightness : uint8_t { Low = 0, Normal = 1, High = 2, Lowest = 3 };

	// BlockState.getMapColor: from the game data ("map_color") when it has it, else guessed from the block's name, its
	// wood or dye color and its classes (game data extracted before map colors were)
	uint8_t of(const GameData& gameData, int stateId);
	// MapColor.getPackedId: what a map pixel holds
	inline uint8_t packed(uint8_t color, Brightness brightness) { return static_cast<uint8_t>(color << 2 | static_cast<uint8_t>(brightness)); }
	// DyeColor.getMapColor by the dye's name ("light_blue"), NONE if it isn't one
	uint8_t ofDye(const char* dye);
} // namespace MapColors

#endif
