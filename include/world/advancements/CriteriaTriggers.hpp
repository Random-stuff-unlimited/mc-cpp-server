#ifndef CRITERIA_TRIGGERS_HPP
#define CRITERIA_TRIGGERS_HPP

#include "world/BlockPos.hpp"
#include "world/Combat.hpp"

#include <string>
#include <vector>

class Actor;
class Level;
class Player;
struct ItemStack;

// CriteriaTriggers: the game's events that advancement criteria listen to, with their conditions checked
namespace CriteriaTriggers {
	void location(Player& player);															  // Every second
	void sleptInBed(Player& player);
	void heroOfTheVillage(Player& player);
	void startedRiding(Player& player);
	void tameAnimal(Player& player, Actor& animal);
	void bredAnimals(Player& player, Actor& parent, Actor& partner, Actor* child);
	void playerKilledEntity(Player& player, Actor& victim, const Combat::DamageSource& source);
	void entityKilledPlayer(Player& player, Actor* killer, const Combat::DamageSource& source);
	void changedDimension(Player& player, const std::string& from, const std::string& to);
	void consumeItem(Player& player, const ItemStack& stack);
	void placedBlock(Player& player, const BlockPos& pos, const ItemStack& stack);
	void itemUsedOnBlock(Player& player, const BlockPos& pos, const ItemStack& stack);
	void recipeCrafted(Player& player, const std::string& recipe, const std::vector<ItemStack>& ingredients);
	void summonedEntity(Player& player, Actor& entity);
	// summoned_entity for the players around a built golem or wither (its box grown by `inflate`)
	void summonedNear(Level& level, Actor& entity, double inflate);
	void filledBucket(Player& player, const ItemStack& stack);
	void enchantedItem(Player& player, const ItemStack& stack, int levels);
	void villagerTrade(Player& player, Actor& villager, const ItemStack& stack);
	void constructBeacon(Player& player, int level);
	void usedTotem(Player& player, const ItemStack& stack);
	void playerInteractedWithEntity(Player& player, const ItemStack& stack, Actor& entity);
	void curedZombieVillager(Player& player, Actor& zombie, Actor& villager);
	void brewedPotion(Player& player, const std::string& potion);
	void lightningStrike(Player& player, Actor& lightning, const std::vector<Actor*>& bystanders);
} // namespace CriteriaTriggers

#endif
