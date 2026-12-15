#ifndef NOTE_BLOCK_HPP
#define NOTE_BLOCK_HPP

#include "world/blocks/Redstone.hpp"

#include <string>

// NoteBlock: its instrument from the block under it (or a mob head on top), a note tuned by using it (0-24), played
// when used, hit, or powered (a block event that plays the sound, the clients show the note particle)
class NoteBlock : public RedstoneBehavior {
  public:
	NoteBlock(std::shared_ptr<const BlockContext> context, std::shared_ptr<const RedstoneIds> ids);

	int		  getStateForPlacement(Level& level, const PlaceContext& context) const override;
	int		  updateShape(Level& level, const BlockPos& pos, int state, Direction direction, const BlockPos& neighborPos, int neighborState) const override;
	void	  neighborChanged(Level& level, const BlockPos& pos, int state, int sourceBlock, bool movedByPiston) const override;
	UseResult useItemOn(Level& level, const BlockPos& pos, int state, Player& player, int hand, const BlockHit& hit) const override;
	bool	  useWithoutItem(Level& level, const BlockPos& pos, int state, Player& player) const override;
	void	  attack(Level& level, const BlockPos& pos, int state, Player& player) const override;
	bool	  triggerEvent(Level& level, const BlockPos& pos, int state, int type, int data) const override;

	// BlockBehaviour.Properties.instrument: the instrument of a block ("harp" for most, "basedrum" for stone...). The
	// game data doesn't have it: it is found from the block's name and material, as Blocks does
	static std::string instrumentOf(const GameData& gameData, int block);
	// NoteBlockInstrument.worksAboveNoteBlock: the mob heads, which play their sound from the top
	static bool worksAbove(const std::string& instrument);

  private:
	int _instrument, _note, _powered;

	// setInstrument: the head on top, else the block below (a head below plays the harp)
	int	 withInstrument(Level& level, const BlockPos& pos, int state) const;
	void playNote(Level& level, const BlockPos& pos, int state) const;
};

#endif
