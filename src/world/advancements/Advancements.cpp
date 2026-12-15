#include "world/advancements/Advancements.hpp"

#include "PacketIds.hpp"
#include "data/GameData.hpp"
#include "logger.hpp"
#include "network/TextComponent.hpp"
#include "network/buffer.hpp"
#include "network/packet.hpp"
#include "network/server.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/Xp.hpp"
#include "world/advancements/Predicates.hpp"
#include "world/item/Recipes.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>

namespace {
	constexpr int DATA_VERSION = 4556; // 1.21.10

	const GameData& gameDataOf(const Player& player) { return player.level() ? player.level()->gameData() : player.server().getGameData(); }

	int64_t nowMillis() {
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}

	// PlayerAdvancements' date format, "yyyy-MM-dd HH:mm:ss Z" (local time)
	std::string formatDate(int64_t millis) {
		std::time_t seconds = static_cast<std::time_t>(millis / 1000);
		std::tm		local{};
		localtime_r(&seconds, &local);
		char text[64];
		std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S %z", &local);
		return text;
	}

	int64_t parseDate(const std::string& text) {
		std::tm			   parsed{};
		std::istringstream in(text);
		in >> std::get_time(&parsed, "%Y-%m-%d %H:%M:%S");
		if (in.fail()) return nowMillis();
		int offset = 0; // "+0100"
		std::string zone;
		in >> zone;
		if (zone.size() == 5 && (zone[0] == '+' || zone[0] == '-')) {
			int hours = std::atoi(zone.substr(1, 2).c_str()), minutes = std::atoi(zone.substr(3, 2).c_str());
			offset	  = (zone[0] == '-' ? -1 : 1) * (hours * 3600 + minutes * 60);
		}
		return (static_cast<int64_t>(timegm(&parsed)) - offset) * 1000;
	}

	// TreeNodePosition: the positions of a tree's advancements on the client's screen (Walker's algorithm). Nodes
	// without a display are skipped, their children taking their place
	class TreeNodePosition {
	  public:
		TreeNodePosition(std::vector<Advancement>& all, int node, TreeNodePosition* parent, TreeNodePosition* previousSibling, int childIndex, int depth)
			: _all(all), _node(node), _parent(parent), _previousSibling(previousSibling), _childIndex(childIndex), _ancestor(this),
			  _x(static_cast<float>(depth)) {
			TreeNodePosition* previous = nullptr;
			for (int child : all[node].children) previous = addChild(child, previous);
		}

		static void run(std::vector<Advancement>& all, int root) {
			TreeNodePosition position(all, root, nullptr, nullptr, 1, 0);
			position.firstWalk();
			float minY = position.secondWalk(0.0F, 0, position._y);
			if (minY < 0.0F) position.thirdWalk(-minY);
			position.finalizePosition();
		}

	  private:
		std::vector<Advancement>&					   _all;
		int											   _node;
		TreeNodePosition*							   _parent;
		TreeNodePosition*							   _previousSibling;
		int											   _childIndex;
		std::vector<std::unique_ptr<TreeNodePosition>> _children;
		TreeNodePosition*							   _ancestor;
		TreeNodePosition*							   _thread = nullptr;
		float										   _x, _y = -1.0F, _mod = 0.0F, _change = 0.0F, _shift = 0.0F;

		TreeNodePosition* addChild(int node, TreeNodePosition* previous) {
			if (_all[node].display) {
				_children.push_back(std::make_unique<TreeNodePosition>(_all, node, this, previous, static_cast<int>(_children.size()) + 1, static_cast<int>(_x) + 1));
				return _children.back().get();
			}
			for (int child : _all[node].children) previous = addChild(child, previous);
			return previous;
		}

		void firstWalk() {
			if (_children.empty()) {
				_y = _previousSibling ? _previousSibling->_y + 1.0F : 0.0F;
				return;
			}
			TreeNodePosition* defaultAncestor = nullptr;
			for (auto& child : _children) {
				child->firstWalk();
				defaultAncestor = child->apportion(defaultAncestor ? defaultAncestor : child.get());
			}
			executeShifts();
			float middle = (_children.front()->_y + _children.back()->_y) / 2.0F;
			if (_previousSibling) {
				_y	 = _previousSibling->_y + 1.0F;
				_mod = _y - middle;
			} else {
				_y = middle;
			}
		}

		float secondWalk(float offsetY, int depth, float minY) {
			_y += offsetY;
			_x = static_cast<float>(depth);
			if (_y < minY) minY = _y;
			for (auto& child : _children) minY = child->secondWalk(offsetY + _mod, depth + 1, minY);
			return minY;
		}

		void thirdWalk(float y) {
			_y += y;
			for (auto& child : _children) child->thirdWalk(y);
		}

		void executeShifts() {
			float shift = 0.0F, change = 0.0F;
			for (int i = static_cast<int>(_children.size()) - 1; i >= 0; i--) {
				TreeNodePosition& child = *_children[i];
				child._y += shift;
				child._mod += shift;
				change += child._change;
				shift += child._shift + change;
			}
		}

		TreeNodePosition* previousOrThread() const {
			if (_thread) return _thread;
			return _children.empty() ? nullptr : _children.front().get();
		}
		TreeNodePosition* nextOrThread() const {
			if (_thread) return _thread;
			return _children.empty() ? nullptr : _children.back().get();
		}

		TreeNodePosition* apportion(TreeNodePosition* defaultAncestor) {
			if (!_previousSibling) return defaultAncestor;
			TreeNodePosition* insideRight  = this;
			TreeNodePosition* outsideRight = this;
			TreeNodePosition* insideLeft   = _previousSibling;
			TreeNodePosition* outsideLeft  = _parent->_children.front().get();
			float			  sumInsideRight = _mod, sumOutsideRight = _mod, sumInsideLeft = insideLeft->_mod, sumOutsideLeft = outsideLeft->_mod;
			while (insideLeft->nextOrThread() && insideRight->previousOrThread()) {
				insideLeft			   = insideLeft->nextOrThread();
				insideRight			   = insideRight->previousOrThread();
				outsideLeft			   = outsideLeft->previousOrThread();
				outsideRight		   = outsideRight->nextOrThread();
				outsideRight->_ancestor = this;
				float shift			   = insideLeft->_y + sumInsideLeft - (insideRight->_y + sumInsideRight) + 1.0F;
				if (shift > 0.0F) {
					insideLeft->getAncestor(this, defaultAncestor)->moveSubtree(this, shift);
					sumInsideRight += shift;
					sumOutsideRight += shift;
				}
				sumInsideLeft += insideLeft->_mod;
				sumInsideRight += insideRight->_mod;
				sumOutsideLeft += outsideLeft->_mod;
				sumOutsideRight += outsideRight->_mod;
			}
			if (insideLeft->nextOrThread() && !outsideRight->nextOrThread()) {
				outsideRight->_thread = insideLeft->nextOrThread();
				outsideRight->_mod += sumInsideLeft - sumOutsideRight;
			} else {
				if (insideRight->previousOrThread() && !outsideLeft->previousOrThread()) {
					outsideLeft->_thread = insideRight->previousOrThread();
					outsideLeft->_mod += sumInsideRight - sumOutsideLeft;
				}
				defaultAncestor = this;
			}
			return defaultAncestor;
		}

		void moveSubtree(TreeNodePosition* node, float shift) {
			float subtrees = static_cast<float>(node->_childIndex - _childIndex);
			if (subtrees != 0.0F) {
				node->_change -= shift / subtrees;
				_change += shift / subtrees;
			}
			node->_shift += shift;
			node->_y += shift;
			node->_mod += shift;
		}

		TreeNodePosition* getAncestor(TreeNodePosition* other, TreeNodePosition* defaultAncestor) {
			if (_ancestor && other->_parent) {
				for (auto& sibling : other->_parent->_children) {
					if (sibling.get() == _ancestor) return _ancestor;
				}
			}
			return defaultAncestor;
		}

		void finalizePosition() {
			if (_all[_node].display) {
				_all[_node].display->x = _x;
				_all[_node].display->y = _y;
			}
			for (auto& child : _children) child->finalizePosition();
		}
	};

	// AdvancementVisibilityEvaluator: shown when done, when something under it is, or up to two levels under a done
	// one (unless hidden, or without display, in between)
	enum class Visibility { Show, Hide, NoChange };

	Visibility ruleOf(const Advancement& advancement, bool done) {
		if (!advancement.display) return Visibility::Hide;
		if (done) return Visibility::Show;
		return advancement.display->hidden ? Visibility::Hide : Visibility::NoChange;
	}

	bool evaluateVisibility(const std::vector<Advancement>& all, int node, std::vector<Visibility>& stack, const AdvancementState& state,
							const std::function<void(int, bool)>& output) {
		bool done	 = Advancements::isDone(all[node], node, state);
		bool subtree = done;
		stack.push_back(ruleOf(all[node], done));
		for (int child : all[node].children) subtree |= evaluateVisibility(all, child, stack, state, output);
		bool visible = subtree;
		if (!visible) {
			for (int i = 0; i <= 2; i++) {
				Visibility rule = stack[stack.size() - 1 - i];
				if (rule == Visibility::Show) {
					visible = true;
					break;
				}
				if (rule == Visibility::Hide) break;
			}
		}
		stack.pop_back();
		output(node, visible);
		return subtree;
	}

	void writeComponent(Buffer& buf, const nlohmann::json& component) {
		if (!TextComponent::writeJson(buf, component.dump())) TextComponent::writeText(buf, "");
	}

	// The chat line of an advancement done: "<player> has made the advancement [title]", the title's hover showing
	// its description (Advancement.name)
	nlohmann::json chatMessage(const Advancement& advancement, const std::string& playerName) {
		const Advancement::Display& display = *advancement.display;
		static const char* const	KEYS[]	= {"chat.type.advancement.task", "chat.type.advancement.challenge", "chat.type.advancement.goal"};
		std::string					color	= display.frame == 1 ? "dark_purple" : "green";
		nlohmann::json				hover	= nlohmann::json{{"text", ""}, {"extra", {display.title, "\n", display.description}}, {"color", color}};
		nlohmann::json name = {{"translate", "chat.square_brackets"}, {"with", {display.title}}, {"color", color}, {"hover_event", {{"action", "show_text"}, {"value", hover}}}};
		return {{"translate", KEYS[std::clamp(display.frame, 0, 2)]}, {"with", {{{"text", playerName}}, name}}};
	}
} // namespace

// ===== Predicates =====

IntBounds IntBounds::parse(const nlohmann::json& value) {
	IntBounds bounds;
	if (value.is_number()) {
		bounds.min = bounds.max = value.get<double>();
	} else if (value.is_object()) {
		if (value.contains("min")) bounds.min = value["min"].get<double>();
		if (value.contains("max")) bounds.max = value["max"].get<double>();
	}
	return bounds;
}

std::vector<int> holderSet(const GameData& gameData, const std::string& registry, const nlohmann::json& value) {
	std::vector<int> ids;
	auto			 add = [&](const std::string& entry) {
		if (!entry.empty() && entry[0] == '#') {
			std::string tag = entry.substr(1);
			for (const GameData::RegistryTags& tags : gameData.getTags()) {
				if (tags.registry != registry) continue;
				for (const auto& [name, entries] : tags.tags) {
					if (name == tag) ids.insert(ids.end(), entries.begin(), entries.end());
				}
			}
		} else {
			int id = gameData.getStaticId(registry, entry);
			if (id >= 0) ids.push_back(id);
		}
	};
	if (value.is_string()) {
		add(value.get<std::string>());
	} else if (value.is_array()) {
		for (const auto& entry : value) {
			if (entry.is_string()) add(entry.get<std::string>());
		}
	}
	std::sort(ids.begin(), ids.end());
	ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
	return ids;
}

ItemPredicate ItemPredicate::parse(const GameData& gameData, const nlohmann::json& value) {
	ItemPredicate predicate;
	if (!value.is_object()) return predicate;
	if (value.contains("items")) {
		predicate.anyItem = false;
		predicate.items	  = holderSet(gameData, "minecraft:item", value["items"]);
	}
	if (value.contains("count")) predicate.count = IntBounds::parse(value["count"]);
	if (value.contains("components")) predicate.components = value["components"];
	if (value.contains("predicates")) predicate.predicates = value["predicates"];
	// Components and sub-predicates aren't compared yet
	predicate.supported = predicate.components.is_null() && predicate.predicates.is_null();
	return predicate;
}

bool ItemPredicate::matches(const GameData&, const ItemStack& stack) const {
	if (!supported || stack.isEmpty()) return false;
	if (!anyItem && !std::binary_search(items.begin(), items.end(), stack.item)) return false;
	return count.matches(stack.count);
}

// ===== The tree =====

int Advancement::criterionIndex(const std::string& name) const {
	for (size_t i = 0; i < criteria.size(); i++) {
		if (criteria[i].name == name) return static_cast<int>(i);
	}
	return -1;
}

const AdvancementTree& AdvancementTree::of(const GameData& gameData) {
	static std::mutex											   mutex;
	static std::unordered_map<uint64_t, std::unique_ptr<AdvancementTree>> trees;
	std::lock_guard<std::mutex>									   lock(mutex);
	std::unique_ptr<AdvancementTree>&							   tree = trees[gameData.instanceId()];
	if (!tree) {
		tree = std::make_unique<AdvancementTree>();
		std::ifstream in(gameData.getDirectory() / "advancements.json");
		if (in) {
			try {
				tree->load(nlohmann::json::parse(in), gameData);
			} catch (const std::exception& e) {
				g_logger->logGameInfo(ERROR, std::string("Couldn't read advancements.json: ") + e.what(), "Advancements");
			}
		}
	}
	return *tree;
}

void AdvancementTree::load(const nlohmann::json& data, const GameData& gameData) {
	for (const auto& [id, json] : data.items()) {
		Advancement advancement;
		advancement.id = id;
		if (json.contains("display")) {
			const nlohmann::json& d = json["display"];
			Advancement::Display  display;
			display.title		= d.value("title", nlohmann::json(""));
			display.description = d.value("description", nlohmann::json(""));
			if (d.contains("icon")) {
				int item	 = gameData.getStaticId("minecraft:item", d["icon"].value("id", std::string("minecraft:air")));
				display.icon = ItemStack(std::max(item, 0), d["icon"].value("count", 1));
			}
			std::string frame	 = d.value("frame", std::string("task"));
			display.frame		 = frame == "challenge" ? 1 : frame == "goal" ? 2 : 0;
			display.background	 = d.value("background", std::string());
			display.showToast	 = d.value("show_toast", true);
			display.announceChat = d.value("announce_to_chat", true);
			display.hidden		 = d.value("hidden", false);
			advancement.display	 = display;
		}
		if (json.contains("criteria")) {
			for (const auto& [name, criterion] : json["criteria"].items()) {
				advancement.criteria.push_back({name, criterion.value("trigger", std::string()), criterion.value("conditions", nlohmann::json::object())});
			}
		}
		if (json.contains("requirements")) {
			advancement.requirements = json["requirements"].get<std::vector<std::vector<std::string>>>();
		} else {
			for (const auto& criterion : advancement.criteria) advancement.requirements.push_back({criterion.name}); // AdvancementRequirements.allOf
		}
		advancement.sendsTelemetry = json.value("sends_telemetry_event", false);
		if (json.contains("rewards")) {
			advancement.experience = json["rewards"].value("experience", 0);
			if (json["rewards"].contains("recipes")) advancement.recipes = json["rewards"]["recipes"].get<std::vector<std::string>>();
		}
		_byId[id] = static_cast<int>(_advancements.size());
		_advancements.push_back(std::move(advancement));
	}
	// The trees: parents, children (in id order), roots
	for (size_t i = 0; i < _advancements.size(); i++) {
		const nlohmann::json& json = data[_advancements[i].id];
		if (json.contains("parent")) {
			int parent = indexOf(json["parent"].get<std::string>());
			if (parent >= 0) {
				_advancements[i].parent = parent;
				_advancements[parent].children.push_back(static_cast<int>(i));
			}
		}
	}
	for (size_t i = 0; i < _advancements.size(); i++) {
		int root = static_cast<int>(i);
		while (_advancements[root].parent >= 0) root = _advancements[root].parent;
		_advancements[i].root = root;
		if (root == static_cast<int>(i) && _advancements[i].display) TreeNodePosition::run(_advancements, root);
	}
	// The listeners: inventory_changed ones by item
	for (size_t a = 0; a < _advancements.size(); a++) {
		for (size_t c = 0; c < _advancements[a].criteria.size(); c++) {
			const Advancement::Criterion& criterion = _advancements[a].criteria[c];
			std::pair<int, int>			  key{static_cast<int>(a), static_cast<int>(c)};
			if (criterion.trigger != "minecraft:inventory_changed") {
				_listeners[criterion.trigger].push_back(key);
				continue;
			}
			std::vector<ItemPredicate>& predicates = _inventoryItems[key];
			bool						any		   = !criterion.conditions.contains("items") || criterion.conditions["items"].empty();
			if (!any) {
				for (const auto& item : criterion.conditions["items"]) {
					predicates.push_back(ItemPredicate::parse(gameData, item));
					if (predicates.back().anyItem) any = true;
				}
			}
			if (any) {
				_inventoryAny.push_back(key);
				continue;
			}
			std::vector<int> items;
			for (const ItemPredicate& predicate : predicates) items.insert(items.end(), predicate.items.begin(), predicate.items.end());
			std::sort(items.begin(), items.end());
			items.erase(std::unique(items.begin(), items.end()), items.end());
			for (int item : items) _inventoryByItem[item].push_back(key);
		}
	}
}

int AdvancementTree::indexOf(const std::string& id) const {
	auto it = _byId.find(id.find(':') == std::string::npos ? "minecraft:" + id : id);
	return it == _byId.end() ? -1 : it->second;
}

const std::vector<std::pair<int, int>>& AdvancementTree::listeners(const std::string& trigger) const {
	static const std::vector<std::pair<int, int>> NONE;
	auto										  it = _listeners.find(trigger);
	return it == _listeners.end() ? NONE : it->second;
}

const std::vector<std::pair<int, int>>& AdvancementTree::inventoryListeners(int item) const {
	static const std::vector<std::pair<int, int>> NONE;
	auto										  it = _inventoryByItem.find(item);
	return it == _inventoryByItem.end() ? NONE : it->second;
}

const std::vector<ItemPredicate>& AdvancementTree::inventoryItems(int advancement, int criterion) const {
	static const std::vector<ItemPredicate> NONE;
	auto									it = _inventoryItems.find({advancement, criterion});
	return it == _inventoryItems.end() ? NONE : it->second;
}

// ===== A player's progress =====

namespace Advancements {

	bool isDone(const Advancement& advancement, int index, const AdvancementState& state) {
		if (advancement.requirements.empty()) return false;
		auto it = state.progress.find(index);
		if (it == state.progress.end()) return false;
		for (const auto& requirement : advancement.requirements) {
			bool any = false;
			for (const std::string& criterion : requirement) any |= it->second.count(criterion) > 0;
			if (!any) return false;
		}
		return true;
	}

	namespace {
		// markForVisibilityUpdate: its tree is checked again at the next flush
		void markForVisibilityUpdate(AdvancementState& state, const Advancement& advancement) { state.rootsToUpdate.insert(advancement.root); }

		// AdvancementRewards.grant: experience and recipes (loot and functions aren't ported)
		void grantRewards(Player& player, const Advancement& advancement) {
			if (advancement.experience > 0) Xp::addExperience(player.server(), player, advancement.experience);
			if (!advancement.recipes.empty()) addRecipes(player, advancement.recipes);
		}

		void announce(Player& player, const Advancement& advancement) {
			if (!advancement.display || !advancement.display->announceChat) return;
			Buffer chat;
			writeComponent(chat, chatMessage(advancement, player.getPlayerName()));
			chat.writeBool(false);
			player.server().broadcastToGame(PacketId::Play::Clientbound::SYSTEM_CHAT, chat);
		}

		void writeProgress(Buffer& buf, const Advancement& advancement, const AdvancementState& state, int index) {
			auto it = state.progress.find(index);
			buf.writeVarInt(static_cast<int32_t>(advancement.criteria.size()));
			for (const Advancement::Criterion& criterion : advancement.criteria) {
				buf.writeString(criterion.name);
				std::optional<int64_t> obtained;
				if (it != state.progress.end()) {
					auto found = it->second.find(criterion.name);
					if (found != it->second.end()) obtained = found->second;
				}
				buf.writeBool(obtained.has_value());
				if (obtained) buf.writeLong(*obtained);
			}
		}

		void writeAdvancement(Buffer& buf, const std::vector<Advancement>& all, int index) {
			const Advancement& advancement = all[index];
			buf.writeString(advancement.id);
			buf.writeBool(advancement.parent >= 0);
			if (advancement.parent >= 0) buf.writeString(all[advancement.parent].id);
			buf.writeBool(advancement.display.has_value());
			if (advancement.display) {
				const Advancement::Display& display = *advancement.display;
				writeComponent(buf, display.title);
				writeComponent(buf, display.description);
				display.icon.write(buf);
				buf.writeVarInt(display.frame);
				int flags = (display.background.empty() ? 0 : 1) | (display.showToast ? 2 : 0) | (display.hidden ? 4 : 0);
				buf.writeInt(flags);
				if (!display.background.empty()) buf.writeString(display.background);
				buf.writeFloat(display.x);
				buf.writeFloat(display.y);
			}
			buf.writeVarInt(static_cast<int32_t>(advancement.requirements.size()));
			for (const auto& requirement : advancement.requirements) {
				buf.writeVarInt(static_cast<int32_t>(requirement.size()));
				for (const std::string& criterion : requirement) buf.writeString(criterion);
			}
			buf.writeBool(advancement.sendsTelemetry);
		}
	} // namespace

	void load(Player& player, const GameData& gameData, const std::filesystem::path& file) {
		const AdvancementTree& tree	 = AdvancementTree::of(gameData);
		AdvancementState&	   state = player.advancementState();
		state.progress.clear();
		std::ifstream in(file);
		if (in) {
			try {
				nlohmann::json data = nlohmann::json::parse(in);
				for (const auto& [id, entry] : data.items()) {
					int index = tree.indexOf(id);
					if (index < 0 || !entry.is_object() || !entry.contains("criteria")) continue;
					const Advancement& advancement = tree.all()[index];
					for (const auto& [criterion, date] : entry["criteria"].items()) {
						if (advancement.criterionIndex(criterion) >= 0 && date.is_string()) state.progress[index][criterion] = parseDate(date.get<std::string>());
					}
				}
			} catch (const std::exception& e) {
				g_logger->logGameInfo(ERROR, "Couldn't read " + file.string() + ": " + e.what(), "Advancements");
			}
		}
		// The first flush sends every tree
		state.visible.clear();
		state.progressChanged.clear();
		state.rootsToUpdate.clear();
		for (const Advancement& advancement : tree.all()) {
			if (advancement.parent < 0) state.rootsToUpdate.insert(static_cast<int>(&advancement - tree.all().data()));
		}
		state.firstPacket = true;
	}

	std::string toJson(const Player& player, const GameData& gameData) {
		const AdvancementTree&	tree  = AdvancementTree::of(gameData);
		const AdvancementState& state = const_cast<Player&>(player).advancementState();
		nlohmann::ordered_json	data  = nlohmann::ordered_json::object();
		std::vector<int>		indexes;
		for (const auto& [index, criteria] : state.progress) {
			if (!criteria.empty()) indexes.push_back(index);
		}
		std::sort(indexes.begin(), indexes.end(), [&](int a, int b) { return tree.all()[a].id < tree.all()[b].id; });
		for (int index : indexes) {
			nlohmann::ordered_json criteria = nlohmann::ordered_json::object();
			for (const auto& [criterion, millis] : state.progress.at(index)) criteria[criterion] = formatDate(millis);
			data[tree.all()[index].id] = {{"criteria", criteria}, {"done", isDone(tree.all()[index], index, state)}};
		}
		data["DataVersion"] = DATA_VERSION;
		return data.dump(2);
	}

	bool award(Player& player, int index, const std::string& criterion) {
		const AdvancementTree& tree = AdvancementTree::of(gameDataOf(player));
		if (index < 0 || index >= static_cast<int>(tree.all().size())) return false;
		const Advancement& advancement = tree.all()[index];
		if (advancement.criterionIndex(criterion) < 0) return false;
		AdvancementState& state	 = player.advancementState();
		bool			  wasDone = isDone(advancement, index, state);
		auto&			  obtained = state.progress[index];
		if (obtained.count(criterion)) return false;
		obtained[criterion] = nowMillis();
		state.progressChanged.insert(index);
		if (!wasDone && isDone(advancement, index, state)) {
			grantRewards(player, advancement);
			announce(player, advancement);
		}
		if (!wasDone) markForVisibilityUpdate(state, advancement);
		return true;
	}

	bool revoke(Player& player, int index, const std::string& criterion) {
		const AdvancementTree& tree = AdvancementTree::of(gameDataOf(player));
		if (index < 0 || index >= static_cast<int>(tree.all().size())) return false;
		AdvancementState& state = player.advancementState();
		auto			  it	= state.progress.find(index);
		if (it == state.progress.end() || !it->second.erase(criterion)) return false;
		state.progressChanged.insert(index);
		markForVisibilityUpdate(state, tree.all()[index]);
		return true;
	}

	void flush(Player& player) {
		AdvancementState& state = player.advancementState();
		if (!state.firstPacket && state.rootsToUpdate.empty() && state.progressChanged.empty()) return;
		const AdvancementTree&			tree = AdvancementTree::of(gameDataOf(player));
		const std::vector<Advancement>& all	 = tree.all();
		std::vector<int>				added, removed;
		for (int root : state.rootsToUpdate) {
			std::vector<Visibility> stack(3, Visibility::NoChange);
			evaluateVisibility(all, root, stack, state, [&](int node, bool visible) {
				if (visible) {
					if (state.visible.insert(node).second) {
						added.push_back(node);
						if (state.progress.count(node)) state.progressChanged.insert(node);
					}
				} else if (state.visible.erase(node)) {
					removed.push_back(node);
				}
			});
		}
		state.rootsToUpdate.clear();
		std::vector<int> progress;
		for (int index : state.progressChanged) {
			if (state.visible.count(index)) progress.push_back(index);
		}
		state.progressChanged.clear();
		if (state.firstPacket || !progress.empty() || !added.empty() || !removed.empty()) {
			// Parents before children, so the client finds them
			std::sort(added.begin(), added.end(), [&](int a, int b) {
				auto depth = [&](int node) {
					int d = 0;
					while (all[node].parent >= 0) node = all[node].parent, d++;
					return d;
				};
				return depth(a) < depth(b);
			});
			Buffer packet;
			packet.writeBool(state.firstPacket); // Reset
			packet.writeVarInt(static_cast<int32_t>(added.size()));
			for (int index : added) writeAdvancement(packet, all, index);
			packet.writeVarInt(static_cast<int32_t>(removed.size()));
			for (int index : removed) packet.writeString(all[index].id);
			packet.writeVarInt(static_cast<int32_t>(progress.size()));
			for (int index : progress) {
				packet.writeString(all[index].id);
				writeProgress(packet, all[index], state, index);
			}
			packet.writeBool(true); // Show advancements (toasts)
			Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::UPDATE_ADVANCEMENTS, packet, player.server());
		}
		state.firstPacket = false;
	}

	void trigger(Player& player, const std::string& name, const std::function<bool(const nlohmann::json&)>& matches) {
		const AdvancementTree&		  tree	= AdvancementTree::of(gameDataOf(player));
		const AdvancementState&		  state = player.advancementState();
		std::vector<std::pair<int, int>> passed;
		for (const auto& [index, criterion] : tree.listeners(name)) {
			const Advancement& advancement = tree.all()[index];
			const std::string& criterionName = advancement.criteria[criterion].name;
			auto			   it			 = state.progress.find(index);
			if (it != state.progress.end() && it->second.count(criterionName)) continue;
			if (isDone(advancement, index, state)) continue;
			const nlohmann::json& conditions = advancement.criteria[criterion].conditions;
			// The player's own conditions (ContextAwarePredicate "player"), then the trigger's
			if (conditions.contains("player") && (!player.level() || !Predicates::entity(conditions["player"], *player.level(), &player))) continue;
			if (matches(conditions)) passed.emplace_back(index, criterion);
		}
		// Awarded after the loop: a reward may trigger again
		for (const auto& [index, criterion] : passed) award(player, index, tree.all()[index].criteria[criterion].name);
	}

	void inventoryChanged(Player& player, const ItemStack& stack) {
		if (stack.isEmpty()) return;
		const GameData&				   gameData = gameDataOf(player);
		const AdvancementTree&		   tree		= AdvancementTree::of(gameData);
		const AdvancementState&		   state	= player.advancementState();
		std::vector<std::pair<int, int>> passed;
		auto							 test = [&](const std::pair<int, int>& key) {
			const Advancement&			  advancement = tree.all()[key.first];
			const Advancement::Criterion& criterion	  = advancement.criteria[key.second];
			auto						  it		  = state.progress.find(key.first);
			if (it != state.progress.end() && it->second.count(criterion.name)) return;
			if (isDone(advancement, key.first, state) || criterion.conditions.contains("slots")) return;
			if (criterion.conditions.contains("player") && (!player.level() || !Predicates::entity(criterion.conditions["player"], *player.level(), &player))) return;
			// InventoryChangeTrigger.TriggerInstance.matches: one predicate for the stack that changed, several for the
			// whole inventory
			const std::vector<ItemPredicate>& predicates = tree.inventoryItems(key.first, key.second);
			bool							  ok		 = false;
			if (predicates.empty()) {
				ok = true;
			} else if (predicates.size() == 1) {
				ok = predicates[0].matches(gameData, stack);
			} else {
				std::vector<const ItemPredicate*> left;
				for (const ItemPredicate& predicate : predicates) left.push_back(&predicate);
				for (int slot = 5; slot < PlayerInventory::SIZE && !left.empty(); slot++) { // Not the crafting grid
					const ItemStack& item = player.inventory().get(slot);
					if (item.isEmpty()) continue;
					left.erase(std::remove_if(left.begin(), left.end(), [&](const ItemPredicate* p) { return p->matches(gameData, item); }), left.end());
				}
				ok = left.empty();
			}
			if (ok) passed.push_back(key);
		};
		for (const auto& key : tree.inventoryListeners(stack.item)) test(key);
		for (const auto& key : tree.inventoryListenersAnyItem()) test(key);
		for (const auto& [index, criterion] : passed) award(player, index, tree.all()[index].criteria[criterion].name);
	}

	void handleSeen(Player& player, int action, const std::string& tab) {
		if (action != 0) return; // Closed screen
		const AdvancementTree& tree	 = AdvancementTree::of(gameDataOf(player));
		int					   index = tree.indexOf(tab);
		AdvancementState&	   state = player.advancementState();
		if (index < 0 || tree.all()[index].parent >= 0 || !tree.all()[index].display) return;
		// PlayerAdvancements.setSelectedTab
		if (state.selectedTab == index) return;
		state.selectedTab = index;
		Buffer select;
		select.writeBool(true);
		select.writeString(tree.all()[index].id);
		Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::SELECT_ADVANCEMENTS_TAB, select, player.server());
	}

	// ===== Recipe book =====

	namespace {
		// The display entries of these recipes
		std::vector<int> displaysOf(const Player& player, const std::set<std::string>& recipes) {
			std::vector<int> ids;
			if (!player.level()) return ids;
			const auto& displays = player.level()->recipes().displays();
			for (size_t i = 0; i < displays.size(); i++) {
				if (displays[i].recipe && recipes.count(displays[i].recipe->id)) ids.push_back(static_cast<int>(i));
			}
			return ids;
		}
	} // namespace

	int addRecipes(Player& player, const std::vector<std::string>& recipes) {
		AdvancementState&	  state = player.advancementState();
		std::set<std::string> added;
		for (const std::string& id : recipes) {
			if (player.level() && !player.level()->recipes().byId(id)) continue;
			if (state.recipes.insert(id).second) {
				state.highlight.insert(id);
				added.insert(id);
			}
		}
		if (added.empty()) return 0;
		std::vector<int> displays = displaysOf(player, added);
		if (!displays.empty() && player.level()) {
			Buffer add;
			add.writeVarInt(static_cast<int32_t>(displays.size()));
			for (int id : displays) {
				add.writeBytes(player.level()->recipes().displays()[id].entry);
				add.writeByte(3); // Notification and highlight
			}
			add.writeBool(false);
			Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::RECIPE_BOOK_ADD, add, player.server());
		}
		// RecipeUnlockedTrigger
		for (const std::string& id : added) {
			trigger(player, "minecraft:recipe_unlocked", [&](const nlohmann::json& conditions) { return conditions.value("recipe", std::string()) == id; });
		}
		return static_cast<int>(added.size());
	}

	int removeRecipes(Player& player, const std::vector<std::string>& recipes) {
		AdvancementState&	  state = player.advancementState();
		std::set<std::string> removed;
		for (const std::string& id : recipes) {
			if (state.recipes.erase(id)) {
				state.highlight.erase(id);
				removed.insert(id);
			}
		}
		std::vector<int> displays = displaysOf(player, removed);
		if (!displays.empty()) {
			Buffer remove;
			remove.writeVarInt(static_cast<int32_t>(displays.size()));
			for (int id : displays) remove.writeVarInt(id);
			Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::RECIPE_BOOK_REMOVE, remove, player.server());
		}
		return static_cast<int>(removed.size());
	}

	std::vector<int> knownDisplays(const Player& player) { return displaysOf(player, const_cast<Player&>(player).advancementState().recipes); }

} // namespace Advancements
