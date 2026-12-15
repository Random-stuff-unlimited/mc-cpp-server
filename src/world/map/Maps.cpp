#include "world/map/Maps.hpp"

#include "PacketIds.hpp"
#include "data/GameData.hpp"
#include "logger.hpp"
#include "network/buffer.hpp"
#include "network/packet.hpp"
#include "network/server.hpp"
#include "player.hpp"
#include "world/Level.hpp"
#include "world/inventory/Menu.hpp"
#include "world/item/Components.hpp"
#include "world/map/MapColors.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include "lib/json.hpp"
#include <cstring>

namespace {
	// ===== Small encodings =====

	std::vector<uint8_t> varInt(int value) {
		std::vector<uint8_t> out;
		auto				 v = static_cast<uint32_t>(value);
		do {
			uint8_t byte = v & 0x7F;
			v >>= 7;
			if (v) byte |= 0x80;
			out.push_back(byte);
		} while (v);
		return out;
	}
	std::optional<int> readVarInt(const std::vector<uint8_t>& data) {
		uint32_t value = 0;
		for (size_t i = 0; i < data.size() && i < 5; i++) {
			value |= static_cast<uint32_t>(data[i] & 0x7F) << (7 * i);
			if (!(data[i] & 0x80)) return static_cast<int>(value);
		}
		return std::nullopt;
	}

	const char* BASE64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string toBase64(const uint8_t* data, size_t size) {
		std::string out;
		for (size_t i = 0; i < size; i += 3) {
			uint32_t n = static_cast<uint32_t>(data[i]) << 16;
			if (i + 1 < size) n |= static_cast<uint32_t>(data[i + 1]) << 8;
			if (i + 2 < size) n |= data[i + 2];
			out += BASE64[n >> 18 & 63];
			out += BASE64[n >> 12 & 63];
			out += i + 1 < size ? BASE64[n >> 6 & 63] : '=';
			out += i + 2 < size ? BASE64[n & 63] : '=';
		}
		return out;
	}
	std::vector<uint8_t> fromBase64(const std::string& text) {
		std::vector<uint8_t> out;
		uint32_t			 n = 0;
		int					 bits = 0;
		for (char c : text) {
			const char* at = std::strchr(BASE64, c);
			if (c == '=' || !at || !c) continue;
			n	 = n << 6 | static_cast<uint32_t>(at - BASE64);
			bits += 6;
			if (bits >= 8) {
				bits -= 8;
				out.push_back(static_cast<uint8_t>(n >> bits & 0xFF));
			}
		}
		return out;
	}

	int floorDiv(int a, int b) { return static_cast<int>(std::floor(static_cast<double>(a) / b)); }
} // namespace

// ===== MapData =====

void MapData::center(int x, int z, int scale, int& centerX, int& centerZ) {
	int size = SIZE * (1 << scale);
	int cx	 = static_cast<int>(std::floor((x + 64.0) / size));
	int cz	 = static_cast<int>(std::floor((z + 64.0) / size));
	centerX	 = cx * size + size / 2 - 64;
	centerZ	 = cz * size + size / 2 - 64;
}

bool MapData::updateColor(int x, int z, uint8_t color) {
	uint8_t& pixel = colors[static_cast<size_t>(x + z * SIZE)];
	if (pixel == color) return false;
	pixel = color;
	setColorsDirty(x, z);
	return true;
}

void MapData::setColorsDirty(int x, int z) {
	dirty = true;
	for (Holder& h : holders) {
		// HoldingPlayer.markColorsDirty
		if (h.dirtyData) {
			h.minDirtyX = std::min(h.minDirtyX, x);
			h.minDirtyZ = std::min(h.minDirtyZ, z);
			h.maxDirtyX = std::max(h.maxDirtyX, x);
			h.maxDirtyZ = std::max(h.maxDirtyZ, z);
		} else {
			h.dirtyData = true;
			h.minDirtyX = h.maxDirtyX = x;
			h.minDirtyZ = h.maxDirtyZ = z;
		}
	}
}

void MapData::setDecorationsDirty() {
	dirty = true;
	for (Holder& h : holders) h.dirtyDecorations = true;
}

MapData::Holder& MapData::holder(Player& player) {
	for (Holder& h : holders) {
		if (h.player.lock().get() == &player) return h;
	}
	holders.push_back(Holder{std::static_pointer_cast<Player>(player.shared_from_this()), 0, 0, true, true, 0, 0, SIZE - 1, SIZE - 1});
	return holders.back();
}

void MapData::addDecoration(Level* level, const std::string& type, const std::string& key, double worldX, double worldZ, double rotation,
							std::vector<uint8_t> name) {
	int			s		  = 1 << scale;
	float		rx		  = static_cast<float>(worldX - centerX) / static_cast<float>(s);
	float		rz		  = static_cast<float>(worldZ - centerZ) / static_cast<float>(s);
	auto		x		  = static_cast<int8_t>(static_cast<int>(rx * 2.0F + 0.5));
	auto		z		  = static_cast<int8_t>(static_cast<int>(rz * 2.0F + 0.5));
	std::string finalType = type;
	int8_t		rot;
	if (rx >= -63.0F && rz >= -63.0F && rx <= 63.0F && rz <= 63.0F) {
		rotation += rotation < 0.0 ? -8.0 : 8.0;
		rot = static_cast<int8_t>(static_cast<int>(rotation * 16.0 / 360.0));
		// The needle spins in the Nether
		if (dimension == "minecraft:the_nether" && level) {
			auto t = static_cast<int>(level->getDayTime() / 10);
			rot	   = static_cast<int8_t>((t * t * 34187121 + t * 121) >> 15 & 15);
		}
	} else {
		if (type != "minecraft:player") {
			removeDecoration(key);
			return;
		}
		if (std::abs(rx) < 320.0F && std::abs(rz) < 320.0F) {
			finalType = "minecraft:player_off_map";
		} else {
			if (!unlimitedTracking) {
				removeDecoration(key);
				return;
			}
			finalType = "minecraft:player_off_limits";
		}
		rot = 0;
		if (rx <= -63.0F) x = -128;
		if (rz <= -63.0F) z = -128;
		if (rx >= 63.0F) x = 127;
		if (rz >= 63.0F) z = 127;
	}
	int typeId = level ? level->gameData().getStaticId("minecraft:map_decoration_type", finalType) : 0;
	if (typeId < 0) return;
	MapDecoration decoration{typeId, x, z, static_cast<int8_t>(rot & 15), std::move(name)};
	auto		  it = decorations.find(key);
	if (it != decorations.end() && it->second == decoration) return;
	decorations[key] = std::move(decoration);
	setDecorationsDirty();
}

void MapData::removeDecoration(const std::string& key) {
	if (decorations.erase(key)) setDecorationsDirty();
}

std::optional<std::vector<uint8_t>> MapData::nextUpdate(Holder& h) {
	bool patch = h.dirtyData;
	h.dirtyData = false;
	bool withDecorations = false;
	if (h.dirtyDecorations && h.tick++ % 5 == 0) {
		h.dirtyDecorations = false;
		withDecorations	   = true;
	}
	if (!patch && !withDecorations) return std::nullopt;
	// ClientboundMapItemDataPacket
	Buffer buf;
	buf.writeVarInt(id);
	buf.writeByte(scale);
	buf.writeBool(locked);
	buf.writeBool(withDecorations);
	if (withDecorations) {
		buf.writeVarInt(static_cast<int32_t>(decorations.size()));
		for (const auto& [key, d] : decorations) {
			buf.writeVarInt(d.type);
			buf.writeByte(d.x);
			buf.writeByte(d.z);
			buf.writeByte(d.rot);
			buf.writeBool(!d.name.empty());
			if (!d.name.empty()) buf.writeBytes(d.name);
		}
	}
	if (patch) {
		// MapPatch: the dirty rectangle
		int width  = h.maxDirtyX + 1 - h.minDirtyX;
		int height = h.maxDirtyZ + 1 - h.minDirtyZ;
		buf.writeUByte(static_cast<uint8_t>(width));
		buf.writeUByte(static_cast<uint8_t>(height));
		buf.writeUByte(static_cast<uint8_t>(h.minDirtyX));
		buf.writeUByte(static_cast<uint8_t>(h.minDirtyZ));
		std::vector<uint8_t> pixels(static_cast<size_t>(width * height));
		for (int x = 0; x < width; x++) {
			for (int z = 0; z < height; z++) pixels[static_cast<size_t>(x + z * width)] = colors[static_cast<size_t>(h.minDirtyX + x + (h.minDirtyZ + z) * SIZE)];
		}
		buf.writeVarInt(static_cast<int32_t>(pixels.size()));
		buf.writeBytes(pixels);
	} else {
		buf.writeUByte(0);
	}
	return buf.getData();
}

// ===== MapStorage =====

int MapStorage::lastId() {
	if (!_lastId) {
		_lastId = -1;
		if (!_directory.empty()) {
			std::ifstream in(_directory / "idcounts.json");
			if (in) {
				try {
					_lastId = nlohmann::json::parse(in).value("map", -1);
				} catch (const std::exception& e) {
					g_logger->logGameInfo(WARN, "Couldn't read idcounts.json: " + std::string(e.what()), "MAPS");
				}
			}
		}
	}
	return *_lastId;
}

MapData* MapStorage::get(int id) {
	auto it = _maps.find(id);
	if (it != _maps.end()) return it->second.get();
	if (_directory.empty() || id < 0) return nullptr;
	std::ifstream in(_directory / ("map_" + std::to_string(id) + ".json"));
	if (!in) return nullptr;
	try {
		nlohmann::json j	= nlohmann::json::parse(in);
		auto		   map	= std::make_unique<MapData>();
		map->id				= id;
		map->dimension		= j.value("dimension", "minecraft:overworld");
		map->centerX		= j.value("xCenter", 0);
		map->centerZ		= j.value("zCenter", 0);
		map->scale			= static_cast<int8_t>(std::clamp(j.value("scale", 0), 0, 4));
		map->trackingPosition  = j.value("trackingPosition", true);
		map->unlimitedTracking = j.value("unlimitedTracking", false);
		map->locked			= j.value("locked", false);
		std::vector<uint8_t> colors = fromBase64(j.value("colors", ""));
		std::copy_n(colors.begin(), std::min(colors.size(), map->colors.size()), map->colors.begin());
		map->dirty = false;
		return (_maps[id] = std::move(map)).get();
	} catch (const std::exception& e) {
		g_logger->logGameInfo(WARN, "Couldn't read map " + std::to_string(id) + ": " + e.what(), "MAPS");
		return nullptr;
	}
}

MapData& MapStorage::create() {
	int id	  = lastId() + 1;
	_lastId	  = id;
	_idsDirty = true;
	auto map  = std::make_unique<MapData>();
	map->id	  = id;
	return *(_maps[id] = std::move(map));
}

void MapStorage::save() {
	if (_directory.empty()) return;
	std::error_code error;
	std::filesystem::create_directories(_directory, error);
	if (_idsDirty) {
		std::ofstream(_directory / "idcounts.json") << nlohmann::json{{"map", lastId()}}.dump();
		_idsDirty = false;
	}
	for (auto& [id, map] : _maps) {
		if (!map->dirty) continue;
		nlohmann::json j = {{"dimension", map->dimension},
							{"xCenter", map->centerX},
							{"zCenter", map->centerZ},
							{"scale", map->scale},
							{"trackingPosition", map->trackingPosition},
							{"unlimitedTracking", map->unlimitedTracking},
							{"locked", map->locked},
							{"colors", toBase64(map->colors.data(), map->colors.size())}};
		std::ofstream(_directory / ("map_" + std::to_string(id) + ".json")) << j.dump();
		map->dirty = false;
	}
}

// ===== MapItem =====

namespace Maps {
	std::optional<int> mapId(const GameData& gameData, const ItemStack& stack) {
		if (stack.isEmpty()) return std::nullopt;
		std::optional<std::vector<uint8_t>> value = Components::get(stack, gameData, "minecraft:map_id");
		if (!value) return std::nullopt;
		return readVarInt(*value);
	}

	void setMapId(ItemStack& stack, const GameData& gameData, int id) { Components::set(stack, gameData, "minecraft:map_id", varInt(id)); }

	MapData* data(Level& level, const ItemStack& stack) {
		std::optional<int> id = mapId(level.gameData(), stack);
		return id ? level.server().maps().get(*id) : nullptr;
	}

	ItemStack create(Level& level, int x, int z, int scale, bool trackingPosition, bool unlimitedTracking) {
		const GameData& gd	= level.gameData();
		MapData&		map = level.server().maps().create();
		MapData::center(x, z, scale, map.centerX, map.centerZ);
		map.scale			  = static_cast<int8_t>(scale);
		map.trackingPosition  = trackingPosition;
		map.unlimitedTracking = unlimitedTracking;
		map.dimension		  = level.dimensionName();
		ItemStack stack(gd.getStaticId("minecraft:item", "minecraft:filled_map"), 1);
		setMapId(stack, gd, map.id);
		return stack;
	}

	void update(Level& level, Player& player, MapData& map) {
		if (level.dimensionName() != map.dimension) return;
		const GameData& gd		= level.gameData();
		int				scale	= 1 << map.scale;
		int				centerX = map.centerX, centerZ = map.centerZ;
		int				px		= static_cast<int>(std::floor(player.getX() - centerX)) / scale + 64;
		int				pz		= static_cast<int>(std::floor(player.getZ() - centerZ)) / scale + 64;
		int				radius	= 128 / scale;
		bool			ceiling = level.dimensionType().hasCeiling;
		if (ceiling) radius /= 2;
		MapData::Holder& holder = map.holder(player);
		holder.step++;
		int	 minY	 = level.minY();
		int	 dirt	 = MapColors::of(gd, gd.getDefaultBlockState("minecraft:dirt"));
		int	 stone	 = MapColors::of(gd, gd.getDefaultBlockState("minecraft:stone"));
		int	 bedrock = MapColors::of(gd, gd.getDefaultBlockState("minecraft:bedrock"));
		bool changed = false;
		for (int x = px - radius + 1; x < px + radius; x++) {
			if ((x & 15) != (holder.step & 15) && !changed) continue;
			changed			  = false;
			double prevHeight = 0.0;
			for (int z = pz - radius - 1; z < pz + radius; z++) {
				if (x < 0 || z < -1 || x >= 128 || z >= 128) continue;
				int	 dist	 = (x - px) * (x - px) + (z - pz) * (z - pz);
				bool outside = dist > (radius - 2) * (radius - 2);
				int	 wx		 = (centerX / scale + x - 64) * scale;
				int	 wz		 = (centerZ / scale + z - 64) * scale;
				if (!level.hasChunkAt(BlockPos{wx, 0, wz})) continue;
				// LinkedHashMultiset: the counts, in the order first seen
				std::vector<std::pair<int, int>> counts;
				auto							 add = [&](int color, int n) {
					for (auto& [c, count] : counts) {
						if (c == color) {
							count += n;
							return;
						}
					}
					counts.emplace_back(color, n);
				};
				int	   fluidDepth = 0;
				double height	  = 0.0;
				if (ceiling) {
					int r = wx + wz * 231871;
					r	  = r * r * 31287121 + r * 11;
					if ((r >> 20 & 1) == 0) {
						add(dirt, 10);
					} else {
						add(stone, 100);
					}
					height = 100.0;
				} else {
					for (int ox = 0; ox < scale; ox++) {
						for (int oz = 0; oz < scale; oz++) {
							int		 bx = wx + ox, bz = wz + oz;
							int		 y	   = level.getHeight(Level::Heightmap::WorldSurface, bx, bz);
							int		 color = bedrock;
							if (y > minY + 1) {
								int state;
								do {
									--y;
									state = level.getBlockState(BlockPos{bx, y, bz});
								} while (MapColors::of(gd, state) == MapColors::NONE && y > minY);
								FluidState fluid = y > minY ? level.getFluidState(BlockPos{bx, y, bz}) : FluidState{};
								if (!fluid.isEmpty()) {
									// The depth of the fluid, for its shade
									int	 yy = y - 1;
									bool more;
									do {
										more = !level.getFluidState(BlockPos{bx, yy--, bz}).isEmpty();
										fluidDepth++;
									} while (yy > minY && more);
									// getCorrectStateForFluidBlock: a waterlogged block that doesn't cover its top shows the fluid
									if (!gd.isFaceSturdy(state, 1, GameData::SupportType::Full)) {
										state = gd.getDefaultBlockState(fluid.type == level.fluids().lava() ? "minecraft:lava" : "minecraft:water");
									}
								}
								color = MapColors::of(gd, state);
							}
							height += static_cast<double>(y) / static_cast<double>(scale * scale);
							add(color, 1);
						}
					}
				}
				fluidDepth /= scale * scale;
				// Multisets.copyHighestCountFirst: the most seen color, the first seen among equals
				int color = MapColors::NONE, best = 0;
				for (const auto& [c, count] : counts) {
					if (count > best) {
						best  = count;
						color = c;
					}
				}
				MapColors::Brightness brightness;
				if (color == MapColors::WATER) {
					double d   = fluidDepth * 0.1 + ((x + z) & 1) * 0.2;
					brightness = d < 0.5 ? MapColors::Brightness::High : d > 0.9 ? MapColors::Brightness::Low : MapColors::Brightness::Normal;
				} else {
					double d   = (height - prevHeight) * 4.0 / (scale + 4) + (((x + z) & 1) - 0.5) * 0.4;
					brightness = d > 0.6 ? MapColors::Brightness::High : d < -0.6 ? MapColors::Brightness::Low : MapColors::Brightness::Normal;
				}
				prevHeight = height;
				if (z >= 0 && dist < radius * radius && (!outside || ((x + z) & 1) != 0)) {
					changed |= map.updateColor(x, z, MapColors::packed(static_cast<uint8_t>(color), brightness));
				}
			}
		}
	}

	void postProcess(Level& level, ItemStack& stack) {
		const GameData&						gd	  = level.gameData();
		std::optional<std::vector<uint8_t>> value = Components::get(stack, gd, "minecraft:map_post_processing");
		if (!value) return;
		Components::set(stack, gd, "minecraft:map_post_processing", std::nullopt);
		std::optional<int> kind = readVarInt(*value);
		MapData*		   from = data(level, stack);
		if (!kind || !from) return;
		MapData source = *from; // create() may move the maps around
		MapData& to	   = level.server().maps().create();
		to.dimension		 = source.dimension;
		to.trackingPosition	 = source.trackingPosition;
		to.unlimitedTracking = source.unlimitedTracking;
		if (*kind == 0) {
			// MapItemSavedData.locked: the same map, that won't change anymore
			to.centerX	   = source.centerX;
			to.centerZ	   = source.centerZ;
			to.scale	   = source.scale;
			to.locked	   = true;
			to.colors	   = source.colors;
			to.decorations = source.decorations;
		} else {
			// scaled: twice as many blocks per pixel, around the same center
			to.scale = static_cast<int8_t>(std::clamp(source.scale + 1, 0, 4));
			MapData::center(source.centerX, source.centerZ, to.scale, to.centerX, to.centerZ);
		}
		setMapId(stack, gd, to.id);
	}

	namespace {
		bool hasMap(Player& player, const GameData& gd, int id) {
			for (int slot = 5; slot < PlayerInventory::SIZE; slot++) {
				std::optional<int> other = mapId(gd, player.inventory().get(slot));
				if (other && *other == id) return true;
			}
			return false;
		}

		// MapItemSavedData.tickCarriedBy: the players who still carry it, and their markers
		void tickCarriedBy(Level& level, Player& player, MapData& map) {
			const GameData& gd = level.gameData();
			map.holder(player);
			for (size_t i = 0; i < map.holders.size();) {
				std::shared_ptr<Player> holder = map.holders[i].player.lock();
				if (!holder || holder->isDisconnected() || !hasMap(*holder, gd, map.id)) {
					if (holder) map.removeDecoration(holder->getPlayerName());
					map.holders.erase(map.holders.begin() + static_cast<long>(i));
					continue;
				}
				Level* at = holder->level();
				if (at && at->dimensionName() == map.dimension && map.trackingPosition) {
					map.addDecoration(at, "minecraft:player", holder->getPlayerName(), holder->getX(), holder->getZ(), holder->getYaw());
				} else {
					map.removeDecoration(holder->getPlayerName());
				}
				i++;
			}
		}
	} // namespace

	void tickPlayer(Player& player, Level& level) {
		const GameData& gd	   = level.gameData();
		static thread_local std::pair<uint64_t, int> filledId{0, -1};
		if (filledId.first != gd.instanceId()) filledId = {gd.instanceId(), gd.getStaticId("minecraft:item", "minecraft:filled_map")};
		int filled = filledId.second;
		// The held stack of the open menu: a map just taken from the cartography table
		ItemStack& carried = Menus::current(player, level).carried();
		if (carried.item == filled) postProcess(level, carried);
		PlayerInventory& inventory = player.inventory();
		for (int slot = 5; slot < PlayerInventory::SIZE; slot++) {
			if (inventory.get(slot).item != filled) continue;
			if (Components::get(inventory.get(slot), gd, "minecraft:map_post_processing")) {
				ItemStack stack = inventory.get(slot);
				postProcess(level, stack);
				inventory.set(slot, stack);
			}
			MapData* map = data(level, inventory.get(slot));
			if (!map) continue;
			// MapItem.inventoryTick
			tickCarriedBy(level, player, *map);
			if (!map->locked && (slot == player.handSlot(0) || slot == PlayerInventory::OFFHAND)) update(level, player, *map);
			// ServerPlayer.synchronizeSpecialItemUpdates
			if (player.isDisconnected()) continue;
			std::optional<std::vector<uint8_t>> packet = map->nextUpdate(map->holder(player));
			if (!packet) continue;
			Buffer buf;
			buf.writeBytes(*packet);
			Packet::send(player.shared_from_this(), PacketId::Play::Clientbound::MAP_ITEM_DATA, buf, player.server());
		}
	}
} // namespace Maps
