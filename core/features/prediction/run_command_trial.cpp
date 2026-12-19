#include "run_command_trial.h"

#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/functions/entity_system.h"

#include "start_cache.h"
#include <cmath>
#include <cstring>

// solace_fixed.dll 0x18074e450 / 0x180787e90 / 0x1807889e0, see the header. The snapshot list below is solace's, in its
// order (0x18074ec60 .. 0x180751f00); where solace skips an entry when an offset is missing, so does this.

namespace
{
	// ---- client.dll ----

	using RunCommandFn = void(__fastcall*)(void* pServices, CUserCmd* pCommand);
	using ServicesCmdFn = void(__fastcall*)(void* pServices, CUserCmd* pCommand);
	using ServicesFn = void(__fastcall*)(void* pServices);

	constexpr size_t SLOT_RUN_COMMAND = 32;       // [32] = client 0x1808e0420: the game's own PlayerRunCommand (solace's replay mode)
	constexpr size_t SLOT_PREDICTION_START = 47;  // CCSPlayer_MovementServices vtable 0x181c0b928 [47] = client 0x180a71b50
	constexpr size_t SLOT_PREDICTION_FINISH = 48; // [48] = client 0x1808c7850 (m_bHasEverProcessedCommand = 1)

	struct Helpers
	{
		bool Resolved = false;
		bool Valid = false;
		RunCommandFn RunCommand = nullptr;  // solace fn7 (lRam0000000180e99b98)
		int* RandomSeed = nullptr;          // 0x180e99bc0
		void** PredictedPlayer = nullptr;   // 0x180e99bc8
	};

	Helpers& GetHelpers()
	{
		static Helpers helpers;
		if (helpers.Resolved)
			return helpers;

		helpers.Resolved = true;

		// the seven client.dll functions solace requires (0x180757b40 .. 0x180759060); only fn7 is called, the others are
		// what fn7 calls (a build where any of them moved is not the build the runner was written for)
		static const char* required[] = {
			"8B 81 ? ? ? ? 84 D2 74 ? FF C0 89 81 ? ? ? ? C3 83 E8 01 89 81 ? ? ? ? 75 ? 80 B9",
			"48 89 5C 24 ? 57 48 83 EC 20 48 C7 01 00 00 00 00 48 8B FA 48 8B D9 48 85 D2 74 ? 48 8B 02",
			"80 21 FE 44 08 09 41 0F B6 C1 83 F0 01 44 89 81 D8 00 00 00 44 2B C0 C7 81 DC 00 00 00 00 00 00 00 44 89 81 D4 00 00 00 C7 81 E0 00 00 00 00 00 80 3F C3",
			"48 8B C4 53 56 48 81 EC 58 01 00 00 0F 29 78 A8 49 8B F0 48 89 68 10 48 89 78 E8 48 8B F9 4C 89 60 E0 4C 89 68 D8 0F 29 70 B8 44 0F 29 90 78 FF FF FF",
			"48 8B C4 53 56 41 55 48 81 EC E0 00 00 00 44 0F 29 40 A8 45 33 ED 49 8B F0 44 0F 29 48 98 48 8B D9 44 0F 29 50 88",
			"48 8B 11 48 85 D2 74 ? 80 6A ? ? 75 ? 48 8B 05 ? ? ? ? 8B 40 44 89 42 18",
		};

		bool all = true;
		for (const char* pattern : required)
			all = all && Utils::Memory::SignatureScan("client.dll", pattern) != nullptr;

		helpers.RunCommand = reinterpret_cast<RunCommandFn>(Utils::Memory::SignatureScan("client.dll",
			"48 8B C4 53 55 56 57 41 54 41 55 41 56 41 57 48 81 EC B8 00 00 00 8B AA 94 00 00 00 4C 8B EA 0F 29 70 A8 48 8D 50 08 0F 29 78 98 48 8B F9"));

		// "8B3D*????????488B03488BCB": mov edi, [the prediction random seed]
		if (uint8_t* seed = Utils::Memory::SignatureScan("client.dll", "8B 3D ? ? ? ? 48 8B 03 48 8B CB"))
			helpers.RandomSeed = reinterpret_cast<int*>(Utils::Memory::RelativeAddress(seed, 2, 6));

		// "4C8B43384C3905*????????400F94C5": cmp [the predicted player], r8
		if (uint8_t* player = Utils::Memory::SignatureScan("client.dll", "4C 8B 43 38 4C 39 05 ? ? ? ? 40 0F 94 C5"))
			helpers.PredictedPlayer = reinterpret_cast<void**>(Utils::Memory::RelativeAddress(player + 4, 3, 7));

		helpers.Valid = all && helpers.RunCommand && helpers.RandomSeed && helpers.PredictedPlayer && GlobalVars::Base();
		if (!helpers.Valid)
			MESSAGE_ERROR("[prediction] disabled: required helper unavailable (run command %p, seed %p, predicted player %p, all signatures %d)",
				reinterpret_cast<void*>(helpers.RunCommand), reinterpret_cast<void*>(helpers.RandomSeed), reinterpret_cast<void*>(helpers.PredictedPlayer), all ? 1 : 0);

		return helpers;
	}

	// ---- offsets (solace's getters 0x180759300 ..) ----

	uint32_t Off(const char* className, const char* fieldName)
	{
		return SchemaManager::GetOffset(className, fieldName);
	}

	struct Offsets
	{
		bool Resolved = false;

		// pointers
		uint32_t SceneNode = 0, MovementServices = 0, AimPunchServices = 0, WeaponServices = 0, CameraServices = 0, ActiveWeapon = 0;
		uint32_t TickBase = 0, StepSoundTime = 0, LastCommandProcessed = 0;

		// scene node
		uint32_t Origin = 0, Rotation = 0, AbsOrigin = 0, WrappedLocalOrigin = 0, Name = 0, HierarchyAttachName = 0, Parent = 0;
		uint32_t NodeToWorld = 0;

		// the pawn's velocity (the networked one)
		uint32_t AbsVelocity = 0;

		uint32_t ServicesSize = 0, SceneNodeSize = 0;
		bool SizesOk = false;
		bool ControllerOk = false; // the controller is laid out as the game mode's hard offsets (+0x780 ..) expect
	};

	const Offsets& GetOffsets()
	{
		static Offsets o;
		if (o.Resolved)
			return o;

		o.Resolved = true;
		o.SceneNode = Off("C_BaseEntity", "m_pGameSceneNode");
		o.MovementServices = Off("C_BasePlayerPawn", "m_pMovementServices");
		o.AimPunchServices = Off("C_CSPlayerPawn", "m_pAimPunchServices");
		o.WeaponServices = Off("C_BasePlayerPawn", "m_pWeaponServices");
		o.CameraServices = Off("C_BasePlayerPawn", "m_pCameraServices");
		o.ActiveWeapon = Off("CPlayer_WeaponServices", "m_hActiveWeapon");
		o.TickBase = Off("CBasePlayerController", "m_nTickBase");
		o.StepSoundTime = Off("CPlayer_MovementServices_Humanoid", "m_flStepSoundTime");
		o.LastCommandProcessed = Off("CPlayer_MovementServices", "m_nLastCommandNumberProcessed");
		o.Origin = Off("CGameSceneNode", "m_vecOrigin");
		o.Rotation = Off("CGameSceneNode", "m_angRotation");
		o.AbsOrigin = Off("CGameSceneNode", "m_vecAbsOrigin");
		o.WrappedLocalOrigin = Off("CGameSceneNode", "m_vecWrappedLocalOrigin");
		o.Name = Off("CGameSceneNode", "m_name");
		o.HierarchyAttachName = Off("CGameSceneNode", "m_hierarchyAttachName");
		o.Parent = Off("CGameSceneNode", "m_pParent");
		o.NodeToWorld = Off("CGameSceneNode", "m_nodeToWorld");
		o.AbsVelocity = Off("C_BaseEntity", "m_vecAbsVelocity");
		o.ServicesSize = SchemaManager::GetClassSize("CCSPlayer_MovementServices");
		o.SceneNodeSize = SchemaManager::GetClassSize("CGameSceneNode");

		// a size that cannot be one reads past the object (2026-11-24: taken from the wrong place in the schema, the first
		// trial at a wall crashed the game)
		o.SizesOk = o.ServicesSize >= 0x400 && o.ServicesSize <= 0x4000 && o.SceneNodeSize >= 0x80 && o.SceneNodeSize <= 0x1000 &&
			o.LastCommandProcessed && o.LastCommandProcessed < o.ServicesSize && o.WrappedLocalOrigin < o.SceneNodeSize;
		// what solace checks before it runs PlayerRunCommand itself
		o.ControllerOk = SchemaManager::GetClassSize("CBasePlayerController") == 0x800 && Off("CBasePlayerController", "m_CommandContext") == 0x608 &&
			Off("CBasePlayerController", "m_nInButtonsWhichAreToggles") == 0x6b0 && o.TickBase == 0x6b8 && Off("CBasePlayerController", "m_hPawn") == 0x6bc;
		if (!o.ControllerOk)
		{
			MESSAGE_ERROR("[prediction] the player controller changed (size 0x%X, command context 0x%X, tick base 0x%X): no risebug / head surf trials",
				SchemaManager::GetClassSize("CBasePlayerController"), Off("CBasePlayerController", "m_CommandContext"), o.TickBase);
		}

		if (o.SizesOk)
		{
			MESSAGE_INFO("[prediction] trials save the movement services (0x%X bytes) and the scene node (0x%X bytes)", o.ServicesSize, o.SceneNodeSize);
		}
		else
		{
			MESSAGE_ERROR("[prediction] disabled: the class sizes are off (movement services 0x%X, scene node 0x%X)", o.ServicesSize, o.SceneNodeSize);
		}
		return o;
	}

	// ---- the snapshot (solace 0x18075b320 .. 0x180787a90) ----

	struct Saved
	{
		uint8_t* At;
		uint32_t Size;
		uint32_t Data;
	};

	struct Block
	{
		uint64_t* At = nullptr;
		size_t SkipFrom = 0;
		size_t SkipTo = 0;
		bool PointersOnly = false; // skip pointer values only, not the 3 after one ( plain float tails )
		std::vector<uint64_t> Data;
	};

	struct Snapshot
	{
		std::vector<Saved> Entries;
		std::vector<uint8_t> Data;
		std::vector<Block> Blocks; // kept for the next trial, BlockCount of them in use
		size_t BlockCount = 0;

		void Clear()
		{
			Entries.clear();
			Data.clear();
			BlockCount = 0;
		}

		// FUN_180760200: nothing for a null address or size, at most 0x149e (the obfuscated limit) at once
		void Save(uintptr_t at, size_t size)
		{
			if (!at || !size || size > 0x1000)
				return;

			Saved saved{ reinterpret_cast<uint8_t*>(at), static_cast<uint32_t>(size), static_cast<uint32_t>(Data.size()) };
			Data.resize(Data.size() + size);
			std::memcpy(Data.data() + saved.Data, saved.At, size);
			Entries.push_back(saved);
		}

		// FUN_180784310: a whole object, without [skipFrom, skipTo) (relative to its start), at most 0x2000 bytes
		void SaveBlock(uintptr_t at, size_t size, size_t skipFrom, size_t skipTo, bool pointersOnly = false)
		{
			if (!at || !size || size > 0x2000 || skipTo > size || skipFrom > skipTo)
				return;

			if (BlockCount == Blocks.size())
				Blocks.emplace_back();

			Block& block = Blocks[BlockCount++];
			block.At = reinterpret_cast<uint64_t*>(at);
			block.SkipFrom = skipFrom;
			block.SkipTo = skipTo;
			block.PointersOnly = pointersOnly;
			block.Data.resize(size / 8);
			std::memcpy(block.Data.data(), block.At, block.Data.size() * 8);
		}

		static bool IsPointer(uint64_t value)
		{
			return start_cache::IsPointer(value);
		}

		// The services own vectors (the geometry query at +0x288): a trial can grow them, and the pointer from before it is
		// freed memory then (2026-11-24 15:58: the whole block written back, the game's heap was broken two trials later).
		static void RestoreBlock(const Block& block)
		{
			start_cache::Write(block.At, block.Data.data(), block.Data.size(), block.SkipFrom, block.SkipTo, block.PointersOnly);
		}

		// FUN_180787a90: the blocks first, then the fields, each the newest first
		void Restore()
		{
			for (size_t i = BlockCount; i > 0; --i)
				RestoreBlock(Blocks[i - 1]);
			BlockCount = 0;

			for (size_t i = Entries.size(); i > 0; --i)
			{
				const Saved& saved = Entries[i - 1];
				std::memcpy(saved.At, Data.data() + saved.Data, saved.Size);
			}
		}
	};

	// Online 1 cmd in 10 starts 9-11 unpredicted cmds back (19:05 log, ping 70) and every trial re-ran them first: 12x the cost,
	// eb took 32 ms on one. The first trial's state after them is kept; a later trial of the same cmd whose saved bytes are the
	// same writes it back instead. The tested command's own entries (the caller's input) are never written.
	struct StartCache
	{
		struct Shape
		{
			uint64_t* At;
			size_t Size, SkipFrom, SkipTo;
			bool PointersOnly;
		};

		bool Valid = false;
		uint32_t Command = 0, First = 0, Count = 0;
		size_t CmdFrom = 0, CmdTo = 0;
		std::vector<Saved> Entries;
		std::vector<uint8_t> Live, Start;
		std::vector<Shape> Shapes;
		std::vector<std::vector<uint64_t>> LiveBlocks, StartBlocks;
		uint32_t Hits = 0, Misses = 0;

		bool Matches(const Snapshot& s, uint32_t command, uint32_t first, uint32_t count, size_t cmdFrom, size_t cmdTo) const
		{
			if (!Valid || command != Command || first != First || count != Count || cmdFrom != CmdFrom || cmdTo != CmdTo ||
				s.Entries.size() != Entries.size() || s.Data.size() != Live.size() || s.BlockCount != Shapes.size())
				return false;
			for (size_t i = 0; i < Entries.size(); ++i)
			{
				const Saved& now = s.Entries[i];
				const Saved& was = Entries[i];
				if (now.At != was.At || now.Size != was.Size || now.Data != was.Data)
					return false;
				if ((i < cmdFrom || i >= cmdTo) && std::memcmp(s.Data.data() + now.Data, Live.data() + was.Data, now.Size))
					return false;
			}
			for (size_t i = 0; i < Shapes.size(); ++i)
			{
				const Block& block = s.Blocks[i];
				const Shape& shape = Shapes[i];
				if (block.At != shape.At || block.Data.size() != shape.Size || block.SkipFrom != shape.SkipFrom || block.SkipTo != shape.SkipTo ||
					block.PointersOnly != shape.PointersOnly ||
					!start_cache::Same(block.Data.data(), LiveBlocks[i].data(), shape.Size, shape.SkipFrom, shape.SkipTo, shape.PointersOnly))
					return false;
			}
			return true;
		}

		// after the replayed commands, before the tested one's first tick
		void Capture(const Snapshot& s, uint32_t command, uint32_t first, uint32_t count, size_t cmdFrom, size_t cmdTo)
		{
			Valid = true;
			Command = command;
			First = first;
			Count = count;
			CmdFrom = cmdFrom;
			CmdTo = cmdTo;
			Entries = s.Entries;
			Live = s.Data;
			Start.resize(Live.size());
			for (const Saved& e : Entries)
				std::memcpy(Start.data() + e.Data, e.At, e.Size);
			Shapes.clear();
			LiveBlocks.resize(s.BlockCount);
			StartBlocks.resize(s.BlockCount);
			for (size_t i = 0; i < s.BlockCount; ++i)
			{
				const Block& block = s.Blocks[i];
				Shapes.push_back({ block.At, block.Data.size(), block.SkipFrom, block.SkipTo, block.PointersOnly });
				LiveBlocks[i] = block.Data;
				StartBlocks[i].assign(block.At, block.At + block.Data.size());
			}
		}

		// the restore's order (blocks, then fields); a pointer the replay changed in a field stays as it is now
		void Apply() const
		{
			for (size_t i = 0; i < Shapes.size(); ++i)
				start_cache::Write(Shapes[i].At, StartBlocks[i].data(), Shapes[i].Size, Shapes[i].SkipFrom, Shapes[i].SkipTo, Shapes[i].PointersOnly);
			for (size_t i = 0; i < Entries.size(); ++i)
			{
				if (i >= CmdFrom && i < CmdTo)
					continue;
				const Saved& e = Entries[i];
				for (uint32_t k = 0; k < e.Size; k += 8)
				{
					const uint32_t n = (std::min)(8u, e.Size - k);
					const uint8_t* from = Start.data() + e.Data + k;
					if (n == 8)
					{
						uint64_t want = 0, now = 0;
						std::memcpy(&want, from, 8);
						std::memcpy(&now, e.At + k, 8);
						if (want != now && (start_cache::IsPointer(want) || start_cache::IsPointer(now)))
							continue;
					}
					std::memcpy(e.At + k, from, n);
				}
			}
		}
	} TrialStart[2]; // [0] trials, [1] the command start's replay

	// fields saved with a plain size, by the object they are in
	enum class Base { Pawn, Services, WeaponServices, Weapon, AimPunch, Camera, SceneNode };

	struct Field
	{
		Base In;
		const char* Class;
		const char* Name;
		uint16_t Size;
		uint16_t Extra; // saved again at +Extra (m_flInterpolatedInaccuracy + 0x10)
		uint32_t Offset = 0xffffffff; // resolved at the first trial, 0: not in this build
	};

	// solace's order (the services and the scene node are also saved whole further down)
	Field FIELDS[] = {
		{ Base::Pawn, "C_BaseEntity", "m_fFlags", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_vecAbsVelocity", 12 },
		{ Base::Pawn, "C_BaseEntity", "m_vecBaseVelocity", 12 },
		{ Base::Pawn, "C_BaseEntity", "m_flFriction", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_flGravityScale", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_hGroundEntity", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_flSimulationTime", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_nSimulationTick", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_flWaterLevel", 4 },
		// a trial that leaves / catches a ladder left the live pawn (and the next trial's start) in the other move type
		{ Base::Pawn, "C_BaseEntity", "m_MoveType", 1 },
		{ Base::Pawn, "C_BaseEntity", "m_nActualMoveType", 1 },
		{ Base::SceneNode, "CGameSceneNode", "m_vecAbsOrigin", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flVelocityModifier", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flFlinchStack", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flInterpolatedInaccuracy", 4, 0x10 },
	};

	Field FIELDS_AFTER_EYE[] = {
		{ Base::Pawn, "C_CSPlayerPawn", "m_iShotsFired", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bIsWalking", 1 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_angEyeAngles", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flLastFiredWeaponTime", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_ignoreLadderJumpTime", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_grenadeParameterStashTime", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bGrenadeParametersStashed", 1 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_angStashedShootAngles", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_vecStashedGrenadeThrowPosition", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_vecStashedVelocity", 12 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_predictableBaseTick", 4 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_predictableBaseTickInterpAmount", 4 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_predictableBaseAngle", 12 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_predictableBaseAngleVel", 12 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_unpredictableBaseTick", 4 },
		{ Base::AimPunch, "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle", 12 },
		{ Base::WeaponServices, "CCSPlayer_WeaponServices", "m_flNextAttack", 4 },
		{ Base::WeaponServices, "CCSPlayer_WeaponServices", "m_nOldTotalShootPositionHistoryCount", 4 },
		{ Base::WeaponServices, "CCSPlayer_WeaponServices", "m_nOldTotalInputHistoryCount", 4 },
	};

	Field FIELDS_WEAPON[] = {
		{ Base::Weapon, "C_CSWeaponBase", "m_flNextClientFireBulletTime", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flNextClientFireBulletTime_Repredict", 4 },
	};

	Field FIELDS_WEAPON_2[] = {
		{ Base::Weapon, "C_CSWeaponBase", "m_fLastShotTime", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flNextAttackRenderTimeOffset", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flWatTickOffset", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_nNextPrimaryAttackTick", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_flNextPrimaryAttackTickRatio", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_nNextSecondaryAttackTick", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_flNextSecondaryAttackTickRatio", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_iClip1", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_iClip2", 4 },
		{ Base::Weapon, "C_BasePlayerWeapon", "m_pReserveAmmo", 8 },
		{ Base::Weapon, "C_CSWeaponBaseGun", "m_zoomLevel", 4 },
		{ Base::Weapon, "C_CSWeaponBaseGun", "m_iBurstShotsRemaining", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flStamina", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bDucked", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bDucking", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bDesiresDuck", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bDuckOverride", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flDuckAmount", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flDuckSpeed", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flDuckRootOffset", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flDuckViewOffset", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flLastDuckTime", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flBombPlantViewOffset", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bSpeedCropped", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_nLadderSurfacePropIndex", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_vecLastPositionAtFullCrouchSpeed", 8 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_duckUntilOnGround", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bHasWalkMovedSinceLastJump", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bInStuckTest", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_nOldWaterLevel", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flWaterEntryTime", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_vecForward", 12 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_vecLeft", 12 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_vecUp", 12 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_nGameCodeHasMovedPlayerAfterCommand", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_fStashGrenadeParameterWhen", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flHeightAtJumpStart", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flMaxJumpHeightThisJump", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flMaxJumpHeightLastJump", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flStaminaAtJumpStart", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flVelMulAtJumpStart", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flAccumulatedJumpError", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_vecWalkWishVel", 8 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bHasEverProcessedCommand", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flTicksSinceLastSurfingDetected", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bJumpApexPending", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bWasSurfing", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_nLastJumpTick", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flLastJumpFrac", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flLastJumpVelocityZ", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_LegacyJump", 0x18 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_ModernJump", 0x38 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_bUseFrictionStashedSpeed", 1 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flUseFrictionStashedSpeedUntilFrac", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_flFrictionStashedSpeed", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flCmdForwardMove", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flCmdLeftMove", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flCmdUpMove", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flMaxspeed", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_nButtons", 0x20 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction", 4 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_flFallVelocity", 4 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_groundNormal", 12 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_flStepSoundTime", 4 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_nStepside", 4 },
		{ Base::Services, "CPlayer_MovementServices_Humanoid", "m_surfaceProps", 4 },
	};

	Field FIELDS_TAIL[] = {
		{ Base::Pawn, "C_CSPlayerPawn", "m_vecStashedGrenadeThrowPawnCenter", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flEmitSoundTime", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_nQueuedButtonDownMask", 8 },
		{ Base::Services, "CPlayer_MovementServices", "m_nQueuedButtonChangeMask", 8 },
		{ Base::Services, "CPlayer_MovementServices", "m_nButtonDoublePressed", 8 },
		{ Base::Services, "CPlayer_MovementServices", "m_pButtonPressedCmdNumber", 0x100 },
		{ Base::Services, "CPlayer_MovementServices", "m_nLastCommandNumberProcessed", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_nToggleButtonDownMask", 8 },
		{ Base::Services, "CPlayer_MovementServices", "m_arrForceSubtickMoveWhen", 0x10 },
		{ Base::Services, "CPlayer_MovementServices", "m_vecLastMovementImpulses", 12 },
		{ Base::Services, "CPlayer_MovementServices", "m_vecOldViewAngles", 12 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bIsScoped", 1 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bResumeZoom", 1 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_iFOV", 4 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_iFOVStart", 4 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_flFOVTime", 4 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_flFOVRate", 4 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_hZoomOwner", 4 },
		{ Base::Camera, "CCSPlayerBase_CameraServices", "m_flLastShotFOV", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_bSilencerOn", 1 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flTimeSilencerSwitchComplete", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_iIronSightMode", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_bInReload", 1 },
		{ Base::Weapon, "C_CSWeaponBaseGun", "m_bNeedsBoltAction", 1 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_nLastExecutedCommandTick", 4 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_vOldOrigin", 12 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_flOldSimulationTime", 4 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_vecPredictionError", 12 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_flPredictionErrorTime", 4 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_vecLastCameraSetupLocalOrigin", 12 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_flLastCameraSetupTime", 4 },
		{ Base::Pawn, "C_BasePlayerPawn", "m_nLastExecutedCommandNumber", 4 },
		{ Base::Pawn, "C_BasePlayerPawn", "v_angle", 12 },
		{ Base::Pawn, "C_BasePlayerPawn", "v_anglePrevious", 12 },
		{ Base::Pawn, "C_BaseEntity", "m_iEFlags", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_nLastThinkTick", 4 },
		{ Base::Pawn, "C_BaseEntity", "m_vecServerVelocity", 12 },
		{ Base::Pawn, "C_BaseEntity", "m_nGroundBodyIndex", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flLandingTimeSeconds", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flOldFallVelocity", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bInLanding", 1 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_flLandingStartTime", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_lastLandTime", 4 },
		{ Base::Pawn, "C_CSPlayerPawn", "m_bOnGroundLastTick", 1 },
		{ Base::Services, "CPlayer_MovementServices", "m_nImpulse", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flForwardMove", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flLeftMove", 4 },
		{ Base::Services, "CPlayer_MovementServices", "m_flUpMove", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_nTraceCount", 4 },
		{ Base::Services, "CCSPlayer_MovementServices", "m_StuckLast", 4 },
		{ Base::SceneNode, "CGameSceneNode", "m_nodeToWorld", 0x20 },
		// the weapon runs in a trial too: a held inspect / attack left its anim state and the trial's time on the live weapon
		{ Base::Weapon, "C_CSWeaponBase", "m_iWeaponGameplayAnimState", 2 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flWeaponGameplayAnimStateTimestamp", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flInspectCancelCompleteTime", 4 },
		{ Base::Weapon, "C_CSWeaponBase", "m_bInspectPending", 1 },
		{ Base::Weapon, "C_CSWeaponBase", "m_bInspectShouldLoop", 1 },
		{ Base::Weapon, "C_CSWeaponBase", "m_flWeaponActionPlaybackRate", 4 },
		{ Base::WeaponServices, "CCSPlayer_WeaponServices", "m_bBlockInspectUntilNextGraphUpdate", 1 },
	};

	// weapon services: the weapon timing graph. Every command steps it 1/64 s (client 0x180902b90 CCSPlayerWeaponTimingGraph::RunTick)
	// and its clip ends set the weapon's state, so the trial of each command ran draws / inspects at 2x until the next snapshot.
	// Null = RunTick skips it
	uint32_t TimingGraphOffset()
	{
		static const uint32_t offset = []
			{
				const uint8_t* at = Utils::Memory::SignatureScan("client.dll", "4C 39 BE ? ? ? ? 74 ? 4D 85 F6 74 ? 49 8B CE E8 ? ? ? ? 48 8D BE");
				uint32_t found = 0;
				if (at)
					std::memcpy(&found, at + 3, 4);
				if (found < 0x100 || found > 0x4000 || (found & 7))
				{
					MESSAGE_ERROR("[prediction] weapon timing graph not found (0x%X): trials speed up weapon anims", found);
					return 0u;
				}
				MESSAGE_INFO("[prediction] trials leave the weapon timing graph alone (weapon services +0x%X)", found);
				return found;
			}();
		return offset;
	}

	struct Objects
	{
		uintptr_t Pawn = 0, Services = 0, WeaponServices = 0, Weapon = 0, AimPunch = 0, Camera = 0, SceneNode = 0;

		uintptr_t Of(Base base) const
		{
			switch (base)
			{
			case Base::Pawn: return Pawn;
			case Base::Services: return Services;
			case Base::WeaponServices: return WeaponServices;
			case Base::Weapon: return Weapon;
			case Base::AimPunch: return AimPunch;
			case Base::Camera: return Camera;
			case Base::SceneNode: return SceneNode;
			}
			return 0;
		}
	};

	template <size_t N>
	void SaveFields(Snapshot& snapshot, const Objects& objects, Field(&fields)[N])
	{
		for (Field& field : fields)
		{
			// a field this build does not have is skipped (solace: uVar21 != 0)
			if (field.Offset == 0xffffffff)
				field.Offset = SchemaManager::FindOffsetIn(field.Class, field.Name);

			const uintptr_t base = objects.Of(field.In);
			if (!base || !field.Offset)
				continue;

			snapshot.Save(base + field.Offset, field.Size);
			if (field.Extra)
				snapshot.Save(base + field.Offset + field.Extra, field.Size);
		}
	}

	// FUN_180776860: what the game's RunCommand writes into the command itself
	void SaveCommand(Snapshot& snapshot, const CUserCmd* pCommand)
	{
		const uintptr_t command = reinterpret_cast<uintptr_t>(pCommand);
		snapshot.Save(command + 0x58, 0x20);
		snapshot.Save(command + 0x80, 8);
		snapshot.Save(command + 0x88, 1);
		snapshot.Save(command + 0x8c, 4);
		snapshot.Save(command + 0x90, 4);
		snapshot.Save(command + 0x94, 4);
	}

	template <typename T>
	T& At(uintptr_t base, uint32_t offset)
	{
		return *reinterpret_cast<T*>(base + offset);
	}

	bool Finite(const Vector3D& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	float Length(const Vector3D& v)
	{
		return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
	}

	// solace 0x180746b10: the rendered origin, the wrapped local origin while the node's flag (m_name + 4) says it holds
	// one and the node has no parent, else m_vecAbsOrigin
	Vector3D RenderedOrigin(uintptr_t node)
	{
		const Offsets& o = GetOffsets();
		Vector3D origin = At<Vector3D>(node, o.AbsOrigin);
		if (o.Name && o.WrappedLocalOrigin && o.Parent && At<uint8_t>(node, o.Name + 4) && !At<uintptr_t>(node, o.Parent))
		{
			const Vector3D wrapped = At<Vector3D>(node, o.WrappedLocalOrigin);
			if (Finite(wrapped))
				origin = wrapped;
		}

		return origin;
	}

	// solace 0x180747260: m_vecOrigin when it is no farther from the rendered origin than a frame of interpolation
	// reaches (2 ticks of the pawn's speed + 0.5), else the rendered one
	Vector3D PredictedOrigin(uintptr_t node, uintptr_t pawn)
	{
		const Offsets& o = GetOffsets();
		const Vector3D rendered = RenderedOrigin(node);
		if (!o.Origin || !o.Parent || At<uintptr_t>(node, o.Parent))
			return rendered;

		const Vector3D origin = At<Vector3D>(node, o.Origin);
		if (!Finite(origin))
			return rendered;

		const Vector3D delta(origin.x - rendered.x, origin.y - rendered.y, origin.z - rendered.z);
		const float distance = Length(delta);
		if (distance <= 0.001f)
			return origin;

		float speed = 0.f;
		if (pawn && o.AbsVelocity)
		{
			const Vector3D velocity = At<Vector3D>(pawn, o.AbsVelocity);
			if (Finite(velocity))
				speed = Length(velocity);
		}

		const float reach = speed * 2.f * 0.015625f + 0.5f;
		if (distance <= reach)
			return origin;

		static ULONGLONG lastLog = 0;
		const ULONGLONG now = GetTickCount64();
		if (now - lastLog > 4000)
		{
			lastLog = now;
			MESSAGE_INFO("[prediction] m_vecOrigin %.2f u from the rendered origin at %.0f u/s - farther than a frame interpolation reaches, kept the rendered one", distance, speed);
		}

		return rendered;
	}

	bool InTrial = false;
	uint64_t TrialCount = 0;
	int CurrentIndex = 0;
	bool LiveTickNow = false;

	// FUN_180786870: the controller has something queued that this command would run (its lists by command number at +0x798
	// and +0x7d8, by tick at +0x7b0): the game would run it inside the trial and mark it done. No trial then.
	bool CommandHasPending(uintptr_t controller, uint32_t commandNumber, uint32_t tick)
	{
		struct List
		{
			uint32_t Offset;
			uint32_t Stride;
			uint32_t Key;
			bool Exact;
		};

		const List lists[] = { { 0x798, 0x20, commandNumber, true }, { 0x7b0, 0x18, tick, false }, { 0x7d8, 0x18, commandNumber, false } };
		for (const List& list : lists)
		{
			const int count = *reinterpret_cast<int*>(controller + list.Offset);
			const uint8_t* pEntry = *reinterpret_cast<const uint8_t**>(controller + list.Offset + 8);
			if (count < 0 || count > 0x1000 || (count && !pEntry))
				return true;

			for (int i = 0; i < count; ++i, pEntry += list.Stride)
			{
				const uint32_t key = *reinterpret_cast<const uint32_t*>(pEntry);
				if (list.Exact ? key == list.Key : (key <= list.Key && !(pEntry[4] & 8)))
					return true;
			}
		}

		return false;
	}

	uint8_t* PredictionInterface()
	{
		static uint8_t* pPrediction = nullptr;
		static bool resolved = false;
		if (!resolved)
		{
			resolved = true;
			if (HMODULE module = GetModuleHandleA("client.dll"))
			{
				using CreateInterfaceFn = void* (*)(const char* name, int* pReturn);
				if (auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(module, "CreateInterface")))
					pPrediction = static_cast<uint8_t*>(create("Source2ClientPrediction001", nullptr));
			}
		}
		return pPrediction;
	}

	// "Source2ClientPrediction001" (+0x38) + 0x8c (solace uStack_2f8 + 0x8c)
	uint8_t* PredictionByte()
	{
		uint8_t* pPrediction = PredictionInterface();
		if (!pPrediction)
			return nullptr;

		uint8_t* pData = *reinterpret_cast<uint8_t**>(pPrediction + 0x38);
		return Snapshot::IsPointer(reinterpret_cast<uint64_t>(pData)) ? pData + 0x8c : nullptr;
	}

	enum class Sync { Off, Skip, Fault, Stale, Ok };

	bool CallUpdate(void* pPrediction, void* fn, uint32_t* pCounter, uint32_t number)
	{
		const uint32_t old = *pCounter;
		__try
		{
			*pCounter = number - 1;
			__try { reinterpret_cast<void (*)(void*, int)>(fn)(pPrediction, 0); }
			__finally { *pCounter = old; }
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	// Mori jump_timing.cpp update_prediction (Reverie): the game's prediction Update (vt[11], client 0x180bee010 1.42.0.1)
	// with the cmd ring's latest number held at cmd - 1, so a server snapshot that came in since the last predict is
	// re-predicted before a trial reads its start. Offline nothing is pending and it is a no op.
	Sync SyncPrediction(CCSPlayerController* pController, CUserCmd* pCommand)
	{
		static bool checked = false, usable = false;
		uint8_t* pPrediction = PredictionInterface();
		if (!checked && pPrediction)
		{
			checked = true;
			static constexpr uint8_t prologue[] = { 0x48, 0x8b, 0xc4, 0x89, 0x50, 0x10, 0x48, 0x89, 0x48, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56 };
			void* fn = (*reinterpret_cast<void***>(pPrediction))[11];
			usable = fn && !std::memcmp(fn, prologue, sizeof(prologue));
			MESSAGE_INFO("[prediction] update sync %s", usable ? "ready" : "disabled: vt[11] bytes differ (game update)");
		}
		if (!usable || !pPrediction)
			return Sync::Off;

		// +0x34 in prediction, +0xd4 Mori/Reverie skip flag
		if (At<bool>(reinterpret_cast<uintptr_t>(pPrediction), 0x34) || At<bool>(reinterpret_cast<uintptr_t>(pPrediction), 0xd4))
			return Sync::Skip;

		CUserCmdArray* pRing = CUserCmdArray::Get(pController);
		const uint32_t number = pCommand->CommandNumber;
		if (!pRing || number == 0 || pRing->m_nCommandNumber != number ||
			reinterpret_cast<uint8_t*>(pRing) + (number % 150) * 0x98 != reinterpret_cast<uint8_t*>(pCommand))
			return Sync::Skip;

		if (!CallUpdate(pPrediction, (*reinterpret_cast<void***>(pPrediction))[11], &pRing->m_nCommandNumber, number))
			return Sync::Fault;

		// Reverie IsValidCommand: our controller's context predicted up to cmd - 1 and the tick base lines up
		const uintptr_t prediction = reinterpret_cast<uintptr_t>(pPrediction);
		const int count = At<int>(prediction, 0x50);
		const uintptr_t contexts = At<uintptr_t>(prediction, 0x58);
		if (!contexts || count < 1 || count > 64)
			return Sync::Stale;
		const Offsets& o = GetOffsets();
		for (int i = 0; i < count; ++i)
		{
			const uintptr_t context = contexts + i * 0xb8;
			if (At<CCSPlayerController*>(context, 0x18) != pController)
				continue;
			const int last = At<int>(context, 0x80);
			if (At<int>(context, 0x48) <= 0 || static_cast<int>(number) <= last || !o.TickBase)
				return Sync::Stale;
			const int tick = At<int>(reinterpret_cast<uintptr_t>(pController), o.TickBase);
			return tick == At<int>(prediction, 0x44) + static_cast<int>(number) - last - 1 ? Sync::Ok : Sync::Stale;
		}
		return Sync::Stale;
	}

	// solace runs the game's code under a guard ("FAULT in RunCommand"); no C++ objects in here
	bool CallGuarded(ServicesCmdFn fn, void* pServices, CUserCmd* pCommand)
	{
		__try
		{
			fn(pServices, pCommand);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	void LogUnavailable(const char* text)
	{
		static ULONGLONG lastLog = 0;
		const ULONGLONG now = GetTickCount64();
		if (now - lastLog > 1000)
		{
			lastLog = now;
			MESSAGE_INFO("%s", text);
		}
	}

// a schema offset looked up once
#define TRIAL_OFFSET(className, fieldName) ([]() -> uint32_t { static const uint32_t offset = SchemaManager::FindOffsetIn(className, fieldName); return offset; }())

	// FUN_18074e450 with a callback that sees every tick: index 1 - before.size() .. 0 for the unpredicted commands, then
	// 1 .. ticks for pCommand
	// replay (solace's mode 1, the command start's replay of unpredicted commands): each command goes through the game's own
	// PlayerRunCommand (services vtable[32], it moves the tick base itself) with the controller's current command (+0x780)
	// pointing at it, and the globals are left to it
	int RunRaw(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::vector<CUserCmd*>& before, int ticks,
		const std::function<bool(int index)>& onTick, bool replay = false)
	{
		Helpers& helpers = GetHelpers();
		if (!helpers.Valid || !pController || !pPawn || !pCommand || InTrial)
			return 0;

		const Offsets& o = GetOffsets();
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t controller = reinterpret_cast<uintptr_t>(pController);

		Objects objects;
		objects.Pawn = pawn;
		objects.SceneNode = o.SceneNode ? At<uintptr_t>(pawn, o.SceneNode) : 0;
		objects.Services = o.MovementServices ? At<uintptr_t>(pawn, o.MovementServices) : 0;
		objects.AimPunch = o.AimPunchServices ? At<uintptr_t>(pawn, o.AimPunchServices) : 0;
		objects.WeaponServices = o.WeaponServices ? At<uintptr_t>(pawn, o.WeaponServices) : 0;
		objects.Camera = o.CameraServices ? At<uintptr_t>(pawn, o.CameraServices) : 0;
		if (objects.WeaponServices && o.ActiveWeapon)
			objects.Weapon = reinterpret_cast<uintptr_t>(EntitySystem::GetEntityByHandle(At<C_BaseHandle>(objects.WeaponServices, o.ActiveWeapon)));

		// solace: no node, services, aim punch services, weapon services or weapon - no trial
		uint8_t* globals = GlobalVars::Base();
		if (replay && !o.ControllerOk)
			return 0;

		if (!o.SizesOk || !globals || !objects.SceneNode || !objects.Services || !objects.AimPunch || !objects.WeaponServices || !objects.Weapon || !o.TickBase)
			return 0;

		// the scene node's origin and rotation must be where solace expects them (0 < rotation - origin <= 0x80)
		if (!o.Origin || !o.Rotation || o.Rotation <= o.Origin || o.Rotation - o.Origin > 0x80)
			return 0;

		// debug: what a trial leaves changed after the restore ( camera jitter hunt, eb 12-04 )
		struct LeakRegion
		{
			const char* label;
			std::vector<const char*> chain;
			uintptr_t at;
			uint32_t size;
			std::vector<uint8_t> before;
		};
		// off: first long trial after 2 s idle = ps arrival search, its console lines ate the 3 ms budget (12-04)
		constexpr bool LEAK_PROBE = false;
		static ULONGLONG lastLeakProbe = 0;
		std::vector<LeakRegion> leak;
		if (LEAK_PROBE && ticks >= 8 && GetTickCount64() - lastLeakProbe > 2000)
		{
			lastLeakProbe = GetTickCount64();
			const uint32_t camSize = SchemaManager::GetClassSize("CCSPlayer_CameraServices");
			leak.push_back({ "pawn", { "C_CSPlayerPawn", "C_CSPlayerPawnBase", "C_BasePlayerPawn", "C_BaseCombatCharacter", "C_BaseFlex", "C_BaseAnimGraph", "C_BaseModelEntity", "C_BaseEntity" },
				pawn, SchemaManager::GetClassSize("C_CSPlayerPawn") });
			leak.push_back({ "node", { "CSkeletonInstance", "CGameSceneNode" }, objects.SceneNode, o.SceneNodeSize });
			leak.push_back({ "move", { "CCSPlayer_MovementServices", "CPlayer_MovementServices_Humanoid", "CPlayer_MovementServices", "CPlayerPawnComponent" },
				objects.Services, o.ServicesSize });
			leak.push_back({ "cam", { "CCSPlayer_CameraServices", "CCSPlayerBase_CameraServices", "CPlayer_CameraServices", "CPlayerPawnComponent" },
				objects.Camera, camSize ? camSize : SchemaManager::GetClassSize("CCSPlayerBase_CameraServices") });
			leak.push_back({ "ctrl", { "CCSPlayerController", "CBasePlayerController", "C_BaseModelEntity", "C_BaseEntity" },
				controller, SchemaManager::GetClassSize("CCSPlayerController") });
			for (LeakRegion& r : leak)
			{
				if (!r.at || r.size < 8 || r.size > 0x10000)
				{
					r.size = 0;
					continue;
				}
				r.before.assign(reinterpret_cast<const uint8_t*>(r.at), reinterpret_cast<const uint8_t*>(r.at) + r.size);
			}
		}

		static Snapshot snapshot;
		snapshot.Clear();

		// globals: curtime, frametime, tickcount, +0x50, +0x58 (the thread)
		const uintptr_t g = reinterpret_cast<uintptr_t>(globals);
		snapshot.Save(g + 0x30, 4);
		snapshot.Save(g + 0x34, 4);
		snapshot.Save(g + 0x44, 4);
		snapshot.Save(g + 0x50, 4);
		snapshot.Save(g + 0x58, 4);
		snapshot.Save(reinterpret_cast<uintptr_t>(helpers.RandomSeed), 4);
		snapshot.Save(reinterpret_cast<uintptr_t>(helpers.PredictedPlayer), 8);
		// the client prediction's byte at (+0x38) + 0x8c, 0 while a trial runs in mode 0
		uint8_t* pFirstTime = replay ? nullptr : PredictionByte();
		if (pFirstTime)
			snapshot.Save(reinterpret_cast<uintptr_t>(pFirstTime), 1);

		snapshot.Save(controller + o.TickBase, 4);
		if (replay)
			snapshot.Save(controller + 0x780, 8);

		// the networked velocity and view offset vectors, whole (FUN_18075de20)
		if (const uint32_t velocity = TRIAL_OFFSET("C_BaseEntity", "m_vecVelocity"))
			snapshot.Save(pawn + velocity, 0x28);
		if (const uint32_t viewOffset = TRIAL_OFFSET("C_BaseModelEntity", "m_vecViewOffset"))
			snapshot.Save(pawn + viewOffset, 0x28);

		// not solace: the client interpolation samples after both vectors, up to the next field. A trial left the eye height
		// sample at the sim's stance ( 46 <-> 64 ) and the camera bobbed 2-4 u after every eb search ( 12-04 leak log )
		struct Tail
		{
			uint32_t From = 0, Size = 0;
			Tail(const char* className, const char* fieldName)
			{
				const uint32_t field = SchemaManager::FindOffsetIn(className, fieldName);
				const uint32_t next = field ? SchemaManager::NextFieldOffset(className, field) : 0;
				const uint32_t from = (field + 0x28 + 7) & ~7u;
				if (field && next > from && next - from <= 0x200)
				{
					From = from;
					Size = (next - from) & ~7u;
				}
				MESSAGE_INFO("[prediction] trials save %s::%s tail +0x%X..0x%X", className, fieldName, From, From + Size);
			}
		};
		static const Tail velocityTail("C_BaseEntity", "m_vecVelocity");
		static const Tail viewOffsetTail("C_BaseModelEntity", "m_vecViewOffset");
		for (const Tail* tail : { &velocityTail, &viewOffsetTail })
			if (tail->Size)
				snapshot.SaveBlock(pawn + tail->From, tail->Size, 0, 0, true);
		// the sample at +0x38 ( the eye height the camera uses: 46 ducked / 64 ) sits in a qword the block takes for a pointer
		// ( its +0x3C half ) and skips: saved plain. Left at a duck sim's stance it ducked the camera ( 12-04 per-frame log )
		if (const uint32_t velocity = TRIAL_OFFSET("C_BaseEntity", "m_vecVelocity"); velocity && velocityTail.Size)
			snapshot.Save(pawn + velocity + 0x38, 8);
		if (const uint32_t viewOffset = TRIAL_OFFSET("C_BaseModelEntity", "m_vecViewOffset"); viewOffset && viewOffsetTail.Size)
			snapshot.Save(pawn + viewOffset + 0x38, 8);

		// the collision box and its radii
		if (const uint32_t collision = TRIAL_OFFSET("C_BaseModelEntity", "m_Collision"))
		{
			const uint32_t mins = TRIAL_OFFSET("CCollisionProperty", "m_vecMins");
			const uint32_t maxs = TRIAL_OFFSET("CCollisionProperty", "m_vecMaxs");
			const uint32_t bounding = TRIAL_OFFSET("CCollisionProperty", "m_flBoundingRadius");
			const uint32_t capsule = TRIAL_OFFSET("CCollisionProperty", "m_flCapsuleRadius");
			if (mins && mins + 0xc == maxs)
				snapshot.Save(pawn + collision + mins, 0x18);
			if (bounding && bounding < capsule && capsule - bounding < 0x80)
				snapshot.Save(pawn + collision + bounding, capsule - bounding + 4);
		}

		SaveFields(snapshot, objects, FIELDS);

		// the scene node's origin up to its rotation
		snapshot.Save(objects.SceneNode + o.Origin, o.Rotation - o.Origin);

		// the anim graph controller manager's tick (only while it is near the tick base)
		if (const uint32_t graph = TRIAL_OFFSET("CBaseAnimGraph", "m_graphControllerManager"))
		{
			const int graphTick = At<int>(pawn, graph + 0x60);
			const int tickBase = At<int>(controller, o.TickBase);
			if (graphTick > 0 && tickBase > 0 && std::abs(tickBase - graphTick) <= 0x100)
				snapshot.Save(pawn + graph + 0x60, 4);
		}

		// the eye angle history
		{
			const uint32_t times = TRIAL_OFFSET("C_CSPlayerPawn", "m_arrOldEyeAnglesTimes");
			const uint32_t velocity = TRIAL_OFFSET("C_CSPlayerPawn", "m_angEyeAnglesVelocity");
			if (times && times < velocity && velocity - times < 0x75)
				snapshot.Save(pawn + times, velocity - times + 0xc);
		}

		SaveFields(snapshot, objects, FIELDS_AFTER_EYE);

		// weapon services: the shoot position / input history, up to +0x370 in pieces of 0x100
		{
			const uint32_t history = TRIAL_OFFSET("CCSPlayer_WeaponServices", "m_nOldTotalShootPositionHistoryCount");
			uint32_t at = (history >= 0xa8 && history < 0xe8) ? history : 0xe8;
			while (at < 0x370)
			{
				const uint32_t size = (std::min)(0x370u - at, 0x100u);
				snapshot.Save(objects.WeaponServices + at, size);
				at += size;
			}
		}

		SaveFields(snapshot, objects, FIELDS_WEAPON);

		// the weapon's mode .. recoil index and postpone ticks .. hauled back blocks
		{
			const uint32_t mode = TRIAL_OFFSET("C_CSWeaponBase", "m_weaponMode");
			const uint32_t recoil = TRIAL_OFFSET("C_CSWeaponBase", "m_flRecoilIndex");
			if (mode && mode < recoil)
				snapshot.Save(objects.Weapon + mode, recoil - mode + 4);

			const uint32_t postpone = TRIAL_OFFSET("C_CSWeaponBase", "m_nPostponeFireReadyTicks");
			const uint32_t hauled = TRIAL_OFFSET("C_CSWeaponBase", "m_bIsHauledBack");
			if (postpone && postpone < hauled)
				snapshot.Save(objects.Weapon + postpone, hauled - postpone + 1);
		}

		SaveFields(snapshot, objects, FIELDS_WEAPON_2);

		// services + 0x198 (a pointer solace keeps)
		snapshot.Save(objects.Services + 0x198, 8);

		// the command, and those before it
		const size_t cmdFrom = snapshot.Entries.size();
		SaveCommand(snapshot, pCommand);
		const size_t cmdTo = snapshot.Entries.size();
		for (const CUserCmd* pBefore : before)
		{
			if (pBefore && pBefore != pCommand)
				SaveCommand(snapshot, pBefore);
		}

		SaveFields(snapshot, objects, FIELDS_TAIL);

		if (o.WrappedLocalOrigin)
			snapshot.Save(objects.SceneNode + o.WrappedLocalOrigin, 0xc);

		// the whole movement services object past its header, and the scene node block without the lock between m_name + 4
		// and m_hierarchyAttachName (solace FUN_180784310)
		if (o.ServicesSize > 0x48)
			snapshot.SaveBlock(objects.Services + 0x48, o.ServicesSize - 0x48, 0, 0);

		// not solace: the camera services whole the same way. A trial left its client time at +0x2F0 up to 7 s ahead and the
		// camera bobbed after every eb search ( 12-04 leak log )
		static const uint32_t cameraSize = []
			{
				const uint32_t size = SchemaManager::GetClassSize("CCSPlayer_CameraServices");
				MESSAGE_INFO("[prediction] trials save the camera services (0x%X bytes)", size);
				return size;
			}();
		if (objects.Camera && cameraSize > 0x48 && cameraSize <= 0x2000)
			snapshot.SaveBlock(objects.Camera + 0x48, cameraSize - 0x48, 0, 0);

		uint8_t* wrappedFlag = nullptr;
		if (o.SceneNodeSize > 8)
		{
			const uint32_t nameEnd = o.Name + 4;
			if (o.Name > 7 && nameEnd < o.HierarchyAttachName && o.HierarchyAttachName - nameEnd <= 0x40 && o.HierarchyAttachName <= o.SceneNodeSize)
			{
				snapshot.SaveBlock(objects.SceneNode + 8, o.SceneNodeSize - 8, o.Name - 4, o.HierarchyAttachName - 8);

				// the trial starts from the predicted origin: the wrapped local origin takes it when the rendered one is elsewhere
				snapshot.Save(objects.SceneNode + nameEnd, 1);
				wrappedFlag = reinterpret_cast<uint8_t*>(objects.SceneNode + nameEnd);
			}
			else
			{
				static bool reported = false;
				if (!reported)
				{
					reported = true;
					MESSAGE_ERROR("[prediction] scene node block off: lock gap anchors m_name=%X m_hierarchyAttachName=%X", o.Name, o.HierarchyAttachName);
				}
			}
		}

		if (wrappedFlag && o.WrappedLocalOrigin && o.Parent && !At<uintptr_t>(objects.SceneNode, o.Parent))
		{
			const Vector3D rendered = RenderedOrigin(objects.SceneNode);
			Vector3D predicted = PredictedOrigin(objects.SceneNode, pawn);
			if (!before.empty())
			{
				const Vector3D origin = At<Vector3D>(objects.SceneNode, o.Origin);
				if (Finite(origin))
					predicted = origin;
			}

			const Vector3D delta(predicted.x - rendered.x, predicted.y - rendered.y, predicted.z - rendered.z);
			const float distance = Length(delta);
			if (o.WrappedLocalOrigin + 0xc <= o.Name + 4 && distance > 0.001f)
			{
				At<Vector3D>(objects.SceneNode, o.WrappedLocalOrigin) = predicted;
				*wrappedFlag = 1;

				static uint64_t moved = 0;
				++moved;
				static ULONGLONG lastLog = 0;
				const ULONGLONG now = GetTickCount64();
				if (now - lastLog > 4000)
				{
					lastLog = now;
					const Vector3D velocity = At<Vector3D>(pawn, o.AbsVelocity);
					const float perTick = Length(velocity) * 0.015625f;
					MESSAGE_INFO("[prediction] trial started from the predicted origin, %.2f u from the rendered one (%.2f ticks of travel; %llu trials so far)",
						distance, perTick > 0.01f ? distance / perTick : 0.f, static_cast<unsigned long long>(moved));
				}
			}
		}

		// no shots from trials: replay goes through the game's PlayerRunCommand (weapon fire, sound, tracers) with first time
		// predicted still set, so every ps / hs / rb / eb search in air re-fired a held attack. Timers are in the snapshot.
		if (const uint32_t next = TRIAL_OFFSET("CCSPlayer_WeaponServices", "m_flNextAttack"))
			At<float>(objects.WeaponServices, next) = 1e9f;
		if (const uint32_t primary = TRIAL_OFFSET("C_BasePlayerWeapon", "m_nNextPrimaryAttackTick"))
			At<int>(objects.Weapon, primary) = 0x3fffffff;
		if (const uint32_t secondary = TRIAL_OFFSET("C_BasePlayerWeapon", "m_nNextSecondaryAttackTick"))
			At<int>(objects.Weapon, secondary) = 0x3fffffff;

		if (const uint32_t graph = TimingGraphOffset())
		{
			snapshot.Save(objects.WeaponServices + graph, 8);
			At<uintptr_t>(objects.WeaponServices, graph) = 0;
		}

		// ---- the ticks ----
		InTrial = true;
		++TrialCount;

		auto vtable = *reinterpret_cast<void***>(objects.Services);
		const auto start = reinterpret_cast<ServicesCmdFn>(vtable[SLOT_PREDICTION_START]);
		const auto finish = reinterpret_cast<ServicesFn>(vtable[SLOT_PREDICTION_FINISH]);

		const int beforeCount = static_cast<int>(before.size());
		const int total = beforeCount + (std::max)(ticks, 0);
		int ran = 0;
		CUserCmd* pCurrent = nullptr;

		// the replay keeps controller +0x780 too: its own cache
		StartCache& cache = TrialStart[replay ? 1 : 0];
		const bool cacheable = beforeCount > 0 && before[0];
		const uint32_t first = cacheable ? before[0]->CommandNumber : 0;
		int from = 0;
		if (cacheable && cache.Matches(snapshot, pCommand->CommandNumber, first, beforeCount, cmdFrom, cmdTo))
		{
			cache.Apply();
			from = ran = beforeCount;
			++cache.Hits;
			CurrentIndex = 0;
			if (onTick && onTick(0))
				from = total;
		}
		// after the last replayed command, before the callback sees it
		const auto capture = [&](int i)
			{
				if (cacheable && from == 0 && i == beforeCount - 1 && ran == beforeCount)
				{
					cache.Capture(snapshot, pCommand->CommandNumber, first, beforeCount, cmdFrom, cmdTo);
					++cache.Misses;
				}
			};

		for (int i = from; i < total; ++i)
		{
			pCurrent = i < beforeCount ? before[i] : pCommand;
			if (!pCurrent)
				break;

			CurrentIndex = i - beforeCount + 1;
			LiveTickNow = i == 0;

			const int tick = At<int>(controller, o.TickBase) + 1;

			// no footsteps from trials
			if (o.StepSoundTime)
				At<float>(objects.Services, o.StepSoundTime) = static_cast<float>(tick) * 0.015625f + 0.015625f + 1.f;

			if (replay)
			{
				if (CommandHasPending(controller, pCurrent->CommandNumber, static_cast<uint32_t>(tick)))
					break;

				const uint32_t processed = At<uint32_t>(objects.Services, o.LastCommandProcessed);
				At<CUserCmd*>(controller, 0x780) = pCurrent;
				const bool ok = CallGuarded(reinterpret_cast<ServicesCmdFn>(vtable[SLOT_RUN_COMMAND]), reinterpret_cast<void*>(objects.Services), pCurrent);
				*helpers.PredictedPlayer = nullptr;

				// the game took it: the processed command number moved to it
				if (!ok || processed == pCurrent->CommandNumber || At<uint32_t>(objects.Services, o.LastCommandProcessed) != pCurrent->CommandNumber)
				{
					LogUnavailable("[prediction] command trial unavailable (skipped or faulted)");
					break;
				}

				++ran;
				capture(i);
				if (onTick && onTick(i - beforeCount + 1))
					break;
				continue;
			}

			if (pFirstTime)
				*pFirstTime = 0;

			// Ensure engine movement services never treat a queued `before` command or re-entered cmd as already predicted
			// or repredict-only (client.dll 1.42.0.1: +0x8C = m_bHasBeenPredicted, +0x94 == 3 skips movement in helpers.RunCommand).
			At<uint8_t>(reinterpret_cast<uintptr_t>(pCurrent), 0x88) = 0;
			At<uint8_t>(reinterpret_cast<uintptr_t>(pCurrent), 0x8c) = 0;
			if (At<int32_t>(reinterpret_cast<uintptr_t>(pCurrent), 0x94) == 3)
				At<int32_t>(reinterpret_cast<uintptr_t>(pCurrent), 0x94) = 1;

			At<float>(g, 0x30) = static_cast<float>(tick) * 0.015625f;
			At<float>(g, 0x34) = 0.015625f;
			At<int>(g, 0x44) = tick;
			At<int>(g, 0x50) = 0;
			At<uint32_t>(g, 0x58) = GetCurrentThreadId();
			*helpers.PredictedPlayer = pPawn;
			At<int>(controller, o.TickBase) = tick;

			start(reinterpret_cast<void*>(objects.Services), pCurrent);
			const bool ok = CallGuarded(helpers.RunCommand, reinterpret_cast<void*>(objects.Services), pCurrent);
			if (ok)
				finish(reinterpret_cast<void*>(objects.Services));

			*helpers.PredictedPlayer = nullptr;
			if (!ok)
			{
				LogUnavailable("[prediction] FAULT in RunCommand");
				break;
			}
			++ran;
			capture(i);

			if (onTick && onTick(i - beforeCount + 1))
				break;
		}

		InTrial = false;
		LiveTickNow = false;
		snapshot.Restore();

		int leakLines = 0;
		for (const LeakRegion& r : leak)
		{
			const uint8_t* now = reinterpret_cast<const uint8_t*>(r.at);
			for (uint32_t i = 0; i < r.size && leakLines < 40;)
			{
				if (now[i] == r.before[i])
				{
					++i;
					continue;
				}
				uint32_t end = i + 1; // one past the last changed byte, ranges merged across gaps under 8
				for (uint32_t j = end; j < r.size && j < end + 8; ++j)
					if (now[j] != r.before[j])
						end = j + 1;
				uint32_t fieldAt = 0;
				const std::string name = SchemaManager::NearestField(r.chain, i, &fieldAt);
				const uint32_t a = i & ~3u;
				float was = 0.f, is = 0.f;
				if (a + 4 <= r.size)
				{
					std::memcpy(&was, r.before.data() + a, 4);
					std::memcpy(&is, now + a, 4);
				}
				MESSAGE_INFO("[prediction] leak %s+0x%X (%s+0x%X) %u bytes, f32 %.3f -> %.3f, trial %d ticks ran %d",
					r.label, i, name.c_str(), i - fieldAt, end - i, was, is, ticks, ran);
				++leakLines;
				i = end;
			}
		}
		if (!leak.empty() && !leakLines)
			MESSAGE_INFO("[prediction] leak none (trial %d ticks ran %d)", ticks, ran);

		return ran;
	}
}

namespace RunCommandTrial
{
	bool Ready()
	{
		return GetHelpers().Valid && GetOffsets().SizesOk;
	}

	bool PredictedOrigin(C_CSPlayerPawn* pPawn, float out[3])
	{
		const Offsets& o = GetOffsets();
		if (!pPawn || !o.SceneNode)
			return false;

		const uintptr_t node = At<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), o.SceneNode);
		if (!node)
			return false;

		const Vector3D origin = ::PredictedOrigin(node, reinterpret_cast<uintptr_t>(pPawn));
		if (!Finite(origin))
			return false;

		out[0] = origin.x;
		out[1] = origin.y;
		out[2] = origin.z;
		return true;
	}

	bool Running()
	{
		return InTrial;
	}

	int CommandIndex()
	{
		return CurrentIndex;
	}

	uint64_t Trials()
	{
		return TrialCount;
	}

	bool LiveTick()
	{
		return InTrial && LiveTickNow;
	}

	bool DebugNode(C_CSPlayerPawn* pPawn, float z[4], uint8_t bytes[3])
	{
		const Offsets& o = GetOffsets();
		if (!pPawn || !o.SceneNode || !o.Name || !o.AbsOrigin || !o.Origin || !o.WrappedLocalOrigin)
			return false;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t node = At<uintptr_t>(pawn, o.SceneNode);
		if (!node)
			return false;
		z[0] = At<Vector3D>(node, o.AbsOrigin).z;
		z[1] = At<Vector3D>(node, o.Origin).z;
		z[2] = At<Vector3D>(node, o.WrappedLocalOrigin).z;
		z[3] = RenderedOrigin(node).z;
		bytes[0] = At<uint8_t>(node, o.Name + 4);
		bytes[1] = At<uint8_t>(node, o.Name + 5);
		const uint32_t dirty = TRIAL_OFFSET("C_BaseEntity", "m_nInterpolationLatchDirtyFlags");
		bytes[2] = dirty ? At<uint8_t>(pawn, dirty) : 0;
		return true;
	}

	bool NodeOrigin(C_CSPlayerPawn* pPawn, float out[3])
	{
		const Offsets& o = GetOffsets();
		const uintptr_t node = pPawn && o.SceneNode ? At<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), o.SceneNode) : 0;
		if (!node || !o.Origin)
			return false;
		const Vector3D origin = At<Vector3D>(node, o.Origin);
		if (!Finite(origin))
			return false;
		out[0] = origin.x;
		out[1] = origin.y;
		out[2] = origin.z;
		return true;
	}

	int Run(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::vector<CUserCmd*>& before, int ticks,
		const std::function<bool(int tick)>& onTick, bool game)
	{
		// solace's wrapper 0x18078ce40: the callback only sees the ticks of the command itself
		return RunRaw(pController, pPawn, pCommand, before, ticks, [&](int index) -> bool
			{
				if (index < 1)
					return false;
				return onTick ? onTick(index) : false;
			}, game);
	}

	// solace capped at 8 (125 ms): high ping killed every trial feature. 64 = 1 s, ring holds 150.
	// the gap is replayed by the first trial of a cmd only, later ones take TrialStart
	constexpr int64_t MAX_UNPREDICTED = 64;
	static int64_t LastGap = 0;
	static uint32_t SyncedCommand = 0;      // cmd SyncPrediction last found predicted up to (tick base checked)

	bool Unpredicted(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, std::vector<CUserCmd*>& out)
	{
		LastGap = 0;
		out.clear();
		if (!pController || !pPawn || !pCommand)
			return false;

		const Offsets& o = GetOffsets();
		const uintptr_t services = o.MovementServices ? At<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), o.MovementServices) : 0;
		if (!services || !o.LastCommandProcessed)
			return false;

		const int64_t command = static_cast<int64_t>(pCommand->CommandNumber);
		const int64_t last = static_cast<int64_t>(At<uint32_t>(services, o.LastCommandProcessed));
		if (command <= 0 || last >= command)
			return false;

		int64_t count = last == 0 ? 0 : command - last - 1;
		// two cmds in one frame (hitch): pawn already ran the cmd before, only the processed number lags. Replay ran it twice,
		// plans were made from a tick too late (12-15: flat line ride lost, 1.725 u off)
		if (count > 0 && SyncedCommand == pCommand->CommandNumber)
		{
			static ULONGLONG lastLog = 0;
			const ULONGLONG now = GetTickCount64();
			if (now - lastLog > 1000)
			{
				lastLog = now;
				MESSAGE_INFO("[prediction] cmd %lld: last processed %lld, but tick base has all before it: no replay", static_cast<long long>(command), static_cast<long long>(last));
			}
			count = 0;
		}
		LastGap = count;
		if (count > MAX_UNPREDICTED)
			return false;

		for (int64_t number = command - count; number < command; ++number)
		{
			CUserCmd* pBefore = CUserCmd::GetByNumber(pController, static_cast<uint32_t>(number));
			if (!pBefore || pBefore == pCommand || !pBefore->CSGOUserCmd.BaseUserCmd)
			{
				out.clear();
				return false;
			}

			out.push_back(pBefore);
		}

		return true;
	}

	bool CommandStart(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::function<void()>& atStart)
	{
		if (!Ready())
			return false;

		// online tell: offline every start is "now", online unacked cmds get replayed first
		static uint32_t nNow = 0, nReplay = 0, nMiss = 0, nFail = 0, maxBefore = 0, maxGap = 0, nOverCap = 0;
		static uint32_t nSync[5] = {};
		static uint32_t syncedCommand = 0;
		static ULONGLONG lastLog = 0;

		// later features / passes of the same cmd: already synced
		if (pController && pCommand && !InTrial && pCommand->CommandNumber != syncedCommand)
		{
			syncedCommand = pCommand->CommandNumber;
			const Sync sync = SyncPrediction(pController, pCommand);
			++nSync[static_cast<int>(sync)];
			if (sync == Sync::Ok)
			{
				SyncedCommand = pCommand->CommandNumber;
				Prediction::SyncJumpError(pCommand);
			}
		}
		const auto report = [&]()
			{
				const ULONGLONG now = GetTickCount64();
				if (now - lastLog < 3000)
					return;
				lastLog = now;
				const uint32_t last = pPawn && GetOffsets().MovementServices && GetOffsets().LastCommandProcessed
					? At<uint32_t>(At<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), GetOffsets().MovementServices), GetOffsets().LastCommandProcessed) : 0;
				MESSAGE_INFO("[prediction] cmd start: now=%u replay=%u (max %u before) no_start=%u replay_fail=%u gap max %u over cap %u | cmd %u last processed %u | sync ok=%u stale=%u skip=%u fault=%u off=%u | replayed starts reused %u, replayed %u (trials) / %u, %u (command starts)",
					nNow, nReplay, maxBefore, nMiss, nFail, maxGap, nOverCap, pCommand ? pCommand->CommandNumber : 0u, last,
					nSync[4], nSync[3], nSync[1], nSync[2], nSync[0], TrialStart[0].Hits, TrialStart[0].Misses, TrialStart[1].Hits, TrialStart[1].Misses);
				for (StartCache& cache : TrialStart)
					cache.Hits = cache.Misses = 0;
				nNow = nReplay = nMiss = nFail = maxBefore = maxGap = nOverCap = 0;
				std::memset(nSync, 0, sizeof(nSync));
			};

		static std::vector<CUserCmd*> before;
		const bool unpredicted = Unpredicted(pController, pPawn, pCommand, before);
		maxGap = (std::max)(maxGap, static_cast<uint32_t>(LastGap));
		if (!unpredicted)
		{
			nOverCap += LastGap > MAX_UNPREDICTED;
			++nMiss;
			report();
			return false;
		}

		if (before.empty())
		{
			++nNow;
			report();
			if (atStart)
				atStart();
			return true;
		}
		++nReplay;
		maxBefore = (std::max)(maxBefore, static_cast<uint32_t>(before.size()));

		// Use the same SetupMove/RunCommand/FinishMove path as Run() (replay=false, ticks=0) so online pending lists
		// or m_bHasBeenPredicted on queued commands cannot make PlayerRunCommand skip the replay and fail CommandStart.
		bool reached = false;
		RunRaw(pController, pPawn, pCommand, before, 0, [&](int index) -> bool
			{
				if (index != 0)
					return false;
				if (atStart)
					atStart();
				reached = true;
				return true;
			}, false);

		if (!reached)
			++nFail;
		report();
		return reached;
	}
}
