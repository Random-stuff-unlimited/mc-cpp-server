#include "LevelFixture.hpp"
#include "Test.hpp"
#include "player.hpp"
#include "world/advancements/Advancements.hpp"
#include "world/inventory/Menu.hpp"

#include <filesystem>
#include <fstream>

namespace {
	std::shared_ptr<Player> advancementPlayer(LevelFixture& f) {
		auto player = std::make_shared<Player>("Alex", PlayerState::Play, -1, f.server);
		player->setPosition(0.5, LevelFixture::SURFACE + 1, 0.5);
		player->setGameMode(GameMode::Survival);
		f.addPlayer(player);
		return player;
	}
	bool done(LevelFixture& f, Player& player, const char* id) {
		const AdvancementTree& tree	 = AdvancementTree::of(f.data);
		int					   index = tree.indexOf(id);
		return index >= 0 && Advancements::isDone(tree.all()[index], index, player.advancementState());
	}
} // namespace

// The advancements of the game data: trees with their roots, laid out (TreeNodePosition) from x 0
TEST(advancement_tree_loaded) {
	LevelFixture		   f;
	const AdvancementTree& tree = AdvancementTree::of(f.data);
	CHECK(tree.all().size() > 1000);
	int root  = tree.indexOf("minecraft:story/root");
	int stone = tree.indexOf("minecraft:story/mine_stone");
	CHECK(root >= 0 && stone >= 0);
	if (root < 0 || stone < 0) return;
	CHECK_EQ(tree.all()[stone].parent, root);
	CHECK_EQ(tree.all()[stone].root, root);
	CHECK(tree.all()[root].display && tree.all()[root].display->x == 0.0F);
	CHECK(tree.all()[stone].display && tree.all()[stone].display->x == 1.0F);
	// Every displayed advancement at a place of its own in its tree
	std::set<std::tuple<int, float, float>> places;
	for (const Advancement& advancement : tree.all()) {
		if (!advancement.display) continue;
		CHECK(advancement.display->y >= 0.0F);
		CHECK(places.insert({advancement.root, advancement.display->x, advancement.display->y}).second);
	}
}

// Picking up a crafting table: story/root done, and the recipes it unlocks known; saved and read back
TEST(advancement_inventory_changed) {
	LevelFixture f;
	auto		 player = advancementPlayer(f);
	Menu&		 menu	= Menus::inventory(*player, *f.level);
	menu.broadcastChanges();
	player->inventory().set(PlayerInventory::HOTBAR, ItemStack(f.item("minecraft:crafting_table"), 1));
	menu.broadcastChanges();
	CHECK(done(f, *player, "minecraft:story/root"));
	CHECK(!done(f, *player, "minecraft:story/mine_stone"));
	// Stone: mine_stone, and the stone slab recipe (recipes/building_blocks/stone_slab)
	player->inventory().set(PlayerInventory::HOTBAR + 1, ItemStack(f.item("minecraft:cobblestone"), 3));
	menu.broadcastChanges();
	CHECK(done(f, *player, "minecraft:story/mine_stone"));
	CHECK(player->advancementState().recipes.count("minecraft:stone_pickaxe"));
	CHECK(done(f, *player, "minecraft:recipes/tools/stone_pickaxe"));
	Advancements::flush(*player);
	CHECK(player->advancementState().visible.count(AdvancementTree::of(f.data).indexOf("minecraft:story/root")));

	auto file = std::filesystem::temp_directory_path() / "mc-cpp-server-advancements-test.json";
	{
		std::ofstream out(file);
		out << Advancements::toJson(*player, f.data);
	}
	auto other = advancementPlayer(f);
	Advancements::load(*other, f.data, file);
	CHECK(done(f, *other, "minecraft:story/root"));
	CHECK(done(f, *other, "minecraft:story/mine_stone"));
	CHECK(!done(f, *other, "minecraft:story/smelt_iron"));
	std::filesystem::remove(file);
}

// /advancement-like grants: a criterion at a time, the advancement done with all its requirements; revoking undoes it
TEST(advancement_award_and_revoke) {
	LevelFixture		   f;
	auto				   player = advancementPlayer(f);
	const AdvancementTree& tree	  = AdvancementTree::of(f.data);
	int					   kill	  = tree.indexOf("minecraft:adventure/kill_all_mobs");
	CHECK(kill >= 0);
	if (kill < 0) return;
	int xp = player->getXpTotal();
	for (size_t i = 0; i + 1 < tree.all()[kill].criteria.size(); i++) Advancements::award(*player, kill, tree.all()[kill].criteria[i].name);
	CHECK(!done(f, *player, "minecraft:adventure/kill_all_mobs"));
	CHECK(Advancements::award(*player, kill, tree.all()[kill].criteria.back().name));
	CHECK(done(f, *player, "minecraft:adventure/kill_all_mobs"));
	CHECK(player->getXpTotal() > xp); // Its reward: 100 experience
	CHECK(!Advancements::award(*player, kill, tree.all()[kill].criteria.back().name));
	CHECK(Advancements::revoke(*player, kill, tree.all()[kill].criteria.back().name));
	CHECK(!done(f, *player, "minecraft:adventure/kill_all_mobs"));
}
