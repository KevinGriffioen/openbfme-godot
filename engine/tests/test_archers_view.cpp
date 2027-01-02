// OpenBFME unit tests. GPL-3.0.
// Archers and a wall between them and their victim: they walk around it in both modes, they do not end up on top of it. The retail case SKIPs without the game.
#include "HordeCompleteTestUtil.h"
#include "PathfindTestUtil.h"
#include "StartTestUtil.h"
#include "doctest.h"

#include "GameEngineDevice/Win32Device/Common/Win32BIGFileSystem.h"

#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/PlayerTemplate.h"
#include "Common/Thing/ThingFactory.h"
#include "GameClient/GUI/Skirmish/IniSkirmishSetupSource.h"
#include "GameClient/LiveGame.h"
#include "GameLogic/AI/AIPathfind.h"
#include "GameLogic/AI/AIWorld.h"
#include "GameLogic/Map/TerrainLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/NewGame/NewGame.h"
#include "GameLogic/Object/Object.h"
#include "GameLogic/System/ShroudManager.h"
#include "Libraries/WWVegas/WW3D2/assetmgr.h"

#include <memory>
#include <string>

namespace
{
int losFactionIndex(const PlayerTemplateStore &store, const std::string &name)
{
	for (int i = 0; i < store.getPlayerTemplateCount(); ++i)
	{
		if (store.getNthPlayerTemplate(i)->getName() == name)
		{
			return i;
		}
	}
	return -1;
}

Player *losPlayerAtStart(GameLogic &logic, int start)
{
	for (int i = 0; i < logic.players().getPlayerCount(); ++i)
	{
		Player *p = logic.players().getNthPlayer(i);
		if (p && p->getPlayerTemplate() && p->getPlayerTemplate()->m_playableSide && p->getMultiplayerStartIndex() == start)
		{
			return p;
		}
	}
	return nullptr;
}

// a two-player skirmish (Men at start 0, Mordor at start 1) on a retail map
struct LosGame
{
	NewGameStart start{ RandomAlgorithm::ZH_CarryChain };
	std::unique_ptr<ArchiveW3DFileSource> source;
	std::unique_ptr<WW3DAssetManager> assets;
	std::unique_ptr<LiveGame> game;
	Player *men = nullptr;
	SimulationProfile profile = SimulationProfile::Faithful;
	Player *mordor = nullptr;

	bool load(starttest::Shared &s, const char *map, std::string &error)
	{
		static std::vector<MapCacheEntry> cache;
		if (cache.empty() && !IniSkirmishSetupSource::loadMapCache(*s.mount->fs, cache, &error))
		{
			return false;
		}
		NewGameMessage m;
		m.game.mapName = map;
		m.game.seed = 2;
		m.game.simulationProfile = profile;
		m.game.startingCash = 1500;
		const char *factions[2] = { "FactionMen", "FactionMordor" };
		for (int i = 0; i < 2; ++i)
		{
			SkirmishGameSlot &slot = m.game.slots[i];
			slot.state = SLOT_PLAYER;
			slot.name = i == 0 ? u"Player0" : u"Player1";
			slot.playerTemplate = losFactionIndex(s.world->playerTemplates(), factions[i]);
			slot.startPos = i;
			slot.color = i;
			slot.teamNumber = i;
		}
		if (!NewGame::prepareNewGame(m, s.world->playerTemplates(), s.settings, cache, RandomAlgorithm::ZH_CarryChain, start, &error))
		{
			return false;
		}
		source = std::make_unique<ArchiveW3DFileSource>(*s.mount->fs);
		assets = std::make_unique<WW3DAssetManager>(*source);
		game = std::make_unique<LiveGame>(*s.world, *s.mount->fs, *assets, s.options);
		LiveGame::Options o;
		o.start = &start;
		o.simulationProfile = profile;
		if (!game->load(o, &error))
		{
			return false;
		}
		men = losPlayerAtStart(game->logic(), 0);
		mordor = losPlayerAtStart(game->logic(), 1);
		if (men && mordor && game->logic().shroud())
		{
			// the shroud would hide the far side of the hill from both players as well; revealed, only the line of sight decides
			game->logic().shroud()->revealMapForPlayerPermanently(men->getPlayerIndex());
			game->logic().shroud()->revealMapForPlayerPermanently(mordor->getPlayerIndex());
		}
		return men && mordor;
	}
};

const char *const kMap = "maps/map mp tournament rhudaur/map mp tournament rhudaur.map";

Object *placeAt(GameLogic &logic, const char *tmpl, Player *owner, float x, float y)
{
	Object *o = logic.newObject(logic.things().findTemplate(tmpl), owner->getDefaultTeam(), {});
	REQUIRE(o != nullptr);
	const Coord3D p{ x, y, logic.getGroundHeight(x, y) };
	o->setPosition(&p);
	testutil::completeHorde(o); // a horde makes its members where it stands (onBuildComplete, RW 0x8718ED)
	return o;
}

// in reach within 160 of the victim
struct Reach : PathfindAttackRange
{
	Coord3D victim{};
	bool inRangeFrom(const Coord3D &from, float extra) const override
	{
		const float dx = from.x - victim.x, dy = from.y - victim.y;
		return dx * dx + dy * dy + extra * extra <= 160.0f * 160.0f;
	}
	bool inRangeFromTo(const Coord3D &from, const Coord3D &victimPos, float extra) const override { (void)victimPos; return inRangeFrom(from, extra); }
	float attackDistance() const override { return 160.0f; }
};
} // namespace

TEST_CASE("archers view: the search for a place to shoot from goes on around a long wall in both modes")
{
	using namespace pathtest;
	for (bool uber : { false, true })
	{
		CAPTURE(uber);
		SyntheticTerrain terrain(64, 64);
		TestWorld world;
		TestObject archer, victim, wall;
		archer.id = 3;
		archer.pos = Coord3D{ 325.0f, 255.0f, 0.0f };
		archer.mobile = true;
		archer.kinds.insert(PK_ATTACK_NEEDS_LINE_OF_SIGHT);
		victim.id = 5;
		victim.pos = Coord3D{ 325.0f, 385.0f, 0.0f };
		victim.mobile = true;
		victim.team = 1;
		wall.id = 7;
		wall.pos = Coord3D{ 325.0f, 325.0f, 0.0f };
		wall.structure = true;
		wall.team = 2;
		wall.geometry.type = PATHFIND_GEOMETRY_BOX;
		wall.geometry.majorRadius = 150.0f;
		wall.geometry.minorRadius = 15.0f;
		for (TestObject *o : { &archer, &victim, &wall })
		{
			world.objects[o->id] = o;
		}
		PathfindConfig cfg = testConfig();
		cfg.attackUsesLineOfSight = true;
		Pathfinder pf(cfg, &world);
		pf.newMap(terrain);
		pf.setUberLimits(uber);
		pf.addObjectToPathfindMap(wall);
		Reach reach;
		reach.victim = victim.pos;
		bool fallback = true;
		std::unique_ptr<Path> p(pf.findAttackPath(&archer, groundLoco(), &archer.pos, &victim, &victim.pos, 0.0f, reach, false, &fallback));
		REQUIRE(p != nullptr);
		CHECK_FALSE(fallback); // Enhanced gave up after 256 cells: the closest cell, at the wall
		const Coord3D end = *p->getLastNode()->getPosition();
		CHECK_FALSE(pf.isAttackViewBlockedByObstacle(archer, end, &victim, victim.pos));
	}
}

TEST_CASE("archers view retail: a battalion ordered to shoot over a castle wall walks around it, in both modes, and never stands on it")
{
	OPENBFME_REQUIRE_START(s);
	for (SimulationProfile profile : { SimulationProfile::Faithful, SimulationProfile::Uber })
	{
		CAPTURE((int)profile);
		LosGame g;
		g.profile = profile;
		std::string error;
		REQUIRE_MESSAGE(g.load(*s, kMap, error), error);
		GameLogic &logic = g.game->logic();
		for (int i = -1; i <= 1; ++i)
		{
			const float x = 3950.0f + 176.0f * (float)i;
			REQUIRE_MESSAGE(g.game->createObject("GondorCastleWall", g.mordor->getPlayerIndex(), Coord3D{ x, 1680.0f, logic.getGroundHeight(x, 1680.0f) }, 1.5707964f, &error) != nullptr, error);
		}
		g.game->advance(0.4);
		Object *archers = placeAt(logic, "GondorArcherHorde", g.men, 3950.0f, 1590.0f), *orcs = placeAt(logic, "MordorFighterHorde", g.mordor, 3950.0f, 1770.0f);
		g.game->advance(0.4);
		archers->getAIUpdateInterface()->aiAttackObject(orcs, CMD_FROM_PLAYER);
		const float ground = logic.getGroundHeight(3950.0f, 1600.0f); // flat here; the wall's top is 53 higher
		int onTop = 0;
		for (int f = 0; f < 40; ++f)
		{
			g.game->advance(0.2);
			for (Object *o = logic.getFirstObject(); o; o = o->getNextObject())
			{
				onTop += o->getTemplate()->getName() == "GondorArcher" && o->getPosition()->z > ground + 25.0f ? 1 : 0;
			}
		}
		CHECK(onTop == 0);
	}
}
