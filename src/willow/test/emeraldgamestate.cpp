#include "../EmeraldGameState.h"
#include <mgba/core/core.h>
#include <mgba-util/sha1.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::cerr << "Failed line " << __LINE__ << ": " << #c << '\n'; std::abort(); } } while (0)

namespace Willow {
namespace {
std::string sha1Hex(const Bytes& bytes) {
	uint8_t digest[20];
	sha1Buffer(bytes.data(), bytes.size(), digest);
	static const char hex[] = "0123456789abcdef";
	std::string result;
	for (uint8_t byte : digest) {
		result += hex[byte >> 4];
		result += hex[byte & 15];
	}
	return result;
}

// Reads JSON the way the old QJsonValue checks did: a missing key or wrong
// type yields an empty value rather than an exception.
struct V {
	Json j;
	std::vector<V> items;
	V(Json value = Json()) : j(std::move(value)) {}
	V value(const char* key) const { return j.is_object() && j.contains(key) ? V(j[key]) : V(); }
	V toObject() const { return j.is_object() ? *this : V(Json::object()); }
	V toArray() const {
		V result(j.is_array() ? j : Json::array());
		for (const auto& item : result.j) result.items.emplace_back(item);
		return result;
	}
	bool toBool(bool fallback = false) const { return j.is_boolean() ? j.get<bool>() : fallback; }
	int toInt(int fallback = 0) const { return j.is_number() ? j.get<int>() : fallback; }
	V first() const { return j.is_array() && !j.empty() ? V(j.front()) : V(); }
	V last() const { return j.is_array() && !j.empty() ? V(j.back()) : V(); }
	size_t size() const { return j.size(); }
	bool isEmpty() const { return j.empty(); }
	bool contains(int value) const {
		for (const auto& item : j) if (item == value) return true;
		return false;
	}
	bool contains(const char* key) const { return j.is_object() && j.contains(key); }
	std::vector<V>::const_iterator begin() const { return items.begin(); }
	std::vector<V>::const_iterator end() const { return items.end(); }
	bool operator==(const V& other) const { return j == other.j; }
	template<typename T> bool operator==(const T& other) const { return j == other; }
};
}

struct EmeraldGameStateFixture {
	static void checkIdentification() {
		CHECK(EmeraldGameState::supportsSha1(EmeraldGameState::romSha1()));
		CHECK(EmeraldGameState::supportsSha1("4c743011d7f9af0fbc1ef1de7bff157dde718f56"));
		CHECK(!EmeraldGameState::supportsSha1("11b20175dcf8f33058aa5af4571b0fe9758a82a3"));
		CHECK(!EmeraldGameState::supportsSha1("unknown"));
		static Bytes bytes(0x1000);
		std::fill(bytes.begin(), bytes.end(), 0);
		std::memcpy(bytes.data() + 0xA0, "POKEMON EMER", 12);
		std::memcpy(bytes.data() + 0xAC, "BPEE", 4);
		const auto pristine = sha1Hex(bytes);
		mCore core{};
		core.platform = [](const mCore*) { return mPLATFORM_GBA; };
		core.listMemoryBlocks = [](const mCore*, const mCoreMemoryBlock** out) -> size_t {
			static mCoreMemoryBlock block{}; block.id = 1; block.internalName = "cart0"; *out = &block; return 1;
		};
		core.getMemoryBlock = [](mCore*, size_t, size_t* size) -> void* { *size = bytes.size(); return bytes.data(); };
		bytes[0xC4] = 3; bytes[0xC6] = 5; bytes[0xC8] = 1;
		EmeraldGameState game; game.identify(&core);
		CHECK(game.m_normalizedSha1 == pristine); CHECK(game.m_sha1 != pristine);
		CHECK(bytes[0xC4] == 3 && bytes[0xC6] == 5 && bytes[0xC8] == 1);
		CHECK(!game.supported()); // A matching header still cannot enable decoding.
		CHECK(!game.companion(&core, 1)["supported"].get<bool>());
		static Bytes partyMemory(0x40000);
		core.listMemoryBlocks = [](const mCore*, const mCoreMemoryBlock** out) -> size_t {
			static mCoreMemoryBlock blocks[2] { };
			blocks[0].internalName = "wram";
			blocks[1].internalName = "iwram";
			*out = blocks;
			return 2;
		};
		core.getMemoryBlock = [](mCore*, size_t, size_t* size) -> void* {
			*size = partyMemory.size();
			return partyMemory.data();
		};
		for (const auto& [hash, base] :
		     std::vector<std::pair<std::string, int>> { { "41cb23d8dccc8ebd7c649cd8fbb58eeace6e2fdc", 0x24284 },
		                                                { "574fa542ffebb14be69902d1d36f1ec0a4afd71e", 0x24284 },
		                                                { "f28b6ffc97847e94a6c21a63cacf633ee5c8df1e", 0x4360 },
		                                                { "3ccbbd45f8553c36463f13b938e833f652b793e4", 0x4360 } }) {
			game.m_normalizedSha1 = hash;
			partyMemory[base + 19] = 2;
			partyMemory[base + 28] = partyMemory[base + 32] = 25;
			const auto view = game.companion(&core, 1);
			CHECK(view["party_only"] == true && view["party"]["members"][0]["species_id"] == 25);
			CHECK(!game.supported());
		}
		bytes[0x100] = 1; game.identify(&core);
		CHECK(game.m_normalizedSha1 != pristine); CHECK(!game.supported());
	}
	static void checkSnapshot(const char* romPath, const char* ramPath, const char* internalPath) {
		auto load = [](const char* path) {
			std::ifstream file(path, std::ios::binary);
			CHECK(file);
			return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		};
		EmeraldGameState game;
		static Bytes rom;
		rom = load(romPath);
		CHECK(rom.size() == 0x1000000);
		mCore core{};
		core.platform = [](const mCore*) { return mPLATFORM_GBA; };
		core.listMemoryBlocks = [](const mCore*, const mCoreMemoryBlock** out) -> size_t {
			static mCoreMemoryBlock block{}; block.id = 1; block.internalName = "cart0"; *out = &block; return 1;
		};
		core.getMemoryBlock = [](mCore*, size_t, size_t* size) -> void* { *size = rom.size(); return rom.data(); };
		game.identify(&core);
		CHECK(game.supported());
		game.setSnapshot(rom, load(ramPath), load(internalPath), 1);
		CHECK(game.hasSnapshot()); CHECK(game.ready()); CHECK(game.condition("overworld_ready"));
		const auto state = V(game.state());
		const auto map = state.value("map").toObject(); const auto player = game.position();
		CHECK(player.x >= 0 && player.x < map.value("width").toInt());
		CHECK(player.y >= 0 && player.y < map.value("height").toInt());
		CHECK(game.tile(player) >= 0); CHECK(game.behavior(game.tile(player) & 0x3FF) >= 0);
		const auto members = state.value("party").toObject().value("members").toArray(); CHECK(!members.isEmpty());
		for (const auto& member : members) {
			const auto mon = member.toObject();
			CHECK(mon.value("available").toBool(true)); CHECK(mon.contains("species_id"));
			CHECK(mon.value("hp").toInt() <= mon.value("max_hp").toInt());
		}
		std::cout << state.j.dump() << '\n';
	}
	Bytes rom = Bytes(0x1000), ram = Bytes(0x40000), internal = Bytes(0x8000);
	EmeraldGameState game;
	uint64_t frame = 10;
	void put(uint32_t a, uint32_t value, int len = 4) {
		Bytes* bytes = a >= 0x08000000 ? &rom : a >= 0x03000000 ? &internal : &ram;
		uint32_t base = a >= 0x08000000 ? 0x08000000 : a >= 0x03000000 ? 0x03000000 : 0x02000000;
		for (int i = 0; i < len; ++i) (*bytes)[a - base + i] = uint8_t(value >> (i * 8));
	}
	void tile(int x, int y, int value) { put(0x02001000 + ((y + 7) * 23 + x + 7) * 2, value, 2); }
	void position(int x, int y) { put(0x02037360, x + 7, 2); put(0x02037362, y + 7, 2); }
	void sync() { game.setSnapshot(rom, ram, internal, frame++); }
	EmeraldGameStateFixture() {
		game.m_supported = true; game.m_sha1 = EmeraldGameState::romSha1();
		put(0x03005D8C, 0x02020000); put(0x03005D90, 0x02028000);
		put(0x02020004, 0x0201, 2);
		put(0x030022C4, 0x08085E5D);
		put(0x02037318, 0x08000100); put(0x08000100, 8); put(0x08000104, 8);
		put(0x08000110, 0x08000200); put(0x08000210, 0x08000400);
		put(0x03005DC0, 23); put(0x03005DC4, 22); put(0x03005DC8, 0x02001000);
		put(0x02037350, 1, 1); put(0x02037352, 1, 1); put(0x02037368, 4, 1);
		put(0x02037590, 1, 1); position(1, 1);
		sync();
	}
};
}

int main(int argc, char** argv) {
	using namespace Willow;
	EmeraldGameStateFixture::checkIdentification();
	if (argc == 4) { EmeraldGameStateFixture::checkSnapshot(argv[1], argv[2], argv[3]); return 0; }
	EmeraldGameStateFixture f;
	CHECK(f.game.ready()); CHECK(f.game.position() == Point(1, 1)); CHECK(f.game.mapId() == 0x0102);
	CHECK(V(f.game.state()).value("player").toObject().value("facing") == "east");
	CHECK(f.game.condition("overworld_ready"));
	// A stable overworld callback alone cannot certify movement during animation.
	for (int lock = 0; lock < 3; ++lock) {
		if (lock == 0)
			f.put(0x02037590, 0x41, 1); // forced movement
		if (lock == 1)
			f.put(0x02037350, 3, 1); // single movement animation
		if (lock == 2)
			f.put(0x02037593, 2, 1); // tile transition / ledge hop
		f.sync();
		CHECK(!f.game.condition("overworld_ready"));
		CHECK(!V(f.game.state()).value("movement_available").toBool());
		AIStateAction locked;
		CHECK(!locked.startMove(f.game, { 3, 1 }, 100));
		f.put(0x02037590, 1, 1);
		f.put(0x02037350, 1, 1);
		f.put(0x02037593, 0, 1);
	}
	f.sync();
	CHECK(f.game.condition("overworld_ready"));
	AIStateAction interrupted;
	CHECK(interrupted.startMove(f.game, { 3, 1 }, 100));
	f.put(0x02037590, 0x41, 1);
	f.sync();
	CHECK(interrupted.tick(f.game, 0));
	CHECK(V(interrupted.result()).value("reason") == "movement_restricted");
	CHECK(interrupted.keys() == 0);
	f.put(0x02037590, 1, 1);
	f.sync();
	// Block the direct route; BFS must go around it using the live grid.
	f.tile(2, 1, 0x400); f.sync();
	CHECK(!f.game.canWalk({1,1}, {2,1}));
	auto route = f.game.pathTo({3,1}); CHECK(route.size() == 4); CHECK(route.front() != Point(2,1));
	// Dynamic save pointers are resolved from the same copied frame.
	f.put(0x02021004, 0x0403, 2); f.put(0x03005D8C, 0x02021000);
	CHECK(f.game.mapId() == 0x0102); // Live mutations cannot tear the captured frame.
	CHECK(V(f.game.state()).value("frame") == V(f.game.localMap(2)).value("frame"));
	f.sync();
	CHECK(f.game.mapId() == 0x0304);
	f.put(0x03005D8C, 0xFFFFFFFF); f.sync(); CHECK(!f.game.ready());
	f.put(0x03005D8C, 0x02020000); f.sync();
	// Bad collision pointers must fail closed, including integer overflow.
	f.put(0x03005DC8, 0xFFFFFFFE); f.sync(); CHECK(f.game.pathTo({3,1}).empty());
	f.put(0x03005DC8, 0x02001000); f.tile(2,1,0); f.sync();
	AIStateAction move;
	CHECK(move.startMove(f.game, {3,1}, 100)); CHECK(move.keys() == 16);
	f.position(2,1); f.put(0x02037593,1,1); f.sync();
	CHECK(!move.tick(f.game,0)); CHECK(move.keys() == 0);
	f.put(0x02037593,0,1); f.sync(); CHECK(!move.tick(f.game,0)); CHECK(move.keys() == 16);
	f.position(3,1); f.sync(); CHECK(move.tick(f.game,0)); CHECK(V(move.result()).value("completed").toBool()); CHECK(move.keys() == 0);
	// Encounters, dialogue, script locks and human keys release immediately.
	for (int mode = 0; mode < 4; ++mode) {
		f.position(1,1); f.put(0x030026F9,0,1); f.put(0x020375BC,0,1); f.put(0x03000F2C,0,1); f.sync();
		CHECK(move.startMove(f.game,{3,1},100));
		if (mode == 0) f.put(0x030026F9,2,1);
		if (mode == 1) f.put(0x020375BC,1,1);
		if (mode == 2) f.put(0x03000F2C,1,1);
		f.sync(); CHECK(move.tick(f.game,mode == 3 ? 1 : 0)); CHECK(move.keys() == 0); CHECK(!V(move.result()).value("completed").toBool());
	}
	f.put(0x03000F2C,0,1); f.sync(); CHECK(move.startMove(f.game,{3,1},100));
	for (int i=0; i<59; ++i) { f.sync(); CHECK(!move.tick(f.game,0)); }
	f.sync(); CHECK(move.tick(f.game,0)); CHECK(V(move.result()).value("reason") == "position_unchanged");
	CHECK(move.startMove(f.game,{3,1},100)); f.put(0x02020005,3,1); f.sync();
	CHECK(move.tick(f.game,0)); CHECK(V(move.result()).value("reason") == "map_transition");
	AIStateAction wait; wait.startWait(f.game,"overworld_ready",10,2);
	f.sync(); CHECK(!wait.tick(f.game,0)); f.sync(); CHECK(wait.tick(f.game,0)); CHECK(V(wait.result()).value("reason") == "condition_met");
	f.put(0x030026F9,2,1); f.put(0x030022C4,0x08038421);
	f.put(0x0202406C,2,1); f.put(0x02024077,1,1); f.put(0x02024068,1);
	f.put(0x03005D60,0x08057589); f.sync(); CHECK(f.game.battleMenuReady());
	f.put(0x03005D60,0); f.sync(); wait.startWait(f.game,"battle_menu_ready",2,1);
	f.sync(); CHECK(!wait.tick(f.game,0)); f.sync(); CHECK(wait.tick(f.game,0)); CHECK(V(wait.result()).value("reason") == "timeout");
	f.put(0x030022C4,0x08085E5D);
	// Bag quantities use the captured SaveBlock2 encryption key.
	f.put(0x020280AC,0x12345678); f.put(0x02020560,13,2); f.put(0x02020562,5 ^ 0x5678,2); f.sync();
	CHECK(V(f.game.state()).value("inventory").toObject().value("items").toArray().first().toObject().value("quantity") == 5);
	f.put(0x02021270,0x10,1); f.sync();
	CHECK(V(f.game.state()).value("quest_flags").toObject().value("ids").toArray().contains(4));
	// A decrypted Pokemon is accepted only when all secure blocks checksum.
	f.put(0x020244E9,1,1); f.put(0x020244EC,0); f.put(0x020244F0,0);
	f.put(0x0202450C,25 | (7 << 16)); f.put(0x02024518,33); f.put(0x02024520,10);
	f.put(0x02024508,25+7+33+10,2); f.put(0x02024542,20,2); f.put(0x02024544,30,2); f.sync();
	auto mon = V(f.game.state()).value("party").toObject().value("members").toArray().first().toObject();
	CHECK(mon.value("species_id") == 25); CHECK(mon.value("hp") == 20); CHECK(mon.value("moves").toArray().first().toObject().value("id") == 33);
	f.put(0x02024508,0,2); f.sync();
	CHECK(!V(f.game.state()).value("party").toObject().value("members").toArray().first().toObject().value("available").toBool(true));
	int physical[4] = {0,1,2,3}, personality = 0;
	do {
		const uint32_t blocks[4][3] = {{25 | (7 << 16), 0, 0}, {33, 0, 10}, {0,0,0}, {0,0,0}};
		uint32_t key = uint32_t(personality) ^ 0x12345678;
		f.put(0x020244EC,personality); f.put(0x020244F0,0x12345678); f.put(0x02024508,75,2);
		for (int block=0; block<4; ++block) for (int word=0; word<3; ++word)
			f.put(0x0202450C + block*12 + word*4, blocks[physical[block]][word] ^ key);
		f.sync();
		auto decoded = V(f.game.state()).value("party").toObject().value("members").toArray().first().toObject();
		CHECK(decoded.value("species_id") == 25); CHECK(decoded.value("held_item_id") == 7);
		CHECK(decoded.value("moves").toArray().first().toObject().value("id") == 33);
		CHECK(decoded.value("moves").toArray().first().toObject().value("pp") == 10);
		++personality;
	} while (std::next_permutation(physical, physical+4));
	CHECK(personality == 24);
	// Live objects block both their current and reserved previous positions.
	f.put(0x030026F9,0,1); f.put(0x02020005,2,1); f.position(1,1);
	uint32_t npc = 0x02037350 + 36;
	f.put(npc,1,1); f.put(npc+9,2,1); f.put(npc+10,1,1);
	f.put(npc+16,9,2); f.put(npc+18,8,2); f.put(npc+20,9,2); f.put(npc+22,8,2); f.sync();
	CHECK(!f.game.canWalk({1,1},{2,1}));
	CHECK(V(f.game.localMap(2)).value("npcs").toArray().size() == 1);
	// Potential trainer sightlines are live route hazards, including rotation.
	f.put(npc + 7, 1, 1);
	f.put(npc + 29, 2, 1);
	f.sync();
	CHECK(f.game.trainerRisk({ 3, 1 }));
	CHECK(!f.game.trainerRisk({ 3, 2 }));
	CHECK(f.game.pathTo({ 3, 1 }).empty());
	CHECK(!f.game.pathTo({ 3, 1 }, 16, false).empty());
	const auto safeRoute = f.game.pathTo({ 4, 2 });
	CHECK(!safeRoute.empty());
	CHECK(safeRoute.size() > f.game.pathTo({ 4, 2 }, 16, false).size());
	for (const auto& point : safeRoute)
		CHECK(!f.game.trainerRisk(point));
	CHECK(V(f.game.localMap(2)).value("npcs").toArray().first().toObject().value("trainer_range") == 2);
	f.put(npc + 7, 0, 1);
	f.sync();
	CHECK(move.startMove(f.game, { 3, 1 }, 100));
	f.put(npc + 7, 1, 1);
	f.put(npc + 16, 8, 2);
	f.put(npc + 18, 10, 2);
	f.sync();
	CHECK(move.tick(f.game, 0));
	CHECK(V(move.result()).value("reason") == "trainer_sightline");
	CHECK(move.keys() == 0);
	f.put(npc,0,1); f.sync(); CHECK(move.startMove(f.game,{3,1},100));
	f.tile(2,1,0x400); f.sync(); CHECK(move.tick(f.game,0)); CHECK(V(move.result()).value("reason") == "blocked");
	f.put(0x08000402,0x38,2); f.tile(2,1,1); f.put(0x08000404,0x61,2); f.tile(1,2,2);
	f.put(0x0203731C,0x08000600); f.put(0x08000601,1,1); f.put(0x08000608,0x08000700);
	f.put(0x08000700,1,2); f.put(0x08000702,2,2); f.put(0x08000706,4,1); f.put(0x08000707,3,1); f.sync();
	bool ledge = false, ladder = false;
	for (const auto& value : V(f.game.localMap(2)).value("tiles").toArray()) {
		auto t = value.toObject(); ledge |= t.value("one_way_ledge") == "east"; ladder |= t.value("ladder").toBool();
	}
	CHECK(ledge && ladder); CHECK(!f.game.canWalk({1,1},{2,1}));
	auto exit = V(f.game.localMap(2)).value("exits").toArray().first().toObject();
	CHECK(exit.value("x") == 1); CHECK(exit.value("destination").toObject().value("map_group") == 3);
	// Ledges are directional, two-tile edges; landing occupancy is checked.
	CHECK(f.game.canWalk({1,1},{3,1})); CHECK(!f.game.canWalk({3,1},{1,1}));
	CHECK(f.game.pathTo({3,1}).front() == Point(3,1));
	CHECK(move.startMove(f.game,{3,1},100));
	f.position(2,1); f.put(0x02037593,1,1); f.sync(); CHECK(!move.tick(f.game,0)); CHECK(!move.keys());
	f.position(3,1); f.put(0x02037593,0,1); f.sync(); CHECK(move.tick(f.game,0)); CHECK(V(move.result()).value("completed").toBool());
	f.tile(3,1,0x400); f.sync(); CHECK(!f.game.canWalk({1,1},{3,1})); f.tile(3,1,0);
	// A collision door is allowed only northward, as the requested destination,
	// and only with a matching warp event.
	f.put(0x08000406,0x69,2); f.tile(1,2,0x403); f.sync();
	CHECK(f.game.canWalk({1,3},{1,2},true)); CHECK(!f.game.canWalk({1,3},{1,2})); CHECK(!f.game.canWalk({1,1},{1,2},true));
	f.put(0x08000601,0,1); f.sync(); CHECK(!f.game.canWalk({1,3},{1,2},true));
	// Player battlers need not have IDs 0 and 2. Stale controller pointers do
	// not certify readiness, and target IDs are resolved through positions.
	EmeraldGameStateFixture b;
	b.put(0x030026F9,2,1); b.put(0x030022C4,0x08038421); b.put(0x0202406C,2,1);
	b.put(0x02024076,1,1); b.put(0x02024077,0,1); b.put(0x03005D64,0x08057589); b.sync();
	CHECK(!b.game.battleMenuReady()); b.put(0x02024068,2); b.sync(); CHECK(b.game.battleMenuReady());
	CHECK(V(b.game.state()).value("menu").toObject().value("battler_id") == 1);
	b.put(0x02037FDB,0x80,1); b.sync(); CHECK(!b.game.battleMenuReady()); b.put(0x02037FDB,0,1);
	b.put(0x020244AD,4,1); b.sync(); CHECK(!b.game.battleMenuReady()); b.put(0x020244AD,0,1);
	b.put(0x03005D64,0x08057BFD); b.put(0x020244B1,2,1);
	b.put(0x0202326C,55,2); b.put(0x02023272,12,1); b.put(0x02023276,25,1); b.sync();
	CHECK(b.game.condition("battle_move_ready"));
	auto selected = V(b.game.state()).value("menu").toObject().value("selected_move").toObject(); CHECK(selected.value("id") == 55); CHECK(selected.value("pp") == 12);
	b.put(0x03005D64,0x08057825); b.put(0x03005D74,0,1); b.sync(); CHECK(b.game.condition("battle_target_ready"));
	CHECK(V(b.game.state()).value("menu").toObject().value("target").toObject().value("side") == "opponent");
	b.put(0x03005D74,3,1); b.sync(); CHECK(!V(b.game.state()).value("menu").toObject().value("target_available").toBool());
	b.put(0x020240AC,20,2); b.put(0x020240B0,30,2); b.put(0x020240D4,3); b.put(0x0202409D,8,1); b.sync();
	auto battler = V(b.game.state()).value("battle").toObject().value("battlers").toArray().first().toObject();
	b.put(0x02024084, 25, 2);
	b.put(0x020240CC, 0x12345678);
	b.put(0x020240D8, 0x1234567F);
	b.sync();
	CHECK(b.game.state()["battle"]["battlers"][0]["shiny"] == true);
	b.put(0x020240D8, 0x12345670);
	b.sync();
	CHECK(b.game.state()["battle"]["battlers"][0]["shiny"] == false);
	CHECK(battler.value("hp") == 20); CHECK(battler.value("confusion_turns") == 3); CHECK(battler.value("stat_changes").toObject().value("attack") == 2);
	b.put(0x020240AC,31,2); b.sync(); CHECK(!V(b.game.state()).value("battle").toObject().value("battlers").toArray().first().toObject().value("available").toBool());
	b.put(0x0202406C,5,1); b.sync(); CHECK(!b.game.condition("battle_target_ready"));
	b.put(0x030022C4,0x081AAD5D); b.put(0x0203CE5D,2,1); b.put(0x0203CE64,3,2); b.sync();
	CHECK(V(b.game.state()).value("menu").toObject().value("kind") == "bag"); CHECK(V(b.game.state()).value("menu").toObject().value("cursor") == 3);
	b.put(0x030022C4,0x081B01B1); b.put(0x0203CED1,4,1); b.sync(); CHECK(V(b.game.state()).value("menu").toObject().value("selected_party_slot") == 4);
	// Preserve messages across subsequent observations, never stale buffers.
	EmeraldGameStateFixture e;
	e.put(0x02021FC4,0xFFA1BB,3); e.sync(); CHECK(V(e.game.state()).value("recent_events").toArray().isEmpty());
	e.put(0x020201B0,0x02021FC6); e.put(0x020201CB,1,1); e.put(0x020201CC,1,1); e.sync();
	CHECK(V(e.game.state()).value("recent_events").toArray().first().toObject().value("text") == "A0");
	e.sync(); CHECK(V(e.game.state()).value("recent_events").toArray().size() == 1);
	e.put(0x020201CB,0,1); e.put(0x03005E00,0x0809FA35); e.put(0x03005E04,1,1); e.put(0x0203761C,0x080A02D9); e.sync();
	CHECK(V(e.game.state()).value("recent_events").toArray().size() == 1); // Stale save callback alone is insufficient.
	e.put(0x03005DF4,0x0809FE45); e.sync();
	CHECK(V(e.game.state()).value("recent_events").toArray().last().toObject().value("type") == "save_confirmed");
	e.sync(); CHECK(V(e.game.state()).value("recent_events").toArray().size() == 2);
	e.put(0x03005E04,0,1); e.frame = 1; e.sync(); CHECK(V(e.game.state()).value("recent_events").toArray().isEmpty());
	e.put(0x020201CB,1,1);
	for (int i = 0; i < 20; ++i) { e.put(0x02021FC4,0xBB + i,1); e.sync(); }
	CHECK(V(e.game.state()).value("recent_events").toArray().size() == 16);
	e.put(0x02021FC4,0xBB0001FC); e.put(0x02021FC8,0xFF,1); e.sync();
	CHECK(V(e.game.state()).value("recent_events").toArray().last().toObject().value("text") == "A");
	e.put(0x020201CB,0,1); e.put(0x02021270 + 0x867 / 8,1 << (0x867 % 8),1); e.sync();
	CHECK(V(e.game.state()).value("story_progress").toObject().value("badge_count") == 1);
	CHECK(V(e.game.state()).value("story_progress").toObject().value("badges").toArray().first() == "Stone");
	e.put(0x02028028, 5, 1);
	e.put(0x0202805C, 7, 1);
	e.put(0x0202808C, 0xFF, 1); // Ignore bits after National Dex #386.
	e.sync();
	CHECK(e.game.state()["pokedex"]["owned"] == 2);
	CHECK(e.game.state()["pokedex"]["seen"] == 5);
	// Wrong ROM checksum never enables the decoder, even on the GBA platform.
	mCore core{};
	core.platform = [](const mCore*) { return mPLATFORM_GBA; };
	core.listMemoryBlocks = [](const mCore*, const mCoreMemoryBlock**) -> size_t { return 0; };
	EmeraldGameState unsupported; unsupported.identify(&core);
	CHECK(!unsupported.supported()); CHECK(!V(unsupported.state()).value("supported").toBool());
	std::cout << "PASS: frame snapshots, dynamic pointers, live collision routing, interruption, timeout, inventory and party checksums\n";
}
