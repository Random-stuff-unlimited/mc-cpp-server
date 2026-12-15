#ifndef WORKSTATION_MENUS_HPP
#define WORKSTATION_MENUS_HPP

#include "world/BlockPos.hpp"
#include "world/inventory/Menu.hpp"

#include <cstdint>
#include <vector>

class PlayerInventory;
struct Recipe;

// The workstations that turn items into others without a recipe book: the stonecutter, the smithing table and the
// grindstone. Their slots, then the player's inventory (27 slots) and hotbar (9)

// StonecutterMenu: one input, a list of the stonecutting recipes it fits (the client shows the same list: the
// stonecutter recipes sent by Update Recipes, filtered by the input), the button clicked picks one (data slot 0: its
// index, -1 for none), the result takes one input
class StonecutterMenu : public Menu {
  public:
	StonecutterMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos);

	ItemStack quickMoveStack(int slot) override;
	bool	  stillValid() override;
	void	  removed() override;
	void	  onTake(Slot& slot, const ItemStack& stack) override;
	// The recipe button clicked (Container Button Click): false if there is no such recipe for the input
	bool	  clickMenuButton(int id) override;
	int		  selectedRecipe() const { return _selected; }
	size_t	  recipeCount() const { return _recipes.size(); }

  protected:
	int dataSlot(int index) const override { return index == 0 ? _selected : 0; }

  private:
	PlayerContainer			   _inventory;
	SimpleContainer			   _input{1};
	ResultContainer			   _result;
	BlockPos				   _pos;
	std::vector<const Recipe*> _recipes;
	int						   _selected   = -1;
	int						   _inputItem  = 0; // The item the list was made for (slotsChanged compares the item only)
	int64_t					   _lastSound  = -1;

	void slotsChanged();
	void setupResult(int index);
};

// SmithingMenu (ItemCombinerMenu): a template, a base and an addition; the smithing recipe they match gives the result
// (an upgrade to netherite keeps the base's components, a trim adds minecraft:trim), taking it uses one of each
class SmithingMenu : public Menu {
  public:
	SmithingMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos);

	ItemStack quickMoveStack(int slot) override;
	bool	  stillValid() override;
	void	  removed() override;
	void	  onTake(Slot& slot, const ItemStack& stack) override;

  private:
	PlayerContainer _inventory;
	SimpleContainer _inputs{3};
	ResultContainer _result;
	BlockPos		_pos;

	void updateResult();
	// findSlotToQuickMoveTo: the input slot the item fits (template, base, addition), -1 if none
	int	 inputSlotFor(const ItemStack& stack) const;
};

// GrindstoneMenu: two damageable or enchanted items; the result has their curses only (two of the same item are
// merged, with their durability plus 5%), taking it gives back some of the enchantments' XP
class GrindstoneMenu : public Menu {
  public:
	GrindstoneMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos);

	ItemStack quickMoveStack(int slot) override;
	bool	  stillValid() override;
	void	  removed() override;
	void	  onTake(Slot& slot, const ItemStack& stack) override;

  private:
	PlayerContainer _inventory;
	SimpleContainer _inputs{2};
	ResultContainer _result;
	BlockPos		_pos;

	void	  updateResult();
	ItemStack computeResult(const ItemStack& top, const ItemStack& bottom) const;
	ItemStack mergeItems(const ItemStack& top, const ItemStack& bottom) const;
	ItemStack removeNonCurses(ItemStack stack) const;
	int		  experienceFrom(const ItemStack& stack) const;
};

// CartographyTableMenu: a filled map and paper (zoom out), a glass pane (lock) or an empty map (copy); the result
// carries minecraft:map_post_processing, applied once taken (Maps::postProcess)
class CartographyTableMenu : public Menu {
  public:
	CartographyTableMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos);

	ItemStack quickMoveStack(int slot) override;
	bool	  stillValid() override;
	void	  removed() override;
	void	  onTake(Slot& slot, const ItemStack& stack) override;

  private:
	PlayerContainer _inventory;
	SimpleContainer _inputs{2};
	ResultContainer _result;
	BlockPos		_pos;
	int64_t			_lastSound = -1;

	void setupResult();
};

// LoomMenu: a banner, a dye and maybe a banner pattern item; the button clicked picks one of the patterns they allow
// (data slot 0: its index, -1 for none), the result is the banner with one more layer (6 at most)
class LoomMenu : public Menu {
  public:
	LoomMenu(Level& level, Player& player, PlayerInventory& inventory, int containerId, const BlockPos& pos);

	ItemStack quickMoveStack(int slot) override;
	bool	  stillValid() override;
	void	  removed() override;
	void	  onTake(Slot& slot, const ItemStack& stack) override;
	bool	  clickMenuButton(int id) override;
	int		  selectedPattern() const { return _selected; }
	// getSelectablePatterns: the minecraft:banner_pattern ids a pattern item (or none) allows, in the tag's order
	std::vector<int> selectablePatterns(const ItemStack& patternItem) const;

  protected:
	int dataSlot(int index) const override { return index == 0 ? _selected : 0; }

  private:
	PlayerContainer	 _inventory;
	SimpleContainer	 _inputs{3};
	ResultContainer	 _result;
	BlockPos		 _pos;
	std::vector<int> _patterns;
	int				 _selected	= -1;
	int64_t			 _lastSound = -1;

	void slotsChanged();
	void setupResult(int pattern);
	bool isBanner(const ItemStack& stack) const;
	int	 dyeColor(const ItemStack& stack) const; // DyeColor id of a dye item, -1 if it isn't one
	bool isPatternItem(const ItemStack& stack) const;
};

namespace Menus {
	void openLoom(Player& player, Level& level, const BlockPos& pos);
	void openCartographyTable(Player& player, Level& level, const BlockPos& pos);
	void openStonecutter(Player& player, Level& level, const BlockPos& pos);
	void openSmithing(Player& player, Level& level, const BlockPos& pos);
	void openGrindstone(Player& player, Level& level, const BlockPos& pos);
} // namespace Menus

#endif
