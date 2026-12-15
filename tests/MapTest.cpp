#include "LevelFixture.hpp"
#include "Test.hpp"
#include "player.hpp"
#include "world/inventory/Menu.hpp"
#include "world/inventory/WorkstationMenus.hpp"
#include "world/item/Components.hpp"
#include "world/item/ItemUse.hpp"
#include "world/map/MapColors.hpp"
#include "world/map/Maps.hpp"

namespace {
	std::shared_ptr<Player> mapPlayer(LevelFixture& f) {
		auto player = std::make_shared<Player>("Alex", PlayerState::Play, -1, f.server);
		player->setPosition(0.5, LevelFixture::SURFACE + 1, 0.5);
		player->setGameMode(GameMode::Survival);
		f.addPlayer(player);
		return player;
	}
} // namespace

// The color of blocks on a map (game data "map_color", else guessed)
TEST(map_colors) {
	LevelFixture f;
	auto		 color = [&](const char* state) { return MapColors::of(f.data, f.data.getBlockStateFromName(state)); };
	CHECK_EQ(color("minecraft:air"), MapColors::NONE);
	CHECK_EQ(color("minecraft:grass_block[snowy=false]"), MapColors::GRASS);
	CHECK_EQ(color("minecraft:water[level=0]"), MapColors::WATER);
	CHECK_EQ(color("minecraft:stone"), MapColors::STONE);
	CHECK_EQ(color("minecraft:red_wool"), MapColors::COLOR_RED);
	CHECK_EQ(color("minecraft:red_sandstone"), MapColors::COLOR_ORANGE);
	CHECK_EQ(color("minecraft:white_terracotta"), MapColors::TERRACOTTA_WHITE);
	CHECK_EQ(color("minecraft:spruce_planks"), MapColors::PODZOL);
	CHECK_EQ(color("minecraft:oak_log[axis=y]"), MapColors::WOOD);
	CHECK_EQ(color("minecraft:oak_log[axis=x]"), MapColors::PODZOL);
	CHECK_EQ(color("minecraft:deepslate[axis=y]"), MapColors::DEEPSLATE);
	CHECK_EQ(MapColors::packed(MapColors::GRASS, MapColors::Brightness::High), 6);
}

// An empty map used: a filled map centered on the grid square of the player, drawn while held, with the player's marker;
// sent to the client
TEST(map_filled_and_drawn) {
	LevelFixture f;
	auto		 player = mapPlayer(f);
	f.set(0, LevelFixture::SURFACE, 0, "minecraft:red_wool");
	player->inventory().set(player->handSlot(0), ItemStack(f.item("minecraft:map"), 2));
	CHECK(ItemUse::useItem(*f.level, *player, 0) == ItemUse::Result::Success);
	CHECK_EQ(player->inventory().get(player->handSlot(0)).item, f.item("minecraft:map")); // One empty map left
	ItemStack filled;
	for (int slot = 9; slot < PlayerInventory::SIZE; slot++) {
		if (player->inventory().get(slot).item == f.item("minecraft:filled_map")) filled = player->inventory().get(slot);
	}
	std::optional<int> id = Maps::mapId(f.data, filled);
	CHECK(id.has_value());
	MapData* map = Maps::data(*f.level, filled);
	CHECK(map);
	if (!map) return;
	CHECK_EQ(map->centerX, 0);
	CHECK_EQ(map->centerZ, 0);
	CHECK(map->dimension == f.level->dimensionName());
	// Held: each tick draws a column in 16
	player->inventory().set(player->handSlot(0), filled);
	for (int tick = 0; tick < 17; tick++) Maps::tickPlayer(*player, *f.level);
	uint8_t center = map->colors[64 + 64 * MapData::SIZE];
	CHECK_EQ(center >> 2, MapColors::COLOR_RED);
	CHECK(map->decorations.count("Alex"));
	CHECK_EQ(map->decorations["Alex"].type, f.data.getStaticId("minecraft:map_decoration_type", "minecraft:player"));
}

// The cartography table: paper zooms out, a glass pane locks (a new map, a copy of the pixels), an empty map copies
TEST(map_cartography_table) {
	LevelFixture f;
	auto		 player = mapPlayer(f);
	f.set(1, LevelFixture::SURFACE + 1, 0, "minecraft:cartography_table");
	ItemStack filled = Maps::create(*f.level, 0, 0, 0, true, false);
	MapData*  map	 = Maps::data(*f.level, filled);
	CHECK(map);
	if (!map) return;
	map->colors[5] = 42;
	int original   = map->id;
	Menus::openCartographyTable(*player, *f.level, {1, LevelFixture::SURFACE + 1, 0});
	auto* menu = dynamic_cast<CartographyTableMenu*>(&Menus::current(*player, *f.level));
	CHECK(menu);
	if (!menu) return;
	player->inventory().set(PlayerInventory::HOTBAR + 0, filled);
	player->inventory().set(PlayerInventory::HOTBAR + 1, ItemStack(f.item("minecraft:glass_pane"), 1));
	menu->clicked(30, 0, ClickType::QuickMove);
	menu->clicked(31, 0, ClickType::QuickMove);
	CHECK(menu->slots()[0].hasItem() && menu->slots()[1].hasItem());
	CHECK(menu->slots()[2].item().item == f.item("minecraft:filled_map"));
	menu->clicked(2, 0, ClickType::QuickMove);
	CHECK(!menu->slots()[0].hasItem() && !menu->slots()[1].hasItem());
	ItemStack locked;
	for (int slot = 9; slot < PlayerInventory::SIZE; slot++) {
		if (player->inventory().get(slot).item == f.item("minecraft:filled_map")) locked = player->inventory().get(slot);
	}
	MapData* lockedMap = Maps::data(*f.level, locked);
	CHECK(lockedMap && lockedMap->id != original);
	CHECK(lockedMap && lockedMap->locked && lockedMap->colors[5] == 42);
	CHECK(!Components::get(locked, f.data, "minecraft:map_post_processing"));

	// Paper: twice the scale, recentered
	ItemStack zoomed = Maps::create(*f.level, 0, 0, 0, true, false);
	Components::set(zoomed, f.data, "minecraft:map_post_processing", std::vector<uint8_t>{1});
	Maps::postProcess(*f.level, zoomed);
	MapData* zoomedMap = Maps::data(*f.level, zoomed);
	CHECK(zoomedMap && zoomedMap->scale == 1 && zoomedMap->centerX == 64 && zoomedMap->centerZ == 64);
}
