#include "Commands.hpp"

#include "commands/CommandSupport.hpp"
#include "network/server.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/advancements/Advancements.hpp"
#include "world/item/Recipes.hpp"

#include <set>

// AdvancementCommands: /advancement grant|revoke <targets> everything | only <advancement> [<criterion>] |
// from|through|until <advancement>. RecipeCommand: /recipe give|take <targets> <recipe>|*
namespace {
	const char* ADVANCEMENT_USAGE = "advancement grant|revoke <targets> everything|only|from|through|until [<advancement>] [<criterion>]";
	const char* RECIPE_USAGE	  = "recipe give|take <targets> <recipe>|*";

	const AdvancementTree& treeOf(Server& server, Player& player) {
		return AdvancementTree::of(player.level() ? player.level()->gameData() : server.getGameData());
	}

	void addDescendants(const AdvancementTree& tree, int index, std::vector<int>& out) {
		out.push_back(index);
		for (int child : tree.all()[index].children) addDescendants(tree, child, out);
	}

	// AdvancementCommands.Mode: which advancements a mode takes from one
	std::vector<int> selection(const AdvancementTree& tree, int index, const std::string& mode) {
		std::vector<int> out;
		if (mode == "until" || mode == "through") {
			std::vector<int> parents;
			for (int p = tree.all()[index].parent; p >= 0; p = tree.all()[p].parent) parents.push_back(p);
			out.insert(out.end(), parents.rbegin(), parents.rend());
		}
		if (mode == "only" || mode == "until") {
			out.push_back(index);
		} else {
			addDescendants(tree, index, out); // from, through
		}
		return out;
	}

	void runAdvancement(Server& server, Player& player, const std::vector<std::string>& args) {
		using namespace Commands;
		if (args.size() < 3 || (args[0] != "grant" && args[0] != "revoke")) {
			usage(server, player, ADVANCEMENT_USAGE);
			return;
		}
		bool				 grant	 = args[0] == "grant";
		std::vector<Player*> targets = playerTargets(server, player, args[1]);
		if (targets.empty()) {
			message(server, player, "No player was found");
			return;
		}
		const AdvancementTree& tree = treeOf(server, player);
		const std::string&	   mode = args[2];
		std::vector<int>	   advancements;
		int					   chosen = -1;
		if (mode == "everything") {
			if (args.size() != 3) return usage(server, player, ADVANCEMENT_USAGE);
			for (size_t i = 0; i < tree.all().size(); i++) advancements.push_back(static_cast<int>(i));
		} else if (mode == "only" || mode == "from" || mode == "through" || mode == "until") {
			if (args.size() < 4 || (args.size() > 4 && mode != "only") || args.size() > 5) return usage(server, player, ADVANCEMENT_USAGE);
			chosen = tree.indexOf(args[3]);
			if (chosen < 0) {
				message(server, player, "Unknown advancement '" + args[3] + "'");
				return;
			}
			advancements = selection(tree, chosen, mode);
		} else {
			return usage(server, player, ADVANCEMENT_USAGE);
		}
		std::string who = targets.size() == 1 ? targets[0]->getPlayerName() : std::to_string(targets.size()) + " players";

		// A single criterion
		if (args.size() == 5) {
			const Advancement& advancement = tree.all()[chosen];
			if (advancement.criterionIndex(args[4]) < 0) {
				message(server, player, "Advancement '" + advancement.id + "' does not contain the criterion '" + args[4] + "'");
				return;
			}
			int changed = 0;
			for (Player* target : targets) changed += grant ? Advancements::award(*target, chosen, args[4]) : Advancements::revoke(*target, chosen, args[4]);
			if (changed == 0) {
				message(server, player, std::string("Couldn't ") + (grant ? "grant" : "revoke") + " criterion '" + args[4] + "' of advancement " + advancement.id +
											(grant ? " to " : " from ") + who + (grant ? " as they already have it" : " as they don't have it"));
				return;
			}
			message(server, player, std::string(grant ? "Granted" : "Revoked") + " criterion '" + args[4] + "' of advancement " + advancement.id + (grant ? " to " : " from ") + who);
			return;
		}

		int changed = 0;
		for (Player* target : targets) {
			for (int index : advancements) {
				bool any = false;
				for (const Advancement::Criterion& criterion : tree.all()[index].criteria) {
					any |= grant ? Advancements::award(*target, index, criterion.name) : Advancements::revoke(*target, index, criterion.name);
				}
				changed += any;
			}
		}
		if (changed == 0) {
			message(server, player, std::string("Couldn't ") + (grant ? "grant " : "revoke ") +
										(advancements.size() == 1 ? "advancement " + tree.all()[advancements[0]].id : std::to_string(advancements.size()) + " advancements") +
										(grant ? " to " : " from ") + who + (grant ? " as they already have them" : " as they don't have them"));
			return;
		}
		message(server, player, std::string(grant ? "Granted " : "Revoked ") +
									(advancements.size() == 1 ? "the advancement " + tree.all()[advancements[0]].id : std::to_string(advancements.size()) + " advancements") +
									(grant ? " to " : " from ") + who);
	}

	void runRecipe(Server& server, Player& player, const std::vector<std::string>& args) {
		using namespace Commands;
		if (args.size() != 3 || (args[0] != "give" && args[0] != "take")) return usage(server, player, RECIPE_USAGE);
		std::vector<Player*> targets = playerTargets(server, player, args[1]);
		if (targets.empty()) {
			message(server, player, "No player was found");
			return;
		}
		Level&					 level = player.level() ? *player.level() : server.getLevel();
		std::vector<std::string> recipes;
		if (args[2] == "*") {
			for (const auto& display : level.recipes().displays()) {
				if (display.recipe) recipes.push_back(display.recipe->id);
			}
		} else {
			std::string id = args[2].find(':') == std::string::npos ? "minecraft:" + args[2] : args[2];
			if (!level.recipes().byId(id)) {
				message(server, player, "Unknown recipe '" + args[2] + "'");
				return;
			}
			recipes.push_back(id);
		}
		int changed = 0;
		for (Player* target : targets) changed += args[0] == "give" ? Advancements::addRecipes(*target, recipes) : Advancements::removeRecipes(*target, recipes);
		std::string who = targets.size() == 1 ? targets[0]->getPlayerName() : std::to_string(targets.size()) + " players";
		if (changed == 0) {
			message(server, player, args[0] == "give" ? "No new recipes were learned" : "No recipes could be forgotten");
			return;
		}
		message(server, player, (args[0] == "give" ? "Unlocked " : "Took ") + std::to_string(changed) + " recipes " + (args[0] == "give" ? "for " : "from ") + who);
	}
} // namespace

namespace Commands {
	void registerAdvancement() {
		commandList().push_back({"advancement", ADVANCEMENT_USAGE, runAdvancement});
		commandList().push_back({"recipe", RECIPE_USAGE, runRecipe});
	}
} // namespace Commands
