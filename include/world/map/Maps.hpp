#ifndef MAPS_HPP
#define MAPS_HPP

#include "world/item/ItemStack.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class GameData;
class Level;
class Player;

// MapDecoration: a marker on a map (a player, a banner...): its minecraft:map_decoration_type id, where on the map
// (-128..127, twice the pixel), its rotation (0-15) and its name (a text component as network NBT, empty if none)
struct MapDecoration {
	int					 type = 0;
	int8_t				 x = 0, z = 0, rot = 0;
	std::vector<uint8_t> name;
	bool				 operator==(const MapDecoration& other) const { return type == other.type && x == other.x && z == other.z && rot == other.rot && name == other.name; }
};

// MapItemSavedData: what a filled map shows (128x128 pixels of MapColors::packed), where, and who carries it
struct MapData {
	static constexpr int SIZE = 128;

	int								 id		 = 0;
	int								 centerX = 0, centerZ = 0;
	int8_t							 scale = 0; // 0-4: a pixel is 2^scale blocks
	bool							 trackingPosition = true, unlimitedTracking = false, locked = false;
	std::string						 dimension = "minecraft:overworld";
	std::array<uint8_t, SIZE * SIZE> colors{};
	std::map<std::string, MapDecoration> decorations;
	bool							 dirty = true; // To save

	// MapItemSavedData.HoldingPlayer: a player who has the map, and what it hasn't been sent yet
	struct Holder {
		std::weak_ptr<Player> player;
		int					  step = 0, tick = 0;
		bool				  dirtyData = true, dirtyDecorations = true;
		int					  minDirtyX = 0, minDirtyZ = 0, maxDirtyX = SIZE - 1, maxDirtyZ = SIZE - 1;
	};
	std::vector<Holder> holders;

	// MapItemSavedData.createFresh: centered on the map grid square of this scale that holds x, z
	static void center(int x, int z, int scale, int& centerX, int& centerZ);
	// updateColor: false if the pixel already had that color
	bool		updateColor(int x, int z, uint8_t color);
	Holder&		holder(Player& player);
	// addDecoration: the marker for `key` at world x, z (rotation in degrees); off the map, a player's marker becomes
	// player_off_map / player_off_limits at the edge, anything else goes away
	void		addDecoration(Level* level, const std::string& type, const std::string& key, double worldX, double worldZ, double rotation,
							  std::vector<uint8_t> name = {});
	void		removeDecoration(const std::string& key);
	// HoldingPlayer.nextUpdatePacket: the Map Item Data packet (without its id) if the player has something to learn
	std::optional<std::vector<uint8_t>> nextUpdate(Holder& holder);

  private:
	void setColorsDirty(int x, int z);
	void setDecorationsDirty();
};

// The maps of the server (the data/ folder of the world: map_<id>.json, idcounts.json)
class MapStorage {
  public:
	void	 setDirectory(const std::filesystem::path& directory) { _directory = directory; }
	MapData* get(int id);
	// A new map with the next free id (MapItem.create's getFreeMapId)
	MapData& create();
	void	 save();

  private:
	std::filesystem::path					 _directory;
	std::map<int, std::unique_ptr<MapData>> _maps;
	std::optional<int>						 _lastId; // idcounts.json "map", read on first use
	bool									 _idsDirty = false;

	int lastId();
};

// MapItem, EmptyMapItem and the cartography table's post processing
namespace Maps {
	// The minecraft:map_id of a stack, if it has one
	std::optional<int> mapId(const GameData& gameData, const ItemStack& stack);
	void			   setMapId(ItemStack& stack, const GameData& gameData, int id);
	MapData*		   data(Level& level, const ItemStack& stack);
	// MapItem.create: a filled map of a new map centered around x, z
	ItemStack create(Level& level, int x, int z, int scale, bool trackingPosition, bool unlimitedTracking);
	// MapItem.update: draws the map around the player holding it
	void	  update(Level& level, Player& player, MapData& map);
	// MapItem.onCraftedPostProcess: a minecraft:map_post_processing (0 lock, 1 scale) applied, giving a new map
	void	  postProcess(Level& level, ItemStack& stack);
	// Each tick for a player (Item.inventoryTick of the maps in the inventory, ServerPlayer.synchronizeSpecialItemUpdates)
	void	  tickPlayer(Player& player, Level& level);
} // namespace Maps

#endif
