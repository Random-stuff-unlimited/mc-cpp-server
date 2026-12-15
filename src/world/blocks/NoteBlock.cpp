#include "world/blocks/NoteBlock.hpp"

#include "data/GameData.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/PlaceContext.hpp"
#include "world/Stats.hpp"
#include "world/blocks/BlockContext.hpp"
#include "world/blocks/BlockSounds.hpp"

#include <cmath>
#include <utility>

namespace {
	bool endsWith(const std::string& text, const std::string& suffix) {
		return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
	}
	bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
} // namespace

NoteBlock::NoteBlock(std::shared_ptr<const BlockContext> context, std::shared_ptr<const RedstoneIds> ids)
	: RedstoneBehavior(std::move(context), std::move(ids)) {
	_instrument = blocks().property("instrument");
	_note		= blocks().property("note");
	_powered	= blocks().property("powered");
}

bool NoteBlock::worksAbove(const std::string& instrument) {
	return instrument == "zombie" || instrument == "skeleton" || instrument == "creeper" || instrument == "dragon" || instrument == "wither_skeleton" ||
		   instrument == "piglin" || instrument == "custom_head";
}

std::string NoteBlock::instrumentOf(const GameData& gameData, int block) {
	std::string name = gameData.getStaticName("minecraft:block", block);
	if (name.rfind("minecraft:", 0) == 0) name = name.substr(10);
	// The heads, on the floor or a wall
	static const std::pair<const char*, const char*> HEADS[] = {{"zombie_", "zombie"},
																 {"wither_skeleton_", "wither_skeleton"},
																 {"skeleton_", "skeleton"},
																 {"creeper_", "creeper"},
																 {"dragon_", "dragon"},
																 {"piglin_", "piglin"},
																 {"player_", "custom_head"}};
	if (endsWith(name, "_head") || endsWith(name, "_skull") || endsWith(name, "_wall_head") || endsWith(name, "_wall_skull")) {
		for (const auto& [prefix, instrument] : HEADS) {
			if (name.rfind(prefix, 0) == 0) return instrument;
		}
	}
	// The blocks Blocks gives an instrument of their own
	static const std::pair<const char*, const char*> NAMED[] = {
		{"iron_block", "iron_xylophone"}, {"gold_block", "bell"},	   {"emerald_block", "bit"},	  {"packed_ice", "chime"},
		{"bone_block", "xylophone"},	  {"soul_sand", "cow_bell"},   {"pumpkin", "didgeridoo"},	  {"carved_pumpkin", "didgeridoo"},
		{"jack_o_lantern", "didgeridoo"}, {"hay_block", "banjo"},	   {"glowstone", "pling"},		  {"clay", "flute"},
		{"sea_lantern", "hat"},			  {"beacon", "hat"},		   {"sand", "snare"},			  {"red_sand", "snare"},
		{"suspicious_sand", "snare"},	  {"gravel", "snare"},		   {"suspicious_gravel", "snare"}};
	for (const auto& [block_, instrument] : NAMED) {
		if (name == block_) return instrument;
	}
	if (endsWith(name, "_concrete_powder")) return "snare";
	if (endsWith(name, "_wool")) return "guitar";
	if (name == "glass" || name == "tinted_glass" || endsWith(name, "_stained_glass")) return "hat";
	// The rest by material: wood plays the bass, stone (what needs a pickaxe and sounds like stone) the bass drum
	std::string sound = BlockSounds::sound(gameData, block, "step");
	if (contains(sound, ".wood.") || contains(sound, "nether_wood") || contains(sound, "bamboo_wood") || contains(sound, "cherry_wood")) return "bass";
	static const char* const STONE_SOUNDS[] = {".stone.",   ".deepslate.", ".deepslate_bricks.", ".deepslate_tiles.", ".polished_deepslate.", ".nether_bricks.",
											   ".netherrack.", ".basalt.",	".tuff.",			  ".tuff_bricks.",	   ".polished_tuff.",	  ".calcite.",
											   ".dripstone_block.", ".nether_ore.", ".nether_gold_ore.", ".ancient_debris.", ".mud_bricks.",  ".packed_mud."};
	bool stoneSound = false;
	for (const char* part : STONE_SOUNDS) stoneSound |= contains(sound, part);
	int state = gameData.getDefaultBlockState(gameData.getStaticName("minecraft:block", block));
	if (stoneSound && state >= 0 && gameData.getStateProperties(state).requiresCorrectTool) return "basedrum";
	return "harp";
}

int NoteBlock::withInstrument(Level& level, const BlockPos& pos, int state) const {
	const GameData& data  = level.gameData();
	std::string		above = instrumentOf(data, blockOf(level.getBlockState(pos.above())));
	if (worksAbove(above)) return blocks().with(state, _instrument, blocks().value(above));
	std::string below = instrumentOf(data, blockOf(level.getBlockState(pos.below())));
	return blocks().with(state, _instrument, blocks().value(worksAbove(below) ? "harp" : below));
}

int NoteBlock::getStateForPlacement(Level& level, const PlaceContext& context) const {
	return withInstrument(level, context.clickedPos, blocks().defaultState(context.block));
}

int NoteBlock::updateShape(Level& level, const BlockPos& pos, int state, Direction direction, const BlockPos&, int) const {
	return direction == Direction::Up || direction == Direction::Down ? withInstrument(level, pos, state) : state;
}

void NoteBlock::neighborChanged(Level& level, const BlockPos& pos, int state, int, bool) const {
	bool powered = level.hasNeighborSignal(pos);
	if (powered == blocks().getBool(state, _powered)) return;
	if (powered) playNote(level, pos, state);
	level.setBlock(pos, blocks().withBool(state, _powered, powered), Level::UPDATE_ALL);
}

// A head (NOTE_BLOCK_TOP_INSTRUMENTS) clicked on the top is placed there
UseResult NoteBlock::useItemOn(Level& level, const BlockPos&, int, Player& player, int hand, const BlockHit& hit) const {
	const ItemStack& held = player.getStackInHand(hand);
	if (!held.isEmpty() && hit.face == Direction::Up && level.gameData().isInTag("minecraft:item", "minecraft:noteblock_top_instruments", held.item)) {
		return UseResult::Pass;
	}
	return UseResult::TryWithEmptyHand;
}

bool NoteBlock::useWithoutItem(Level& level, const BlockPos& pos, int state, Player&) const {
	state = blocks().cycle(state, _note);
	level.setBlock(pos, state, Level::UPDATE_ALL);
	playNote(level, pos, state); // tune_noteblock: Stats::blockUsed, after the use
	return true;
}

void NoteBlock::attack(Level& level, const BlockPos& pos, int state, Player& player) const {
	playNote(level, pos, state);
	Stats::custom(player, level.gameData(), "minecraft:play_noteblock");
}

// Only with air above, unless it plays a head's sound
void NoteBlock::playNote(Level& level, const BlockPos& pos, int state) const {
	const std::string& instrument = blocks().valueName(blocks().get(state, _instrument));
	if (worksAbove(instrument) || blocks().isAir(level.getBlockState(pos.above()))) level.blockEvent(pos, blockOf(state), 0, 0);
}

// The sound, with the note's pitch (2^((note - 12) / 12)) for the tunable instruments; a player head's own sound
// (its block entity's note_block_sound) isn't kept, so it plays nothing
bool NoteBlock::triggerEvent(Level& level, const BlockPos& pos, int state, int, int) const {
	const std::string& instrument = blocks().valueName(blocks().get(state, _instrument));
	if (instrument == "custom_head") return false;
	float		pitch = 1.0F;
	std::string sound;
	if (worksAbove(instrument)) {
		sound = "minecraft:block.note_block.imitate." + (instrument == "dragon" ? std::string("ender_dragon") : instrument);
	} else {
		pitch = static_cast<float>(std::pow(2.0, (blocks().getInt(state, _note) - 12) / 12.0));
		sound = "minecraft:block.note_block." + instrument;
	}
	level.playSound(nullptr, pos, sound, Level::SoundSource::Records, 3.0F, pitch);
	return true;
}
