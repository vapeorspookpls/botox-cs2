#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "run_command_trial.h"
#include "net_queue.h"
#include "exact_start.h"
#include "cpu_match.h"
#include "../../schema/schema.h"
#include "../../../valve/interfaces/global_vars.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <string>

namespace {
constexpr float kTickInterval = 1.0f / 64.0f;

bool ServerCopy(uintptr_t from, void* to, size_t size)
{
	__try { std::memcpy(to, reinterpret_cast<const void*>(from), size); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ServerWrite(uintptr_t to, const void* from, size_t size)
{
	__try { std::memcpy(reinterpret_cast<void*>(to), from, size); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// server.dll's own schema scope: its classes share names with client.dll's (CGameSceneNode, CCSPlayer_MovementServices) at
// other offsets. className null = the first class declaring the field.
uint32_t ServerField(CSchemaSystemTypeScope* scope, const char* className, const char* fieldName)
{
	for (int i = 0; i < scope->uNumDeclaredClasses; ++i)
	{
		CSchemaDeclaredClass* declared = scope->pDeclaredClasses[i].pDeclaredClass;
		CSchemaClassBinding* binding = declared ? declared->pClass : nullptr;
		if (!binding || !binding->szName || !binding->pFields || (className && std::strcmp(binding->szName, className)))
			continue;
		for (int f = 0; f < binding->uNumFields; ++f)
			if (binding->pFields[f].szName && !std::strcmp(binding->pFields[f].szName, fieldName))
				return binding->pFields[f].uOffset;
	}
	return 0;
}

struct ServerOffsets
{
	bool Ok = false, Told = false;
	HMODULE Module = nullptr;
	ULONGLONG Tried = 0;
	// server.dll CGameEntitySystem* global: the 91 call sites of server GetEntityByIndex (0x180c0d550, same code as client
	// 0x1809f6210: identity chunks [es+0x10 + (i>>9)*8], 0x70 each, handle at +0x10) load it (0x182175e98, 1.42.0.1)
	uintptr_t Global = 0;
	CSchemaSystemTypeScope* Scope = nullptr;
	uint32_t Body = 0, SceneNode = 0, AbsOrigin = 0, AbsVelocity = 0, BaseVelocity = 0, Flags = 0, Services = 0, Remainder = 0, DuckAmount = 0, LastCommand = 0;
};

const ServerOffsets& Server()
{
	static ServerOffsets o;
	const HMODULE module = GetModuleHandleA("server.dll");
	if (module != o.Module)
	{
		o = ServerOffsets{};
		o.Module = module;
	}
	if (o.Ok || !module || GetTickCount64() - o.Tried < 2000)
		return o;
	o.Tried = GetTickCount64();
	CSchemaSystemTypeScope* scope = Interfaces::pSchemaSystem ? Interfaces::pSchemaSystem->FindTypeScopeForModule("server.dll") : nullptr;
	if (!scope || !scope->pDeclaredClasses)
		return o;
	o.Scope = scope;
	o.Global = reinterpret_cast<uintptr_t>(Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("server.dll", "48 8B 0D ? ? ? ? 8B D0 E8 ? ? ? ? 48 8B D8 4D 85 F6"), 3, 7));
	o.Body = ServerField(scope, "CBaseEntity", "m_CBodyComponent");
	o.SceneNode = ServerField(scope, nullptr, "m_pSceneNode");
	o.AbsOrigin = ServerField(scope, "CGameSceneNode", "m_vecAbsOrigin");
	o.AbsVelocity = ServerField(scope, "CBaseEntity", "m_vecAbsVelocity");
	o.BaseVelocity = ServerField(scope, "CBaseEntity", "m_vecBaseVelocity");
	o.Flags = ServerField(scope, "CBaseEntity", "m_fFlags");
	o.Services = ServerField(scope, "CBasePlayerPawn", "m_pMovementServices");
	o.Remainder = ServerField(scope, "CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
	o.DuckAmount = ServerField(scope, "CCSPlayer_MovementServices", "m_flDuckAmount");
	o.LastCommand = ServerField(scope, "CPlayer_MovementServices", "m_nLastCommandNumberProcessed");
	o.Ok = o.Global && o.Body && o.SceneNode && o.AbsOrigin && o.AbsVelocity && o.BaseVelocity && o.Flags && o.Services && o.Remainder && o.DuckAmount && o.LastCommand;
	if (o.Ok || !o.Told)
		MESSAGE_INFO("[prediction] server peek %s: entity system global %p, body %x node %x origin %x velocity %x base %x flags %x services %x jump error %x duck %x last cmd %x",
			o.Ok ? "ready" : "missing a piece", reinterpret_cast<void*>(o.Global), o.Body, o.SceneNode, o.AbsOrigin, o.AbsVelocity, o.BaseVelocity, o.Flags, o.Services,
			o.Remainder, o.DuckAmount, o.LastCommand);
	o.Told = true;
	return o;
}

int s_LastDelta = 0;
uint32_t s_LastPredictedCmd = 0;
void* s_LastPredictedClient = nullptr;
// tick whose commands the engine already predicted before the game's CreateMove (Prediction::RunBeforeCreateMove)
int s_EngineTick = 0;

bool AlreadyPredictedThisCmd(const CUserCmd* pCmd, void* pClient, int delta)
{
	return pCmd && delta > 0 && s_LastPredictedClient == pClient && s_LastPredictedCmd == pCmd->CommandNumber;
}

bool CanEnginePredictAfterCreateMove(const CUserCmd* pCmd, int delta)
{
	if (!pCmd || delta <= 0)
		return false;

	// CUserCmd + 0x90: prediction state (2 = unpredicted, engine2!ClientSidePredict will predict after CreateMove returns)
	return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(pCmd) + 0x90) == 2;
}

uint8_t* GetClientPrediction()
{
	static uint8_t* s_Prediction = nullptr;
	if (s_Prediction)
		return s_Prediction;

	HMODULE clientMod = GetModuleHandleA("client.dll");
	if (!clientMod)
		return nullptr;

	using CreateInterfaceFn = void* (*)(const char* name, int* pReturn);
	auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(clientMod, "CreateInterface"));
	if (!create)
		return nullptr;

	s_Prediction = static_cast<uint8_t*>(create("Source2ClientPrediction001", nullptr));
	return s_Prediction;
}

uint8_t* GetPredictionSplit(uint8_t* pPrediction)
{
	if (!pPrediction)
		return nullptr;

	// CPrediction + 0x50: split count, CPrediction + 0x58: pSplit array (verified in client.dll 1.42.0.1)
	const int32_t splitCount = *reinterpret_cast<const int32_t*>(pPrediction + 0x50);
	uint8_t* pSplit = *reinterpret_cast<uint8_t* const*>(pPrediction + 0x58);
	return (splitCount > 0 && pSplit) ? pSplit : nullptr;
}

int ComputeDelta(const uint8_t* pSplit)
{
	if (!pSplit)
		return 0;

	// pSplit + 0x84: m_nServerTickCount, pSplit + 0x88: m_nCurrentTickcount (verified in client.dll 1.42.0.1)
	const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
	const int32_t currentTick = *reinterpret_cast<const int32_t*>(pSplit + 0x88);
	return currentTick - serverTick;
}

void RestoreEntityToSlot(int slot, bool useClientInterpTick)
{
	using SetInterpolationPhaseFn = void(__fastcall*)(void*, float);
	using RestorePredictionEntityFn = void(__fastcall*)(void*, void*, int);
	using GetClientTickFn = int(__fastcall*)(void*);

	static auto SetInterpolationPhase = reinterpret_cast<SetInterpolationPhaseFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 48 81 EC ? ? ? ? 8B 35"));
	static auto RestorePredictionEntity = reinterpret_cast<RestorePredictionEntityFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 44 89 40 18 55 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 48"));

	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	uint8_t* pPrediction = GetClientPrediction();
	uint8_t* pSplit = GetPredictionSplit(pPrediction);
	if (!SetInterpolationPhase || !RestorePredictionEntity || !pClient || !pSplit)
		return;

	int targetTick = 0;
	if (useClientInterpTick)
	{
		// CNetworkGameClient vtable[5] (+0x28): GetClientTick() (verified in client.dll 1.42.0.1)
		const auto vtable = *reinterpret_cast<const uintptr_t* const*>(pClient);
		auto getClientTick = reinterpret_cast<GetClientTickFn>(vtable[5]);
		targetTick = getClientTick(pClient);
	}
	else
	{
		// RestoreBeforeMove must evaluate at the exact uninterpolated tick of `slot` (`m_nServerTickCount + slot + 1`),
		// otherwise GetClientTick() lags on online servers and interpolates m_vecAbsOrigin / m_vecAbsVelocity backwards.
		const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
		targetTick = (slot >= 0) ? (serverTick + slot + 1) : serverTick;
	}

	SetInterpolationPhase(nullptr, static_cast<float>(targetTick) * kTickInterval);
	RestorePredictionEntity(pPrediction, pSplit, slot);
}

} // namespace

static PredictedState Capture(C_CSPlayerPawn* pPawn)
{
	PredictedState state;
	if (!pPawn || !pPawn->GetSceneNode())
		return state;

	state.Valid = true;
	state.Flags = pPawn->GetFlags();
	state.Velocity = pPawn->GetAbsVelocity();
	state.Origin = pPawn->GetSceneNode()->GetAbsOrigin();
	return state;
}

namespace {
uint32_t JumpErrorRows = 0, JumpErrorBehind = 0, JumpErrorSynced = 0, OriginSynced = 0;
float JumpErrorMaxOff = 0.f, OriginMaxOff = 0.f, VelocityMaxOff = 0.f;

exact_start::Book ExactStarts;
exact_start::Rests ServerRests;
uint32_t RestFixes = 0, RestFollows = 0;
float RestFixMax = 0.f;
cpu_match::Judge CpuJudge;
uint32_t StartsPutBack = 0, StartsElsewhere = 0, StartsSame = 0;
float StartOriginOff = 0.f, StartVelocityOff = 0.f, StartRestOff = 0.f;
// where in a run the put backs / real mispredictions fall (a run = the engine predicting from a cmd's start on)
// [0] a snapshot run's first cmd (server data), [1] the newest cmd predicted again (no server data), [2] later in a run
uint32_t PutBackAt[3] = {}, ElsewhereAt[3] = {}, PutBackNotRounding = 0, PiecesWentOn = 0;
uint32_t NotRounding[5] = {}; // x, y, z, velocity, rest: put backs at a run's first cmd the net's rounding cannot explain
float PutBackAxis[7] = {};
uint32_t PieceLabel = 0, RunLabel = 0, NewestLabel = 0;
bool RunLogged = false;

// tick starts against the end they go on from: [0] real prediction, [1] our trials; by exact_start::Link
exact_start::Chain RealChain, TrialChain;
uint64_t TrialSerial = 0;
int TrialTick = 0, RunPieces = 0;
uint32_t Links[2][4] = {};
float LinkBreakOff[2] = {};

// listen server: its exact end of a cmd vs the client's start of the next (taken before SyncJumpError writes)
struct
{
	bool Armed = false;
	uint32_t Label = 0;
	float Server[3] = {};
	ULONGLONG Last = 0;
} Proof;

}

void Prediction::RestoreBeforeMove(CUserCmd* pCmd)
{
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
	{
		s_LastDelta = 0;
		return;
	}

	uint8_t* pSplit = GetPredictionSplit(GetClientPrediction());
	const int delta = ComputeDelta(pSplit);
	if (AlreadyPredictedThisCmd(pCmd, pClient, delta))
		return;

	s_LastDelta = delta;
	// RunBeforeCreateMove already ran the engine's prediction on the command the last pass left, so the pawn is where it
	// ended and this command starts. The slot restore is the fallback: engine2 signature / network client unavailable, the
	// run failed, or a new tick began between the two calls.
	if (s_EngineTick != 0 && s_EngineTick == GlobalVars::GetTickCount())
		return;
	RestorePreEntity(pCmd);
}

static void TickCompareReport(uint32_t command, const float node[3], const Vector3D& velocity);

bool Prediction::Run(CUserCmd* pCmd)
{
	Pre = Post = {};
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	CCSPlayerController* const controller = Globals::LocalPlayerController;
	if (!pCmd || !pawn || !pClient)
		return false;

	if (AlreadyPredictedThisCmd(pCmd, pClient, s_LastDelta))
		return Pre.Valid && Post.Valid;

	Pre = Capture(pawn);

	float node[3];
	if (Pre.Valid && RunCommandTrial::NodeOrigin(pawn, node))
		TickCompareReport(pCmd->CommandNumber, node, Pre.Velocity);

	// first pass of the next cmd: the engine's start should be where it predicted the last cmd to end. A server snapshot that
	// disagreed makes client.dll PostNetworkDataReceived (0x180be3450) drop every predicted slot and re-predict from the server
	// state (CPrediction::Update 0x180bee010 "full repredict"): that shows here.
	if (Pre.Valid && TrialCommand + 1 == pCmd->CommandNumber && CorrectionChecked != pCmd->CommandNumber && RunCommandTrial::NodeOrigin(pawn, node))
	{
		CorrectionChecked = pCmd->CommandNumber;
		++Checked;
		// node origin only: the drawn abs origin interpolates between ticks (12-06 [camera] lines: abs walks, org holds), velocity
		// might too; a velocity-only correction moves the origin one tick later anyway
		const float distance = (Vector3D(node[0], node[1], node[2]) - TrialEnd).Length();
		const float speed = (Pre.Velocity - TrialVelocity).Length();
		if (distance > 0.001f)
		{
			++Corrections;
			MaxCorrection = (std::max)(MaxCorrection, distance);
			MaxVelocityCorrection = (std::max)(MaxVelocityCorrection, speed);
		}
	}

	// Post = a 1 tick trial (the game's movement on a snapshot, restored after), not engine2 ClientSidePredict: every predict
	// run steps the own animgraph a tick (pawn vt[0x498] -> client 0x180959bf0; the client keeps m_nLastExecutedCommandTick at
	// -1, nothing dedupes), so ours + the engine's after CreateMove ran 3rd person / first person legs at 2x (12-07 a/b)
	PostNodeValid = false;
	static std::vector<CUserCmd*> before;
	if (controller && pawn->IsEntityAlive() && RunCommandTrial::Ready() && !RunCommandTrial::Running() &&
		RunCommandTrial::CommandStart(controller, pawn, pCmd, {}) && RunCommandTrial::Unpredicted(controller, pawn, pCmd, before))
	{
		RunCommandTrial::Run(controller, pawn, pCmd, before, 1, [&](int) -> bool
			{
				Post = Capture(pawn);
				PostNodeValid = RunCommandTrial::NodeOrigin(pawn, node);
				return true;
			}, false);
	}
	if (PostNodeValid)
	{
		PostNode = Vector3D(node[0], node[1], node[2]);
		Post.Origin = PostNode;
		TrialCommand = pCmd->CommandNumber;
		TrialEnd = PostNode;
		TrialVelocity = Post.Velocity;
	}
	PostCommand = pCmd->CommandNumber;
	s_LastPredictedCmd = pCmd->CommandNumber;
	s_LastPredictedClient = pClient;
	return Pre.Valid && Post.Valid;
}

void Prediction::RestorePreEntity(const CUserCmd* pCmd)
{
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
		return;
	const int delta = ComputeDelta(GetPredictionSplit(GetClientPrediction()));
	if (!CanEnginePredictAfterCreateMove(pCmd, delta))
		return;
	const auto* raw = reinterpret_cast<const uint8_t*>(pCmd);
	const bool hasBeenPredicted = raw[0x8C] != 0;
	const int preSlot = hasBeenPredicted ? (delta - 1) : (delta >= 2 ? delta - 2 : -1);
	RestoreEntityToSlot(preSlot, false);
}

// client 0x18080cf60 (murky CalculateShootPosition, 12-06 build): the server's shoot position check (strings "calculated shoot
// time [ #%d + %.3f ] does not match time from cmd", "Shoot pos for player %s does not match"). (out, pawn, time, cmd pos, cmd
// time): time + ~1 tick looked up in the weapon services' 32 entry shoot position history (+0xe8, lerp of the bracketing pair),
// miss -> services vt[32] current eye. cmd pos / time only feed those dev logs: null skips them.
struct ShootTime { int32_t Tick; float Fraction; };
using CalculateShootPosition_t = Vector3D*(__fastcall*)(Vector3D*, C_CSPlayerPawn*, const ShootTime*, const Vector3D*, const ShootTime*);

static bool SehCalculateShootPosition(CalculateShootPosition_t calculate, Vector3D* out, C_CSPlayerPawn* pawn, const ShootTime* time)
{
	__try
	{
		calculate(out, pawn, time, nullptr, nullptr);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

namespace {
// the server entity with this client entity's index (indices are the same on both sides), its scene node and movement services
bool ServerPawn(const ServerOffsets& o, void* clientPawn, uintptr_t& entity, uintptr_t& node, uintptr_t& services)
{
	const int index = EntitySystem::GetEntityIndex(static_cast<C_BaseEntity*>(clientPawn));
	if (index < 0 || index > 0x7ffe)
		return false;
	uintptr_t es = 0, chunk = 0, body = 0;
	uint32_t handle = 0;
	if (!ServerCopy(o.Global, &es, 8) || !es || !ServerCopy(es + 0x10 + static_cast<uintptr_t>(index >> 9) * 8, &chunk, 8) || !chunk)
		return false;
	const uintptr_t identity = chunk + static_cast<uintptr_t>(index & 0x1ff) * 0x70;
	if (!ServerCopy(identity + 0x10, &handle, 4) || static_cast<int>(handle & 0x7fff) != index || !ServerCopy(identity, &entity, 8) || !entity)
		return false;
	return ServerCopy(entity + o.Body, &body, 8) && body && ServerCopy(body + o.SceneNode, &node, 8) && node &&
		ServerCopy(entity + o.Services, &services, 8) && services;
}

struct DiffField
{
	const char* Name;
	uint32_t Client, Server, Size;
	bool Pawn;
};

// fields one class declares on the server, sized by the next field's offset; 8-byte fields (pointers) skipped, structs past
// 16 bytes compared after their first 8 (vtable)
void AddDiffFields(std::vector<DiffField>& out, CSchemaSystemTypeScope* scope, const char* clientClass, const char* serverClass, bool pawn,
	const std::vector<const char*>& only)
{
	for (int i = 0; i < scope->uNumDeclaredClasses; ++i)
	{
		CSchemaDeclaredClass* declared = scope->pDeclaredClasses[i].pDeclaredClass;
		CSchemaClassBinding* binding = declared ? declared->pClass : nullptr;
		if (!binding || !binding->szName || !binding->pFields || std::strcmp(binding->szName, serverClass))
			continue;
		for (int f = 0; f < binding->uNumFields; ++f)
		{
			const CSchemaField& field = binding->pFields[f];
			if (!field.szName || (!only.empty() && std::none_of(only.begin(), only.end(), [&](const char* n) { return !std::strcmp(n, field.szName); })))
				continue;
			uint32_t end = binding->uSize;
			for (int g = 0; g < binding->uNumFields; ++g)
				if (binding->pFields[g].uOffset > field.uOffset && binding->pFields[g].uOffset < end)
					end = binding->pFields[g].uOffset;
			const uint32_t size = end > field.uOffset ? (std::min)(end - field.uOffset, 0x40u) : 0;
			const uint32_t client = SchemaManager::FindOffsetIn(clientClass, field.szName);
			if (size && size != 8 && client)
				out.push_back({ field.szName, client, field.uOffset, size, pawn });
		}
		return;
	}
}
}

int Prediction::ServerDiff(void* clientPawn, uint32_t& serverCommand, char* out, size_t size)
{
	out[0] = 0;
	const ServerOffsets& o = Server();
	uintptr_t entity = 0, node = 0, services = 0;
	if (!o.Ok || !clientPawn || !ServerPawn(o, clientPawn, entity, node, services) || !ServerCopy(services + o.LastCommand, &serverCommand, 4))
		return -1;
	static std::vector<DiffField> fields;
	static CSchemaSystemTypeScope* built = nullptr;
	if (built != o.Scope)
	{
		built = o.Scope;
		fields.clear();
		AddDiffFields(fields, o.Scope, "CCSPlayer_MovementServices", "CCSPlayer_MovementServices", false, {});
		AddDiffFields(fields, o.Scope, "CPlayer_MovementServices_Humanoid", "CPlayer_MovementServices_Humanoid", false, {});
		AddDiffFields(fields, o.Scope, "CPlayer_MovementServices", "CPlayer_MovementServices", false, {});
		AddDiffFields(fields, o.Scope, "C_BaseEntity", "CBaseEntity", true,
			{ "m_hGroundEntity", "m_MoveType", "m_nActualMoveType", "m_flGravityScale", "m_flWaterLevel", "m_fFlags", "m_flFriction", "m_vecBaseVelocity", "m_vecAbsVelocity" });
		MESSAGE_INFO("[prediction] server diff: %d fields compared", static_cast<int>(fields.size()));
	}
	const uintptr_t clientServices = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(clientPawn) + SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices"));
	if (!clientServices)
		return -1;
	int count = 0;
	size_t used = 0;
	for (const DiffField& field : fields)
	{
		uint8_t c[0x40], s[0x40];
		const uintptr_t clientBase = field.Pawn ? reinterpret_cast<uintptr_t>(clientPawn) : clientServices;
		const uintptr_t serverBase = field.Pawn ? entity : services;
		if (!ServerCopy(clientBase + field.Client, c, field.Size) || !ServerCopy(serverBase + field.Server, s, field.Size))
			continue;
		const uint32_t skip = field.Size > 16 ? 8 : 0;
		if (!std::memcmp(c + skip, s + skip, field.Size - skip))
			continue;
		++count;
		if (used + 200 >= size)
			continue;
		int n = snprintf(out + used, size - used, " %s", field.Name);
		if (n > 0) used += n;
		if (field.Size == 4)
		{
			float cf, sf;
			std::memcpy(&cf, c, 4);
			std::memcpy(&sf, s, 4);
			uint32_t ci, si;
			std::memcpy(&ci, c, 4);
			std::memcpy(&si, s, 4);
			n = snprintf(out + used, size - used, " client %g/%d server %g/%d;", cf, static_cast<int>(ci), sf, static_cast<int>(si));
		}
		else
		{
			n = snprintf(out + used, size - used, " (%u bytes) client", field.Size);
			if (n > 0) used += n;
			for (uint32_t k = skip; k < field.Size && k < skip + 24 && used + 8 < size; ++k) { n = snprintf(out + used, size - used, "%02x", c[k]); if (n > 0) used += n; }
			n = snprintf(out + used, size - used, " server");
			if (n > 0) used += n;
			for (uint32_t k = skip; k < field.Size && k < skip + 24 && used + 8 < size; ++k) { n = snprintf(out + used, size - used, "%02x", s[k]); if (n > 0) used += n; }
			n = snprintf(out + used, size - used, ";");
		}
		if (n > 0) used += n;
	}
	return count;
}

bool Prediction::ServerPlayerOf(void* clientPawn, uint32_t& command, uint32_t (&words)[12])
{
	const ServerOffsets& o = Server();
	if (!o.Ok || !clientPawn)
		return false;
	uintptr_t entity = 0, node = 0, services = 0;
	uint32_t before = 0, after = 0;
	if (!ServerPawn(o, clientPawn, entity, node, services))
		return false;
	// the server may run on another thread: a cmd run between the reads tears the row
	if (!ServerCopy(services + o.LastCommand, &before, 4) ||
		!ServerCopy(node + o.AbsOrigin, words, 12) || !ServerCopy(entity + o.AbsVelocity, words + 3, 12) ||
		!ServerCopy(entity + o.BaseVelocity, words + 6, 12) || !ServerCopy(services + o.Remainder, words + 9, 4) ||
		!ServerCopy(services + o.DuckAmount, words + 10, 4) || !ServerCopy(entity + o.Flags, words + 11, 4) ||
		!ServerCopy(services + o.LastCommand, &after, 4) || before != after || !before)
		return false;
	command = before;
	return true;
}

// Listen server: z is rounded to 1/64 with the rest in m_flAccumulatedJumpError, set at the jump (client 0x1808c4287 /
// 0x1808e86b0: rest = z - round64(z)). 12-10 log8: client and server rest differ by a constant per air phase, origins equal,
// so a catch on a rounding edge holds on one side and falls on the other. Writing the server's into the client lost:
// CPrediction::Update restores the client's own copy before the engine predicts (log 12-10 09:10: trial == server, engine
// prediction fell). The server keeps what it is given, so it takes the client's rest at the end of cmd - 1.
void Prediction::SyncJumpError(const CUserCmd* pCmd)
{
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	const ServerOffsets& o = Server();
	uint32_t command = 0, words[12];
	uintptr_t entity = 0, node = 0, services = 0;
	if (!pawn || !pCmd || !Prediction::ServerPlayerOf(pawn, command, words) || !ServerPawn(o, pawn, entity, node, services))
		return;
	++JumpErrorRows;
	if (command + 1 != pCmd->CommandNumber)
	{
		++JumpErrorBehind;
		return;
	}
	// the client runs cmd N with m_nLastCommandNumberProcessed = N - 1: the server's `command` is the next cmd's label
	float proofEnd[3];
	std::memcpy(proofEnd, words, 12);
	const bool snapsHere = exact_start::Snap(proofEnd[0]) != proofEnd[0] || exact_start::Snap(proofEnd[1]) != proofEnd[1] || exact_start::Snap(proofEnd[2]) != proofEnd[2];
	if (!Proof.Armed && snapsHere && GetTickCount64() - Proof.Last >= 3000)
	{
		Proof.Armed = true;
		Proof.Label = command;
		std::memcpy(Proof.Server, words, 12);
	}
	static const uint32_t servicesOffset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices");
	static const uint32_t errorOffset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
	const uintptr_t clientServices = servicesOffset ? *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(pawn) + servicesOffset) : 0;
	if (!clientServices || !errorOffset)
		return;
	const float client = *reinterpret_cast<float*>(clientServices + errorOffset);
	float server;
	std::memcpy(&server, &words[9], 4);
	const bool error = std::isfinite(client) && std::memcmp(&client, &server, 4) != 0 && ServerWrite(services + o.Remainder, &client, 4);

	// 12-10 log16: a hold keeps x (vx 0), the client's x = the net-quantized origin, the server's exact one 2-30 ulps off across
	// the wall; holds off that grid (gap 0.0272) fell on the server after 1-3 cmds. Rounding-size gaps only, never a correction.
	static const uint32_t velocityOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_vecAbsVelocity");
	float origin[3], velocity[3], serverOrigin[3], serverVelocity[3];
	float originOff = 0.f, velocityOff = 0.f;
	bool finite = velocityOffset && RunCommandTrial::PredictedOrigin(pawn, origin);
	if (finite)
	{
		std::memcpy(velocity, reinterpret_cast<const uint8_t*>(pawn) + velocityOffset, 12);
		std::memcpy(serverOrigin, words, 12);
		std::memcpy(serverVelocity, words + 3, 12);
		for (int k = 0; k < 3; ++k)
		{
			// origin = node m_vecOrigin = Snap(abs): compare the client's exact end (chain) if it is that copy, else a copy of the
			// server's exact abs is no difference
			if (RealChain.Have && RealChain.Label + 1 == command && exact_start::Snap(RealChain.End[k]) == origin[k])
				origin[k] = RealChain.End[k];
			else if (origin[k] == exact_start::Snap(serverOrigin[k]))
				origin[k] = serverOrigin[k];
			finite = finite && std::isfinite(origin[k]) && std::isfinite(velocity[k]);
			originOff = (std::max)(originOff, std::fabs(origin[k] - serverOrigin[k]));
			velocityOff = (std::max)(velocityOff, std::fabs(velocity[k] - serverVelocity[k]));
		}
	}
	const bool moved = finite && originOff <= 1.f / 256.f && velocityOff <= 0.01f &&
		(std::memcmp(origin, serverOrigin, 12) || std::memcmp(velocity, serverVelocity, 12)) &&
		ServerWrite(node + o.AbsOrigin, origin, 12) && ServerWrite(entity + o.AbsVelocity, velocity, 12);

	uint32_t after = 0;
	if (!ServerCopy(services + o.LastCommand, &after, 4) || after != command)
		return;
	if (error)
	{
		++JumpErrorSynced;
		JumpErrorMaxOff = (std::max)(JumpErrorMaxOff, std::fabs(client - server));
	}
	if (moved)
	{
		++OriginSynced;
		OriginMaxOff = (std::max)(OriginMaxOff, originOff);
		VelocityMaxOff = (std::max)(VelocityMaxOff, velocityOff);
	}
}

Vector3D Prediction::ShootPosition(CUserCmd* pCmd)
{
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	if (!pawn || !pawn->GetSceneNode())
		return {};
	const Vector3D drawn = pawn->GetEyePosition();
	if (!pCmd)
		return drawn;

	static const auto calculate = reinterpret_cast<CalculateShootPosition_t>(Utils::Memory::SignatureScan("client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 56 48 83 EC 60 44 8B 92 ? ? ? ?"));
	static bool told = false;
	if (!calculate && !told)
	{
		told = true;
		MESSAGE_ERROR("[prediction] CalculateShootPosition sig missing: aimbot eye = drawn eye");
	}

	++ShootCalls;
	// the shot's frame: the entry the attack started in, else the newest one (the view the aimbot just aimed with)
	const auto& history = pCmd->CSGOUserCmd.InputHistoryEntry;
	const int count = history.pRep ? history.nCurrentSize : 0;
	const int start = pCmd->CSGOUserCmd.Attack1StartHistoryIndex;
	const CSGOInputHistoryEntryPB* entry = count > 0 ? history.pRep->tElements[(start >= 0 && start < count) ? start : count - 1] : nullptr;
	if (!calculate || !entry || entry->PlayerTickCount <= 0)
	{
		++ShootMisses;
		return drawn;
	}

	const ShootTime time{ entry->PlayerTickCount, entry->PlayerTickFraction };
	Vector3D out = drawn;
	if (!SehCalculateShootPosition(calculate, &out, pawn, &time))
	{
		++ShootMisses;
		return drawn;
	}

	// a lookup that lands far off is a wrong time or layout: keep the drawn eye
	const float diff = (out - drawn).Length();
	if (!std::isfinite(diff) || diff > 64.f)
	{
		++ShootMisses;
		return drawn;
	}
	MaxShootDiff = (std::max)(MaxShootDiff, diff);
	return out;
}

namespace
{
	// engine2 CNetworkGameClient (1.42.0.1 vtable 0x1805d0770; the NetworkGameClientWrapper hook is its [81]):
	//   [9]  the last cmd the server executed (this + 0x2c3578, every snapshot's last_cmd_number_executed)
	//   [10] that cmd ran as a server substitute: executed, never received (0x1800694f0 flags (last received, last executed]
	//        in a 256 ring at this + 0x2c35a8). client.dll PostNetworkDataReceived asks [10] per acked cmd: "Cmd %d likely
	//        server substitute".
	// The server queues one cmd per tick (cq_enable). An empty queue makes it copy the last cmd it got minus subtick moves, key
	// presses and weapon switch (server.dll 0x180ecc420 -> 0x180b4eb70 mode 0); the real cmd then runs late at frametime 0
	// (0x180c79cc0, sv_late_commands_allowed). Whatever a trick wrote into that cmd's subtick steps never happens on the server.
	void* NetClient()
	{
		static void* checked = nullptr;
		static bool usable = false;
		void* const client = NetworkGameClientWrapper::pNetworkGameClientWrapper;
		if (!client)
			return nullptr;
		if (client != checked)
		{
			checked = client;
			void** const vtable = *static_cast<void***>(client);
			const uint8_t* const last = static_cast<const uint8_t*>(vtable[9]);
			const uint8_t* const substituted = static_cast<const uint8_t*>(vtable[10]);
			// [9] mov eax, [rcx + X]; ret   [10] test edx, edx; jle; cmp edx, [rcx + X] (the same X)
			usable = last[0] == 0x8B && last[1] == 0x81 && last[6] == 0xC3 && substituted[0] == 0x85 && substituted[1] == 0xD2 &&
				substituted[2] == 0x7E && substituted[4] == 0x3B && substituted[5] == 0x91 && !std::memcmp(last + 2, substituted + 6, 4);
			MESSAGE_INFO("[prediction] server substitute check %s", usable ? "ready" : "off: CNetworkGameClient [9] / [10] bytes differ (game update)");
		}
		return usable ? client : nullptr;
	}

	int LastExecuted(void* client)
	{
		return reinterpret_cast<int(__fastcall*)(void*)>((*static_cast<void***>(client))[9])(client);
	}

	bool Substituted(void* client, int command)
	{
		return reinterpret_cast<bool(__fastcall*)(void*, int)>((*static_cast<void***>(client))[10])(client, command);
	}

	// engine2 cl_tickpacket_desired_queuelength (float 0..5, default 0, not archived; cl_net_buffer_ticks writes it too). Every
	// send (0x1800611a0 / 0x180062f90) turns max(it, sv_cq_min_queue) ticks + cl_tickpacket_recvmargin_desired (5 ms) into the
	// cl_cq_min_queue userinfo and paces cmds to arrive that early; the server then keeps that many queued (server.dll 0x180b62520
	// clamps 0..2). At 0 any cmd more than 5 ms late finds the queue empty and gets substituted. Past queue 2 the margin itself
	// grows (net_queue.h MarginMs): the clock aims the earliest arrival at it, the server keeps up to 150 ms queued.
	struct NetVar
	{
		const char* Name;
		CConVar* Var = nullptr;
		bool Looked = false;
		net_queue::Hold Held;
	};

	struct NetState
	{
		NetVar Queue{ "cl_tickpacket_desired_queuelength" };
		NetVar Margin{ "cl_tickpacket_recvmargin_desired" };
		net_queue::Auto Auto;
		ULONGLONG RateStart = 0;
		int RateCount = 0, CmdRate = 64; // cmds/s over the last window, log only
		ULONGLONG MadeMs[256] = {};      // cmd & 0xff: when it was made
		uint32_t LocalSubstituteCount = 0;
		int LastChecked = 0;
		uint32_t Current = 0;
		uint64_t TrialsSeen = 0;
		uint8_t TrialCmd[256] = {}; // cmd & 0xff: a movement trial ran for it
		float WorkMs[256] = {};     // cmd & 0xff: our CreateMove time over its passes
		uint32_t Acked = 0, SubstituteCount = 0, TrialSubstituteCount = 0, SlowCount = 0, SlowSubstituteCount = 0;
		float MaxWorkMs = 0.f;
		ULONGLONG LastLog = 0;
		struct AckedCmd { int Command = 0; bool Substitute = false; } Seen[256]; // number & 0xff: what the server ran
	} netState;

	float GetNumber(const CConVar* var)
	{
		switch (var->nType)
		{
		case 3: return static_cast<float>(var->value.i32);
		case 4: return static_cast<float>(var->value.u32);
		case 8: return static_cast<float>(var->value.db);
		default: return var->value.fl;
		}
	}

	void SetNumber(CConVar* var, float value)
	{
		switch (var->nType)
		{
		case 3: var->value.i32 = static_cast<int>(std::lround(value)); break;
		case 4: var->value.u32 = static_cast<uint32_t>(std::lround((std::max)(value, 0.f))); break;
		case 8: var->value.db = value; break;
		default: var->value.fl = value; break;
		}
	}

	CConVar* FindNetVar(NetVar& v)
	{
		if (!v.Looked)
		{
			v.Looked = true;
			v.Var = Interfaces::pConVar ? Interfaces::pConVar->FindVar(v.Name) : nullptr;
			const uint32_t type = v.Var ? v.Var->nType : 0xffffffffu;
			if (v.Var && !net_queue::NumberType(type))
				v.Var = nullptr;
			if (!v.Var)
			{
				MESSAGE_ERROR("[prediction] %s missing or not a number (type %d): high ping buffer part off", v.Name, static_cast<int>(type));
			}
			else
			{
				MESSAGE_INFO("[prediction] %s found, type %u, flags 0x%x, value %.0f", v.Name, type, v.Var->nFlags, GetNumber(v.Var));
			}
		}
		return v.Var;
	}

	void Release(NetVar& v, const char* why)
	{
		if (!v.Held.Applied || !v.Var)
			return;
		if (&v == &netState.Queue)
		{
			// the game sets the queue from cl_net_buffer_ticks (client 0x18105be80); a change to exactly our value is invisible to Take
			static CConVar* const buffer = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_net_buffer_ticks") : nullptr;
			if (buffer && buffer->nType == 3) // 3 = int32
				v.Held.User = static_cast<float>(buffer->value.i32);
		}
		SetNumber(v.Var, net_queue::Release(v.Held, GetNumber(v.Var)));
		MESSAGE_INFO("[prediction] %s back to %.0f (%s)", v.Name, GetNumber(v.Var), why);
	}

	void Hold(NetVar& v, float target, int ping, bool substituted)
	{
		if (!FindNetVar(v))
			return;
		const float value = GetNumber(v.Var);
		const float want = net_queue::Take(v.Held, value, target);
		if (value != want)
		{
			MESSAGE_INFO("[prediction] %s %.0f -> %.0f (auto %d, ping %d ms%s)", v.Name, value, want, netState.Auto.Level, ping, substituted ? ", the server substituted our cmds" : "");
			SetNumber(v.Var, want);
		}
	}

	void QueueRestore(const char* why)
	{
		Release(netState.Queue, why);
		Release(netState.Margin, why);
	}

	void QueueApply(int level, int ping, bool substituted)
	{
		Hold(netState.Queue, static_cast<float>(net_queue::QueueTicks(level)), ping, substituted);
		if (level > 2)
			Hold(netState.Margin, net_queue::MarginMs(level), ping, substituted);
		else
			Release(netState.Margin, "auto: queue alone holds");
	}
}

// a cmd that took this long here may go out after the server's queue ran dry
constexpr float SLOW_CMD_MS = 8.f;

void Prediction::NetTick(CUserCmd* pCmd, double workMs)
{
	if (!pCmd)
		return;

	// trials run before this in the same CreateMove pass: they belong to this cmd
	const uint32_t command = pCmd->CommandNumber;
	const ULONGLONG now = GetTickCount64();
	if (command != netState.Current)
	{
		netState.Current = command;
		++netState.RateCount;
		netState.MadeMs[command & 0xff] = now;
		netState.TrialCmd[command & 0xff] = 0;
		netState.WorkMs[command & 0xff] = 0.f;
	}
	float& work = netState.WorkMs[command & 0xff];
	const bool wasSlow = work > SLOW_CMD_MS;
	work += static_cast<float>(workMs);
	netState.SlowCount += !wasSlow && work > SLOW_CMD_MS;
	netState.MaxWorkMs = (std::max)(netState.MaxWorkMs, work);
	if (const uint64_t trials = RunCommandTrial::Trials(); trials != netState.TrialsSeen)
	{
		netState.TrialsSeen = trials;
		netState.TrialCmd[command & 0xff] = 1;
	}

	bool substituted = false;
	if (void* const client = NetClient())
	{
		const int executed = LastExecuted(client);
		for (int number = net_queue::FirstUnchecked(netState.LastChecked, executed); number <= executed; ++number)
		{
			++netState.Acked;
			const bool substitute = Substituted(client, number);
			netState.Seen[number & 0xff] = { number, substitute };
			if (substitute)
			{
				++netState.SubstituteCount;
				netState.TrialSubstituteCount += netState.TrialCmd[number & 0xff];
				netState.SlowSubstituteCount += netState.WorkMs[number & 0xff] > SLOW_CMD_MS;
				if (net_queue::CmdPaceOk(netState.MadeMs[number & 0xff], netState.MadeMs[(number - 8) & 0xff]))
					substituted = true;
				else
					++netState.LocalSubstituteCount;
				if (number == static_cast<int>(HopCommand) || number == static_cast<int>(HopRepressCommand))
					MESSAGE_INFO("[prediction] hop: cmd %d (%s) ran as a server substitute, its presses never happened there%s", number,
						number == static_cast<int>(HopCommand) ? "the hop press" : "the press again", number == static_cast<int>(HopCommand) && HopRepressCommand == HopCommand + 1 ?
						" -> the next cmd pressed again" : number == static_cast<int>(HopCommand) ? " -> NO press again (missed hop)" : "");
			}
		}
		netState.LastChecked = executed;
	}

	int ping = 0;
	static const uint32_t pingOffset = SchemaManager::FindOffsetIn("CCSPlayerController", "m_iPing");
	if (Globals::LocalPlayerController && pingOffset)
		ping = *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController) + pingOffset);

	// ping 0 = listen server, or the scoreboard not filled in yet: keep what holds
	if (now - netState.RateStart >= 1000)
	{
		netState.CmdRate = static_cast<int>(netState.RateCount * 1000ull / (now - netState.RateStart));
		netState.RateCount = 0;
		netState.RateStart = now;
	}
	// no switch (user 12-13): the level follows ping + substitutes alone, ping 0 (listen server) holds nothing
	if (g_ctx.m_unloading)
		QueueRestore("eject");
	else if (ping > 0)
	{
		if (const int level = net_queue::Step(netState.Auto, static_cast<double>(now) / 1000.0, ping, substituted); level > 0)
			QueueApply(level, ping, substituted);
		else
			QueueRestore("auto: low ping, no substitutes for a minute");
	}

	if (now - netState.LastLog < 3000)
		return;
	netState.LastLog = now;
	static CConVar* const asked = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_cq_min_queue") : nullptr;
	MESSAGE_INFO("[prediction] net: ping %d ms, cmd queue %.0f, recv margin %.0f ms (auto %d, server told %d), %d cmds/s | %u of %u acked cmds ran as server substitutes (%u had trials, %u made too slow here: ignored) | %u corrections of %u cmds checked (max %.3f u, %.2f u/s) | jump error to the server %u of %u rows (%u behind), max off %.5f, origin/velocity %u, max off %.6f u %.5f u/s | shoot pos %u calls, %u drawn eye fallbacks, max %.3f u off drawn | our cmd time max %.1f ms, %u cmds over %.0f ms (%u of the substitutes)",
		ping, FindNetVar(netState.Queue) ? GetNumber(netState.Queue.Var) : -1.f, FindNetVar(netState.Margin) ? GetNumber(netState.Margin.Var) : -1.f,
		netState.Auto.Level, asked ? asked->value.i32 : -1, netState.CmdRate, netState.SubstituteCount, netState.Acked,
		netState.TrialSubstituteCount, netState.LocalSubstituteCount, Corrections, Checked, MaxCorrection, MaxVelocityCorrection, JumpErrorSynced, JumpErrorRows, JumpErrorBehind, JumpErrorMaxOff, OriginSynced, OriginMaxOff, VelocityMaxOff, ShootCalls, ShootMisses, MaxShootDiff,
		netState.MaxWorkMs, netState.SlowCount, SLOW_CMD_MS, netState.SlowSubstituteCount);
	netState.Acked = netState.SubstituteCount = netState.TrialSubstituteCount = netState.LocalSubstituteCount = netState.SlowCount = netState.SlowSubstituteCount = 0;
	netState.MaxWorkMs = 0.f;
	Corrections = Checked = ShootCalls = ShootMisses = 0;
	JumpErrorRows = JumpErrorBehind = JumpErrorSynced = OriginSynced = 0;
	JumpErrorMaxOff = OriginMaxOff = VelocityMaxOff = 0.f;
	if (StartsPutBack || StartsElsewhere)
		MESSAGE_INFO("[prediction] run again from a snapshot: %u move starts rounded by it, put back exactly (max off %.6f u, %.5f u/s, rest %.6f); %u starts somewhere else (real mispredictions), %u the same",
			StartsPutBack, StartOriginOff, StartVelocityOff, StartRestOff, StartsElsewhere, StartsSame);
	if (RestFixes || RestFollows)
		MESSAGE_INFO("[prediction] z rest: %u times the server's height was 1/64 off ours, rest set to what its heights allow; %u real splits, rest worked out from the cmd before (by %.6f at most)", RestFixes, RestFollows, RestFixMax);
	RestFixes = RestFollows = 0;
	RestFixMax = 0.f;
	StartsPutBack = StartsElsewhere = StartsSame = 0;
	StartOriginOff = StartVelocityOff = StartRestOff = 0.f;
	if (PutBackAt[0] || PutBackAt[1] || PutBackAt[2] || ElsewhereAt[0] || ElsewhereAt[1] || ElsewhereAt[2] || PiecesWentOn)
		MESSAGE_INFO("[prediction] move starts: put back %u at a snapshot run's first cmd (%u not the net's rounding: x %u y %u z %u velocity %u rest %u) + %u with the last piece's cmd (no new server data: online a red flag) + %u later in a run, max off x %.6f y %.6f z %.6f u, v %.5f %.5f %.5f u/s, rest %.6f | somewhere else %u at a snapshot run's first cmd + %u later | %u pieces went on from the last one, left alone",
			PutBackAt[0], PutBackNotRounding, NotRounding[0], NotRounding[1], NotRounding[2], NotRounding[3], NotRounding[4], PutBackAt[1], PutBackAt[2], PutBackAxis[0],
			PutBackAxis[1], PutBackAxis[2], PutBackAxis[3], PutBackAxis[4], PutBackAxis[5], PutBackAxis[6], ElsewhereAt[0], ElsewhereAt[1] + ElsewhereAt[2], PiecesWentOn);
	PutBackNotRounding = PiecesWentOn = 0;
	std::fill(std::begin(PutBackAt), std::end(PutBackAt), 0u);
	std::fill(std::begin(ElsewhereAt), std::end(ElsewhereAt), 0u);
	std::fill(std::begin(NotRounding), std::end(NotRounding), 0u);
	std::fill(std::begin(PutBackAxis), std::end(PutBackAxis), 0.f);
	if (Links[0][1] || Links[0][2] || Links[0][3] || Links[1][1] || Links[1][2] || Links[1][3])
		MESSAGE_INFO("[prediction] tick starts: real %u were the snapped copy of the last end and got it back, %u already exact, %u chain breaks (max %.6f u), %u no link | trials %u snapped -> end, %u exact, %u breaks (max %.6f u), %u no link",
			Links[0][2], Links[0][1], Links[0][3], LinkBreakOff[0], Links[0][0], Links[1][2], Links[1][1], Links[1][3], LinkBreakOff[1], Links[1][0]);
	std::memset(Links, 0, sizeof(Links));
	LinkBreakOff[0] = LinkBreakOff[1] = 0.f;
	MaxCorrection = MaxVelocityCorrection = MaxShootDiff = 0.f;
}

// the first real misprediction of a run: how far off our start, and what the server state looked like (12-13: online bursts
// every 3-6 s also in plain running, deathmatch tagging / bodies or movement?)
static void LogMisprediction(uint32_t label, const exact_start::Start& got, const exact_start::Start& ours, int where, uintptr_t pawn, const uint8_t* services)
{
	if (RunLogged)
		return;
	RunLogged = true;
	static ULONGLONG last = 0;
	const ULONGLONG now = GetTickCount64();
	if (now - last < 250)
		return;
	last = now;
	static const uint32_t flagsOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_fFlags");
	static const uint32_t healthOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_iHealth");
	static const uint32_t modifierOffset = SchemaManager::FindOffsetIn("C_CSPlayerPawn", "m_flVelocityModifier");
	static const uint32_t duckOffset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_flDuckAmount");
	const uint32_t flags = flagsOffset ? *reinterpret_cast<const uint32_t*>(pawn + flagsOffset) : 0;
	const int health = healthOffset ? *reinterpret_cast<const int*>(pawn + healthOffset) : -1;
	const float modifier = modifierOffset ? *reinterpret_cast<const float*>(pawn + modifierOffset) : NAN;
	const float duck = duckOffset ? *reinterpret_cast<const float*>(services + duckOffset) : NAN;
	// the 16 cmds before it: a late one the server ran as a substitute explains a split
	int substitutes = 0, known = 0;
	for (uint32_t k = 1; k <= 16; ++k)
		if (const int s = Prediction::RanAsSubstitute(label + 1 - k); s >= 0)
			++known, substitutes += s;
	MESSAGE_INFO("[prediction] misprediction: cmd %u starts off ours by %+.6f %+.6f %+.6f u, %+.5f %+.5f %+.5f u/s, rest %+.6f (%s, run from cmd %u, %u cmds before the newest) | %s, duck %.3f, velocity modifier %.3f, health %d | substitutes in the 16 cmds before %d of %d known",
		label + 1, got.Origin[0] - ours.Origin[0], got.Origin[1] - ours.Origin[1], got.Origin[2] - ours.Origin[2], got.Velocity[0] - ours.Velocity[0],
		got.Velocity[1] - ours.Velocity[1], got.Velocity[2] - ours.Velocity[2], got.Rest - ours.Rest,
		where == 0 ? "a snapshot run's first cmd" : "later in the run", RunLabel + 1,
		NewestLabel - label, (flags & 1) ? "on the ground" : "in the air", duck, modifier, health, substitutes, known);
}

namespace MovementInternal { extern bool RiseBugActive; }

static void CpuVote(int vote, uint32_t cmd)
{
	if (!vote)
		return;
	MESSAGE_INFO("[cpu match] cmd %u: the server ended the hold like %s (we answer like %s, lead %d)", cmd, vote > 0 ? CpuMatch::Now() : CpuMatch::Other(),
		CpuMatch::Now(), CpuJudge.Lead + vote);
	if (!CpuJudge.Add(vote))
		return;
	CpuMatch::Switch();
	MESSAGE_INFO("[cpu match] the server's cpu is the other maker's: wall casts answer like %s now", CpuMatch::Now());
}

// end of CreateMove, the cmd as it goes out: while you hang on a wall, where would this tick end on a cpu of the other maker?
void Prediction::CpuTest(CUserCmd* pCmd)
{
	static uint32_t tested = 0;
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	CCSPlayerController* const controller = Globals::LocalPlayerController;
	if (!CpuMatch::Ready() || !pCmd || pCmd->CommandNumber == tested || !pawn || !controller || !pawn->IsEntityAlive())
		return;
	tested = pCmd->CommandNumber;
	CpuVote(CpuJudge.Acked(static_cast<uint32_t>((std::max)(netState.LastChecked, 0)), &Prediction::RanAsSubstitute), tested);

	// a held tick falls 6.25 u/s or a little more (half a tick of gravity), a free one 12.5 more than the last
	const PredictedState now = Capture(pawn);
	uint32_t serverCommand, words[12];
	const bool held = now.Velocity.z <= 0.f && now.Velocity.z >= -10.f;
	// a risebug climbs: never a held tick, its wall casts split the same way
	if (!now.Valid || (now.Flags & 1) || (!held && !MovementInternal::RiseBugActive) || ServerPlayerOf(pawn, serverCommand, words))
		return;
	static std::vector<CUserCmd*> before;
	if (!RunCommandTrial::Ready() || RunCommandTrial::Running() || !RunCommandTrial::CommandStart(controller, pawn, pCmd, {}) ||
		!RunCommandTrial::Unpredicted(controller, pawn, pCmd, before) || !before.empty())
		return;
	float mine[3], other[3];
	bool ok = false;
	const auto run = [&](float* end)
	{
		ok = false;
		RunCommandTrial::Run(controller, pawn, pCmd, before, 1, [&](int) -> bool { ok = RunCommandTrial::NodeOrigin(pawn, end); return true; });
		return ok;
	};
	if (!run(mine))
		return;
	{
		const CpuMatch::Swapped swapped;
		if (!run(other))
			return;
	}
	CpuJudge.Trials(tested, mine, other);
}

void __fastcall Prediction::hkWalkOrAir(void* pServices, uint8_t* pMove, bool checked)
{
	constexpr uint32_t MOVE_VELOCITY = 0x38, MOVE_ORIGIN = 0xc8; // air_probe.cpp
	static const uint32_t servicesOffset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices");
	static const uint32_t processedOffset = SchemaManager::FindOffsetIn("CPlayer_MovementServices", "m_nLastCommandNumberProcessed");
	static const uint32_t restOffset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
	const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
	uint8_t* const services = static_cast<uint8_t*>(pServices);
	const bool own = !g_ctx.m_unloading && pawn && pServices && pMove && servicesOffset && processedOffset && restOffset &&
		*reinterpret_cast<void**>(pawn + servicesOffset) == pServices;
	const bool trial = own && RunCommandTrial::Running();
	const bool tracked = own && !trial;
	const uint32_t label = own ? *reinterpret_cast<const uint32_t*>(services + processedOffset) : 0;
	const auto count = [](int side, exact_start::Link link, const float end[3], const float origin[3])
		{
			++Links[side][static_cast<int>(link)];
			if (link == exact_start::Link::Broken && exact_start::Off(end, origin) < 1.f)
				LinkBreakOff[side] = (std::max)(LinkBreakOff[side], exact_start::Off(end, origin));
		};
	if (trial)
	{
		// a tick's first piece: the trial's first tick runs from the live pawn = the newest real end (label = processed, the
		// same cmd or the next); later ticks go on from the trial's own last piece. Never the Book: trials are not the game's.
		const uint64_t serial = RunCommandTrial::Trials();
		const int index = RunCommandTrial::CommandIndex();
		if (serial != TrialSerial)
		{
			TrialSerial = serial;
			TrialChain.Have = false;
			TrialTick = index - 1;
		}
		if (index != TrialTick)
		{
			TrialTick = index;
			float origin[3];
			std::memcpy(origin, pMove + MOVE_ORIGIN, 12);
			const bool live = RunCommandTrial::LiveTick();
			const float* const end = live ? RealChain.End : TrialChain.End;
			const exact_start::Link link = !live ? TrialChain.Start(static_cast<uint32_t>(index), origin) :
				RealChain.Have && label - RealChain.Label <= 1 ? exact_start::Continue(RealChain.End, origin) : exact_start::Link::None;
			count(1, link, end, origin);
			if (link == exact_start::Link::PutBack || link == exact_start::Link::Broken)
				std::memcpy(pMove + MOVE_ORIGIN, origin, 12);
		}
	}
	exact_start::Start game;
	if (tracked)
	{
		exact_start::Start start;
		std::memcpy(start.Origin, pMove + MOVE_ORIGIN, 12);
		std::memcpy(start.Velocity, pMove + MOVE_VELOCITY, 12);
		std::memcpy(&start.Rest, services + restOffset, 4);
		game = start;
		const exact_start::Link link = RealChain.Start(label, start.Origin);
		if (label != PieceLabel)
			count(0, link, RealChain.End, game.Origin);
		if (link == exact_start::Link::PutBack || link == exact_start::Link::Broken)
			std::memcpy(pMove + MOVE_ORIGIN, start.Origin, 12);
		static const uint32_t flagsOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_fFlags");
		const bool air = flagsOffset && !(*reinterpret_cast<const uint32_t*>(pawn + flagsOffset) & 1);
		// a run from a snapshot whose z is 1/64 off ours: the rest the server never sends is another one
		// (false but another start: a real split whose rest / place follows from the cmd before)
		if (const exact_start::Start sent = start; label < PieceLabel && air)
		{
			const bool flip = ServerRests.Correct(label, start);
			if (flip)
				ExactStarts.Forget(label);
			if (flip || std::memcmp(&start, &sent, sizeof(start)))
			{
				std::memcpy(pMove + MOVE_ORIGIN, start.Origin, 12);
				std::memcpy(pMove + MOVE_VELOCITY, start.Velocity, 12);
				std::memcpy(services + restOffset, &start.Rest, 4);
				++(flip ? RestFixes : RestFollows);
				RestFixMax = (std::max)(RestFixMax, std::fabs(start.Rest - sent.Rest));
			}
		}
		const exact_start::Start found = start;
		exact_start::Start ours = start;
		const exact_start::Seen seen = ExactStarts.Piece(label, start, &ours);
		RunPieces = seen == exact_start::Seen::WentOn ? RunPieces + 1 : 1;
		if (seen == exact_start::Seen::WentOn)
			++PiecesWentOn;
		else
		{
			// the label went back: a run from a snapshot; stayed: the last piece's cmd again (no new server data)
			const int where = label < PieceLabel ? 0 : label == PieceLabel ? 1 : 2;
			if (where == 0)
			{
				RunLabel = label;
				RunLogged = false;
			}
			// a reconnect starts the cmd numbers over
			if (label > NewestLabel || NewestLabel - label > 4096)
				NewestLabel = label;
			switch (seen)
			{
			case exact_start::Seen::PutBack:
				std::memcpy(pMove + MOVE_ORIGIN, start.Origin, 12);
				std::memcpy(pMove + MOVE_VELOCITY, start.Velocity, 12);
				std::memcpy(services + restOffset, &start.Rest, 4);
				++StartsPutBack;
				StartOriginOff = (std::max)(StartOriginOff, exact_start::Off(found.Origin, start.Origin));
				StartVelocityOff = (std::max)(StartVelocityOff, exact_start::Off(found.Velocity, start.Velocity));
				StartRestOff = (std::max)(StartRestOff, std::fabs(found.Rest - start.Rest));
				++PutBackAt[where];
				if (const int mask = where == 0 ? exact_start::NetRounding(start, found) : 0)
				{
					++PutBackNotRounding;
					for (int k = 0; k < 5; ++k)
						NotRounding[k] += (mask >> k) & 1;
				}
				for (int k = 0; k < 3; ++k)
				{
					PutBackAxis[k] = (std::max)(PutBackAxis[k], std::fabs(found.Origin[k] - start.Origin[k]));
					PutBackAxis[3 + k] = (std::max)(PutBackAxis[3 + k], std::fabs(found.Velocity[k] - start.Velocity[k]));
				}
				PutBackAxis[6] = (std::max)(PutBackAxis[6], std::fabs(found.Rest - start.Rest));
				break;
			case exact_start::Seen::Elsewhere:
				++StartsElsewhere;
				++ElsewhereAt[where];
				LogMisprediction(label, found, ours, where, pawn, services);
				break;
			case exact_start::Seen::Same: ++StartsSame; break;
			default: break;
			}
		}
		if (label != PieceLabel)
		{
			exact_start::Start ran;
			std::memcpy(ran.Origin, pMove + MOVE_ORIGIN, 12);
			std::memcpy(ran.Velocity, pMove + MOVE_VELOCITY, 12);
			std::memcpy(&ran.Rest, services + restOffset, 4);
			ServerRests.Ran(label, ran, air);
		}
		if (label < PieceLabel)
		{
			void* const client = NetClient();
			const int cmd = static_cast<int>(label);
			CpuVote(CpuJudge.Snapshot(label, game.Origin, client && cmd <= LastExecuted(client) && !Substituted(client, cmd)), label);
		}
		if (Proof.Armed)
		{
			const int32_t ahead = static_cast<int32_t>(label - Proof.Label);
			if (ahead == 0)
			{
				static const char* const LINKS[] = { "no link", "already exact", "snapped copy -> end", "chain break" };
				static const char* const SEEN[] = { "book first", "book same", "book put back", "book elsewhere", "book went on" };
				float used[3];
				std::memcpy(used, pMove + MOVE_ORIGIN, 12);
				const float snapped[3] = { exact_start::Snap(Proof.Server[0]), exact_start::Snap(Proof.Server[1]), exact_start::Snap(Proof.Server[2]) };
				uint32_t s[3], f[3], u[3];
				std::memcpy(s, Proof.Server, 12);
				std::memcpy(f, game.Origin, 12);
				std::memcpy(u, used, 12);
				MESSAGE_INFO("[prediction] listen proof: server end of cmd %u %08x %08x %08x (%.6f %.6f %.6f) | client start of cmd %u found %08x %08x %08x, used %08x %08x %08x (%s, %s, %s) | found == Snap(server) %s, found == server %s, used == server %s",
					label, s[0], s[1], s[2], Proof.Server[0], Proof.Server[1], Proof.Server[2], label + 1, f[0], f[1], f[2], u[0], u[1], u[2],
					label < PieceLabel ? "a run from a snapshot" : label == PieceLabel ? "the cmd again" : "next cmd", LINKS[static_cast<int>(link)],
					SEEN[static_cast<int>(seen)], !std::memcmp(snapped, game.Origin, 12) ? "yes" : "NO", !std::memcmp(Proof.Server, game.Origin, 12) ? "yes" : "no",
					!std::memcmp(Proof.Server, used, 12) ? "yes" : "NO");
				Proof.Armed = false;
				Proof.Last = GetTickCount64();
			}
			else if (ahead > 0 || ahead < -4096)
				Proof.Armed = false;
		}
		PieceLabel = label;
	}
	oWalkOrAir(pServices, pMove, checked);
	if (tracked)
	{
		exact_start::Start end;
		std::memcpy(end.Origin, pMove + MOVE_ORIGIN, 12);
		std::memcpy(end.Velocity, pMove + MOVE_VELOCITY, 12);
		std::memcpy(&end.Rest, services + restOffset, 4);
		ExactStarts.Ended(label, end);
		RealChain.Ended(label, end.Origin, RunPieces);
		CpuJudge.Real(label + 1, RealChain.End); // a later pass's shorter run never replaces the full one
	}
	else if (trial)
		TrialChain.Ended(static_cast<uint32_t>(TrialTick), reinterpret_cast<const float*>(pMove + MOVE_ORIGIN));
}

bool Prediction::ExactEnd(float origin[3])
{
	float before[3];
	std::memcpy(before, origin, 12);
	if (RealChain.Have)
		exact_start::Continue(RealChain.End, origin);
	return std::memcmp(before, origin, 12) != 0;
}

// the rows are by the last cmd done, one before the one that starts there
bool Prediction::RestDoubt(uint32_t cmd, float& low, float& high)
{
	ServerRests.Doubt(cmd - 1, low, high);
	return high > low;
}

int Prediction::RanAsSubstitute(uint32_t cmd)
{
	const auto& seen = netState.Seen[cmd & 0xff];
	return seen.Command == static_cast<int>(cmd) ? (seen.Substitute ? 1 : 0) : -1;
}

void Prediction::NetRestore()
{
	QueueRestore(g_ctx.m_unloading ? "eject" : "level shutdown");
	// the auto level stays, and gets its quiet window again: a reconnect from 0 went 1 -> 2 and 134 of 381 cmds ran as
	// substitutes on the way (19:04:48 log)
	netState.Auto.LastTrouble = static_cast<double>(GetTickCount64()) / 1000.0;
	netState.LastChecked = 0;
	PostNodeValid = false;
	// the next server's cmd numbers start over
	NewestLabel = PieceLabel = RunLabel = 0;
	RunLogged = false;
	RealChain.Have = TrialChain.Have = Proof.Armed = false;
	ServerRests = {};
	// the maker stays: most likely the next server's too
	CpuJudge.Reset();
}

// ---- diag 12-10: our trial of a ps ride cmd vs the real tick (hull props: trials fall, the real game holds) ----

namespace TickDiag
{
	// the game's move data (air_probe.cpp)
	constexpr uint32_t MOVE_SIZE = 0x138, MOVE_VELOCITY = 0x38, MOVE_TOUCHED = 0x98, MOVE_TOUCHED_END = 0xb0, MOVE_ORIGIN = 0xc8;
	constexpr int MAX_CALLS = 40, MAX_RUNS = 12, MAX_DETAILS = 4;
	constexpr uint32_t STATE_SIZE = 0x3000, PAWN_SIZE = 192;
	constexpr uint8_t REAL = 0, TRIAL = 1, GAME = 3; // the run command trial again (2) is not recorded

	struct AirCall
	{
		uint8_t Kind = 0, Run = 0xff;
		bool HasOut = false;
		int Tick = 0;
		float CurTime = 0.f, FrameTime = 0.f;
		uint32_t Processed = 0;
		uint8_t In[MOVE_SIZE] = {}, Out[MOVE_SIZE] = {};
	};

	struct RunState
	{
		uint8_t Kind = 0;
		uint32_t ServicesSize = 0;
		uint8_t Services[STATE_SIZE];
		uint8_t Pawn[PAWN_SIZE];
	};

	struct Watch
	{
		uint32_t Command = 0;
		uintptr_t Services = 0;
		int Ride = 0, Passes = 0;
		bool Trialed = false, Recording = false, Reported = false, StartOk = false;
		char FirstSig[600] = {}, LastSig[600] = {};
		float Start[3] = {};
		Vector3D StartVelocity;
		bool EndOk[4] = {};
		float End[4][3] = {};
		Vector3D EndVelocity[4];
		uint32_t Falling = 0; // real CheckFalling calls when the recording began
		int Calls = 0, Dropped = 0, Runs = 0;
		AirCall Call[MAX_CALLS];
		RunState Run[MAX_RUNS];
	};

	Watch Watches[2];             // cmd & 1: the next cmd's search names it before this one is reported
	Watch* Recorder = nullptr;    // takes the real air moves (after the cmd's first pass, until the next cmd's first Run)
	Watch* TrialWatch = nullptr;  // takes the diag trial's air moves
	Watch* PendingOwner = nullptr;
	uint8_t TrialKind = 0;
	int PendingCall = -1;
	uint32_t RideLast = 0;
	int RideIndex = 0, Details = 0;

	struct PawnField
	{
		const char* Name;
		uint32_t Offset, Size;
		bool Node;
	};

	const std::vector<PawnField>& PawnFields()
	{
		static std::vector<PawnField> fields;
		static bool built = false;
		if (built)
			return fields;
		built = true;
		struct Entry { const char* Class; const char* Name; uint32_t Size; bool Node; bool Collision; };
		static const Entry list[] = {
			{ "C_BaseEntity", "m_fFlags", 4, false, false }, { "C_BaseEntity", "m_hGroundEntity", 4, false, false },
			{ "C_BaseEntity", "m_MoveType", 1, false, false }, { "C_BaseEntity", "m_nActualMoveType", 1, false, false },
			{ "C_BaseEntity", "m_flGravityScale", 4, false, false }, { "C_BaseEntity", "m_flWaterLevel", 4, false, false },
			{ "C_BaseEntity", "m_flFriction", 4, false, false }, { "C_BaseEntity", "m_vecBaseVelocity", 12, false, false },
			{ "C_BaseEntity", "m_vecAbsVelocity", 12, false, false },
			{ "CGameSceneNode", "m_vecOrigin", 12, true, false }, { "CGameSceneNode", "m_vecAbsOrigin", 12, true, false },
			{ "CCollisionProperty", "m_vecMins", 12, false, true }, { "CCollisionProperty", "m_vecMaxs", 12, false, true },
			{ "CCollisionProperty", "m_usSolidFlags", 2, false, true }, { "CCollisionProperty", "m_nSolidType", 1, false, true },
			{ "CCollisionProperty", "m_CollisionGroup", 1, false, true },
		};
		const uint32_t collision = SchemaManager::FindOffsetIn("C_BaseModelEntity", "m_Collision");
		uint32_t used = 0;
		for (const Entry& e : list)
		{
			const uint32_t offset = SchemaManager::FindOffsetIn(e.Class, e.Name);
			if (!offset || (e.Collision && !collision) || used + e.Size > PAWN_SIZE)
				continue;
			fields.push_back({ e.Name, e.Collision ? collision + offset : offset, e.Size, e.Node });
			used += e.Size;
		}
		return fields;
	}

	void FillPawn(uint8_t* out)
	{
		static const uint32_t nodeOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_pGameSceneNode");
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t node = pawn && nodeOffset ? *reinterpret_cast<uintptr_t*>(pawn + nodeOffset) : 0;
		uint32_t at = 0;
		for (const PawnField& f : PawnFields())
		{
			const uintptr_t base = f.Node ? node : pawn;
			if (base)
				std::memcpy(out + at, reinterpret_cast<const void*>(base + f.Offset), f.Size);
			else
				std::memset(out + at, 0, f.Size);
			at += f.Size;
		}
	}

	uintptr_t LocalServices()
	{
		static const uint32_t offset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices");
		return Globals::LocalPlayerPawn && offset ? *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn) + offset) : 0;
	}

	uint32_t ServicesSize()
	{
		static const uint32_t size = (std::min)(SchemaManager::GetClassSize("CCSPlayer_MovementServices"), STATE_SIZE);
		return size;
	}

	// every bit the move reads: view, moves, buttons, steps (hex floats; head_surf.cpp ExactSignature)
	void Signature(CUserCmd* pCmd, char* out, size_t size)
	{
		out[0] = 0;
		CBaseUserCmdPB* pBase = pCmd->CSGOUserCmd.BaseUserCmd;
		if (!pBase)
			return;
		int used = snprintf(out, size, "view %a %a f %a l %a b %llx/%llx/%llx |", pBase->ViewAngles ? pBase->ViewAngles->Angle.x : NAN, pBase->ViewAngles ? pBase->ViewAngles->Angle.y : NAN,
			pBase->ForwardMove, pBase->SideMove, static_cast<unsigned long long>(pCmd->ButtonState.Value), static_cast<unsigned long long>(pCmd->ButtonState.ValueChanged),
			static_cast<unsigned long long>(pCmd->ButtonState.ValueScroll));
		auto& moves = pBase->SubtickMoves;
		for (int i = 0; moves.pRep && i < moves.nCurrentSize && used > 0 && used + 100 < static_cast<int>(size); ++i)
			if (const CSubtickMoveStep* pStep = moves.pRep->tElements[i])
				used += snprintf(out + used, size - used, " %a:%llx%s/%a/%a/%a/%a", pStep->When, static_cast<unsigned long long>(pStep->Buttons), pStep->Pressed ? "p" : "",
					pStep->AnalogForwardDelta, pStep->AnalogLeftDelta, pStep->AnalogPitchDelta, pStep->AnalogYawDelta);
	}

	struct Text
	{
		char Buf[960];
		int Used = 0;
		Text() { Buf[0] = 0; }
		bool Full() const { return Used > 860; }
		void Add(const char* format, ...)
		{
			if (Used >= static_cast<int>(sizeof(Buf)) - 1)
				return;
			va_list args;
			va_start(args, format);
			const int n = vsnprintf(Buf + Used, sizeof(Buf) - Used, format, args);
			va_end(args);
			if (n > 0)
				Used = (std::min)(Used + n, static_cast<int>(sizeof(Buf)) - 1);
		}
	};

	float F(const uint8_t* p, uint32_t at)
	{
		float f;
		std::memcpy(&f, p + at, 4);
		return f;
	}

	// the calls of one recorded run, in order
	int CallsOf(const Watch& w, int run, int* out, int max)
	{
		int n = 0;
		for (int i = 0; i < w.Calls && n < max; ++i)
			if (w.Call[i].Run == run)
				out[n++] = i;
		return n;
	}

	bool LooksPointer(uint64_t v)
	{
		return v > 0x10000ull && v < 0x7fffffffffffull;
	}

	// services bytes of two runs' first air move, by schema field
	void DiffServices(uint32_t command, const char* what, const RunState& a, const RunState& b)
	{
		static const std::vector<const char*> chain = { "CCSPlayer_MovementServices", "CPlayer_MovementServices_Humanoid", "CPlayer_MovementServices", "CPlayerPawnComponent" };
		const uint32_t size = (std::min)(a.ServicesSize, b.ServicesSize) & ~3u;
		Text t;
		int count = 0, pointers = 0, lines = 0;
		for (uint32_t at = 0x48; at < size; at += 4)
		{
			if (!std::memcmp(a.Services + at, b.Services + at, 4))
				continue;
			const uint32_t q = at & ~7u;
			uint64_t qa, qb;
			std::memcpy(&qa, a.Services + q, 8);
			std::memcpy(&qb, b.Services + q, 8);
			if (q + 8 <= size && LooksPointer(qa) && LooksPointer(qb))
			{
				++pointers;
				at = q + 4;
				continue;
			}
			uint32_t end = at + 4;
			while (end < size && std::memcmp(a.Services + end, b.Services + end, 4))
				end += 4;
			++count;
			if (t.Full() && lines < 3)
			{
				MESSAGE_INFO("[ps] trial vs real cmd %u, %s services:%s", command, what, t.Buf);
				++lines;
				t = Text();
			}
			if (lines < 3)
			{
				uint32_t fieldAt = 0;
				const std::string name = SchemaManager::NearestField(chain, at, &fieldAt);
				t.Add(" %s+0x%X (+0x%X, %u B) %.6g/%.6g;", name.c_str(), at - fieldAt, at, end - at, F(a.Services, at), F(b.Services, at));
			}
			at = end - 4;
		}
		if (lines < 3)
			MESSAGE_INFO("[ps] trial vs real cmd %u, %s services: %d ranges differ, %d pointer words skipped (first/second):%s", command, what, count, pointers, count ? t.Buf : " none");

		Text p;
		uint32_t at = 0;
		int fields = 0;
		for (const PawnField& f : PawnFields())
		{
			if (std::memcmp(a.Pawn + at, b.Pawn + at, f.Size))
			{
				++fields;
				p.Add(" %s", f.Name);
				for (uint32_t k = 0; k < f.Size && !p.Full(); k += 4)
				{
					if (f.Size >= 4)
						p.Add(" %.6g/%.6g", F(a.Pawn, at + k), F(b.Pawn, at + k));
					else
						p.Add(" %u/%u", a.Pawn[at], b.Pawn[at]);
				}
				p.Add(";");
			}
			at += f.Size;
		}
		MESSAGE_INFO("[ps] trial vs real cmd %u, %s pawn: %d fields differ:%s", command, what, fields, fields ? p.Buf : " none");
	}
}

void Prediction::WatchTick(uint32_t cmd, int ride)
{
	using namespace TickDiag;
	Watch& w = Watches[cmd & 1];
	if (w.Command == cmd)
		return;
	if (Recorder == &w)
		Recorder = nullptr;
	if (cmd > RideLast + 4 || (ride > 0 && ride < RideIndex))
		Details = 0;
	RideLast = cmd;
	if (ride > 0)
		RideIndex = ride;
	w.Command = cmd;
	w.Ride = ride;
	w.Passes = 0;
	w.Trialed = w.Recording = w.Reported = w.StartOk = false;
	w.FirstSig[0] = w.LastSig[0] = 0;
	w.EndOk[0] = w.EndOk[1] = w.EndOk[2] = w.EndOk[3] = false;
	w.Calls = w.Dropped = w.Runs = 0;
}

void Prediction::TickCompareAirMove(void* pServices, const uint8_t* pMove, bool after)
{
	using namespace TickDiag;
	if (after)
	{
		if (PendingCall >= 0 && PendingOwner)
		{
			AirCall& c = PendingOwner->Call[PendingCall];
			std::memcpy(c.Out, pMove, MOVE_SIZE);
			c.HasOut = true;
		}
		PendingCall = -1;
		return;
	}
	PendingCall = -1;
	Watch* w = nullptr;
	uint8_t kind = REAL;
	if (RunCommandTrial::Running())
	{
		if (!TrialKind || !TrialWatch || RunCommandTrial::CommandIndex() != 1)
			return;
		w = TrialWatch;
		kind = TrialKind;
	}
	else
	{
		if (!Recorder || !Recorder->Recording)
			return;
		w = Recorder;
	}
	const uintptr_t services = reinterpret_cast<uintptr_t>(pServices);
	if (!services || services != w->Services)
		return;
	if (w->Calls >= MAX_CALLS)
	{
		++w->Dropped;
		return;
	}

	static const uint32_t processedOffset = SchemaManager::FindOffsetIn("CPlayer_MovementServices", "m_nLastCommandNumberProcessed");
	const uint8_t* g = GlobalVars::Base();
	AirCall& c = w->Call[w->Calls];
	c.Kind = kind;
	c.HasOut = false;
	c.Tick = g ? *reinterpret_cast<const int*>(g + 0x44) : 0;
	c.CurTime = g ? *reinterpret_cast<const float*>(g + 0x30) : 0.f;
	c.FrameTime = g ? *reinterpret_cast<const float*>(g + 0x34) : 0.f;
	c.Processed = processedOffset ? *reinterpret_cast<const uint32_t*>(services + processedOffset) : 0;
	std::memcpy(c.In, pMove, MOVE_SIZE);

	// a new run: another kind / tick, an earlier time, or not where the last piece ended
	const AirCall* prev = w->Calls ? &w->Call[w->Calls - 1] : nullptr;
	const bool fresh = !prev || prev->Kind != kind || prev->Tick != c.Tick || !prev->HasOut || c.CurTime < prev->CurTime ||
		std::memcmp(prev->Out + MOVE_ORIGIN, pMove + MOVE_ORIGIN, 12) != 0;
	if (!fresh)
		c.Run = prev->Run;
	else if (w->Runs < MAX_RUNS)
	{
		RunState& r = w->Run[w->Runs];
		r.Kind = kind;
		r.ServicesSize = ServicesSize();
		std::memcpy(r.Services, pServices, r.ServicesSize);
		FillPawn(r.Pawn);
		c.Run = static_cast<uint8_t>(w->Runs++);
	}
	else
		c.Run = 0xfe;
	PendingOwner = w;
	PendingCall = w->Calls++;
}

void Prediction::TickCompareSent(CUserCmd* pCmd)
{
	using namespace TickDiag;
	if (!pCmd)
		return;
	Watch& w = Watches[pCmd->CommandNumber & 1];
	if (w.Command != pCmd->CommandNumber || w.Reported)
		return;
	++w.Passes;
	Signature(pCmd, w.LastSig, sizeof(w.LastSig));
	if (w.Trialed)
		return;
	w.Trialed = true;
	std::memcpy(w.FirstSig, w.LastSig, sizeof(w.FirstSig));
	w.Services = LocalServices();
	if (!w.Services)
		return;

	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	CCSPlayerController* const controller = Globals::LocalPlayerController;
	static std::vector<CUserCmd*> before;
	if (pawn && controller && pawn->IsEntityAlive() && RunCommandTrial::Ready() && !RunCommandTrial::Running() &&
		RunCommandTrial::CommandStart(controller, pawn, pCmd, [&]()
			{
				w.StartOk = RunCommandTrial::NodeOrigin(pawn, w.Start);
				w.StartVelocity = Capture(pawn).Velocity;
			}) &&
		RunCommandTrial::Unpredicted(controller, pawn, pCmd, before))
	{
		// the run command path (every trial of ours), the same once more (state left behind?), the game's PlayerRunCommand, the run
		// command path with the game's CheckFalling (CheckFallingHook skips it in trials)
		static constexpr uint8_t KINDS[4] = { TRIAL, 0, GAME, 0 };
		TrialWatch = &w;
		for (int v = 0; v < 4; ++v)
		{
			TrialKind = KINDS[v];
			TrialFalling = v == 3;
			RunCommandTrial::Run(controller, pawn, pCmd, before, 1, [&](int) -> bool
				{
					w.EndOk[v] = RunCommandTrial::NodeOrigin(pawn, w.End[v]);
					w.EndVelocity[v] = Capture(pawn).Velocity;
					return true;
				}, v == 2);
		}
		TrialKind = 0;
		TrialFalling = false;
		TrialWatch = nullptr;
	}
	w.Falling = FallingCalls[0];
	w.Recording = true;
	Recorder = &w;
}

// first Run of the cmd after a watched one: node / velocity = where the real tick of the watched cmd ended
static void TickCompareReport(uint32_t command, const float node[3], const Vector3D& velocity)
{
	using namespace TickDiag;
	// a watched cmd whose next cmd never came here (death, level change): stop recording
	if (Recorder && Recorder->Command + 1 < command)
	{
		Recorder->Recording = false;
		Recorder = nullptr;
	}
	Watch& w = Watches[(command - 1) & 1];
	if (w.Command + 1 != command || w.Reported || !w.Trialed)
		return;
	w.Reported = true;
	w.Recording = false;
	if (Recorder == &w)
		Recorder = nullptr;

	const auto offOf = [&](const float end[3], const Vector3D& v, char* out, size_t size)
		{
			snprintf(out, size, "%.4f %.4f %.4f vz %.2f (real - it: %+.5f %+.5f %+.5f, v %+.3f %+.3f %+.3f)", end[0], end[1], end[2], v.z, node[0] - end[0], node[1] - end[1], node[2] - end[2],
				velocity.x - v.x, velocity.y - v.y, velocity.z - v.z);
		};
	char ends[5][160];
	for (int v = 0; v < 4; ++v)
	{
		if (w.EndOk[v])
			offOf(w.End[v], w.EndVelocity[v], ends[v], sizeof(ends[v]));
		else
			snprintf(ends[v], sizeof(ends[v]), "none");
	}
	Vector3D pass1;
	if (Prediction::TrialEndOf(w.Command, pass1))
		snprintf(ends[4], sizeof(ends[4]), "%+.5f %+.5f %+.5f", node[0] - pass1.x, node[1] - pass1.y, node[2] - pass1.z);
	else
		snprintf(ends[4], sizeof(ends[4]), "none");

	float off = 0.f;
	for (int k = 0; k < 3; ++k)
		off = (std::max)(off, std::fabs(node[k] - w.End[0][k]));
	const bool mismatch = !w.EndOk[0] || off > 1e-4f || std::fabs(velocity.x - w.EndVelocity[0].x) > 0.01f || std::fabs(velocity.y - w.EndVelocity[0].y) > 0.01f ||
		std::fabs(velocity.z - w.EndVelocity[0].z) > 0.01f;

	// the real run whose last piece ends nearest the real start of the next cmd
	int match = -1, realRuns = 0, realCalls = 0;
	float matchOff = 1e9f;
	for (int r = 0; r < w.Runs; ++r)
	{
		if (w.Run[r].Kind != REAL)
			continue;
		++realRuns;
		int calls[MAX_CALLS];
		const int n = CallsOf(w, r, calls, MAX_CALLS);
		realCalls += n;
		if (!n || !w.Call[calls[n - 1]].HasOut)
			continue;
		const uint8_t* out = w.Call[calls[n - 1]].Out;
		float d = 0.f;
		for (int k = 0; k < 3; ++k)
			d = (std::max)(d, std::fabs(node[k] - F(out, MOVE_ORIGIN + k * 4)));
		if (d <= matchOff)
		{
			matchOff = d;
			match = r;
		}
	}
	const bool changed = std::strcmp(w.FirstSig, w.LastSig) != 0;
	MESSAGE_INFO("[ps] trial vs real cmd %u (ride %d, %d passes)%s: start %.4f %.4f %.4f vz %.2f -> real %.4f %.4f %.4f vz %.2f | trial %s | again %s",
		w.Command, w.Ride, w.Passes, mismatch ? " DIFFER" : "", w.Start[0], w.Start[1], w.Start[2], w.StartVelocity.z, node[0], node[1], node[2], velocity.z, ends[0], ends[1]);
	MESSAGE_INFO("[ps] trial vs real cmd %u: game path %s | with CheckFalling %s", w.Command, ends[2], ends[3]);
	MESSAGE_INFO("[ps] trial vs real cmd %u: pass-1 trial (Prediction::Run) real - it %s | cmd %s after pass 1 | real air moves %d in %d runs (%d dropped), nearest real run end off %.5f (run %d) | real CheckFalling calls %u",
		w.Command, ends[4], changed ? "CHANGED" : "unchanged", realCalls, realRuns, w.Dropped, match >= 0 ? matchOff : -1.f, match, Prediction::FallingCalls[0] - w.Falling);

	if (!mismatch || Details >= MAX_DETAILS)
		return;
	++Details;

	if (changed)
	{
		MESSAGE_INFO("[ps] trial vs real cmd %u, cmd at pass 1: %s", w.Command, w.FirstSig);
		MESSAGE_INFO("[ps] trial vs real cmd %u, cmd as sent:  %s", w.Command, w.LastSig);
	}

	// every recorded run: kind, tick, last cmd processed, pieces (frame time, cur time), in -> out
	static constexpr const char* KIND_NAMES[4] = { "real", "trial", "?", "game" };
	for (int r = 0; r < w.Runs; ++r)
	{
		int calls[MAX_CALLS];
		const int n = CallsOf(w, r, calls, MAX_CALLS);
		if (!n)
			continue;
		const AirCall& first = w.Call[calls[0]];
		Text t;
		t.Add(" run %d %s%s tick %d processed %u, %d pieces:", r, KIND_NAMES[first.Kind & 3], r == match ? " (nearest)" : "", first.Tick, first.Processed, n);
		for (int i = 0; i < n && !t.Full(); ++i)
		{
			const AirCall& c = w.Call[calls[i]];
			t.Add(" [ft %.6f ct %.6f in %.4f %.4f %.4f v %.3f %.3f %.3f yaw %.3f f %.1f s %.1f", c.FrameTime, c.CurTime, F(c.In, MOVE_ORIGIN), F(c.In, MOVE_ORIGIN + 4), F(c.In, MOVE_ORIGIN + 8),
				F(c.In, MOVE_VELOCITY), F(c.In, MOVE_VELOCITY + 4), F(c.In, MOVE_VELOCITY + 8), F(c.In, 0x18), F(c.In, 0x2c), F(c.In, 0x30));
			if (c.HasOut)
				t.Add(" -> %.4f %.4f %.4f v %.3f %.3f %.3f]", F(c.Out, MOVE_ORIGIN), F(c.Out, MOVE_ORIGIN + 4), F(c.Out, MOVE_ORIGIN + 8), F(c.Out, MOVE_VELOCITY),
					F(c.Out, MOVE_VELOCITY + 4), F(c.Out, MOVE_VELOCITY + 8));
			else
				t.Add(" -> ?]");
		}
		MESSAGE_INFO("[ps] trial vs real cmd %u:%s", w.Command, t.Buf);
	}

	// the trial's pieces against the nearest real run's: every move data word that differs going in
	int trialRun = -1, gameRun = -1;
	for (int r = 0; r < w.Runs; ++r)
	{
		if (w.Run[r].Kind == TRIAL && trialRun < 0)
			trialRun = r;
		if (w.Run[r].Kind == GAME && gameRun < 0)
			gameRun = r;
	}
	if (trialRun < 0 || match < 0)
	{
		MESSAGE_INFO("[ps] trial vs real cmd %u: no %s air moves to compare", w.Command, trialRun < 0 ? "trial" : "real");
		return;
	}
	int a[MAX_CALLS], b[MAX_CALLS];
	const int na = CallsOf(w, trialRun, a, MAX_CALLS), nb = CallsOf(w, match, b, MAX_CALLS);
	for (int i = 0; i < (std::max)(na, nb) && i < 8; ++i)
	{
		if (i >= na || i >= nb)
		{
			MESSAGE_INFO("[ps] trial vs real cmd %u piece %d: only the %s has it", w.Command, i, i >= na ? "real" : "trial");
			continue;
		}
		const AirCall& t = w.Call[a[i]];
		const AirCall& r = w.Call[b[i]];
		Text in;
		int words = 0;
		for (uint32_t at = 0; at < MOVE_SIZE; at += 4)
		{
			if ((at >= MOVE_TOUCHED && at < MOVE_TOUCHED_END) || !std::memcmp(t.In + at, r.In + at, 4))
				continue;
			++words;
			if (!in.Full())
			{
				uint32_t ta, ra;
				std::memcpy(&ta, t.In + at, 4);
				std::memcpy(&ra, r.In + at, 4);
				in.Add(" +0x%X %.7g/%.7g (%08x/%08x);", at, F(t.In, at), F(r.In, at), ta, ra);
			}
		}
		Text out;
		if (t.HasOut && r.HasOut)
			for (uint32_t at : { MOVE_ORIGIN, MOVE_ORIGIN + 4, MOVE_ORIGIN + 8, MOVE_VELOCITY, MOVE_VELOCITY + 4, MOVE_VELOCITY + 8 })
				out.Add(" %.7g/%.7g", F(t.Out, at), F(r.Out, at));
		MESSAGE_INFO("[ps] trial vs real cmd %u piece %d (trial/real): ft %.6f/%.6f ct %.6f/%.6f tick %d/%d | %d move words differ going in:%s | out xyz v:%s",
			w.Command, i, t.FrameTime, r.FrameTime, t.CurTime, r.CurTime, t.Tick, r.Tick, words, words ? in.Buf : " none", out.Used ? out.Buf : " ?");
	}

	DiffServices(w.Command, "trial/real at the first air move", w.Run[trialRun], w.Run[match]);
	if (gameRun >= 0)
		DiffServices(w.Command, "game path/real at the first air move", w.Run[gameRun], w.Run[match]);
}

// ---- engine prediction (the v1's mm::Prediction): the client's own ClientSidePredict, before the game's CreateMove ----

namespace
{
	uint64_t EngineLastTick = ~0ull;
	int EngineRan = 0, EngineSkipped = 0;
	ULONGLONG EngineReportedAt = 0;

	// SEH lives in a function without objects to unwind (the caller logs)
	template <typename Fn>
	bool SehEnginePredict(Fn fn, void* client, PredictionStage stage)
	{
		__try
		{
			fn(client, stage);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}
}

bool Prediction::RunClientPrediction(PredictionStage stage)
{
	// engine2 CNetworkGameClient::ClientSidePredict (1.42.0.1): the function the per-frame NetworkGameClientWrapper
	// (hooks/engine2) calls with CLIENT_COMMAND_TICK. It predicts the commands the client still owes since the last
	// server snapshot, through the game's own movement, and leaves the pawn where the newest one ended.
	using ClientSidePredictionFn = void(__fastcall*)(void*, PredictionStage);
	static auto clientSidePrediction = reinterpret_cast<ClientSidePredictionFn>(
		Utils::Memory::SignatureScan("engine2.dll", "40 55 41 56 48 83 EC ? 80 B9"));
	static bool told = false;
	if (!clientSidePrediction)
	{
		if (!told)
		{
			told = true;
			MESSAGE_ERROR("[prediction] engine2 ClientSidePredict signature missing: high ping engine prediction off");
		}
		return false;
	}

	void* const client = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!client)
		return false;

	static bool faulted = false;
	if (faulted)
		return false;
	if (!SehEnginePredict(clientSidePrediction, client, stage))
	{
		faulted = true;
		MESSAGE_ERROR("[prediction] engine2 ClientSidePredict faulted: high ping engine prediction off");
		return false;
	}
	return true;
}

bool Prediction::RunBeforeCreateMove(CUserCmd* pCmd)
{
	if (!pCmd)
		return false;

	const int tick = GlobalVars::GetTickCount();
	// CreateMove goes over the same tick 2-4 times: the new cmd is created between passes, and the game's own prediction
	// after CreateMove runs on it. Running here once per tick predicts what the last pass left; a second run would only
	// step the animgraph on the cmd the game is about to predict itself. EngineSkipRepeats false: every pass runs it.
	const bool same = EngineSkipRepeats && EngineLastTick == static_cast<uint64_t>(tick) && EngineLastTick != ~0ull;
	if (same)
	{
		++EngineSkipped;
	}
	else if (RunClientPrediction(PredictionStage::CLIENT_COMMAND_TICK))
	{
		s_EngineTick = tick;
		EngineLastTick = static_cast<uint64_t>(tick);
		++EngineRan;
	}

	const ULONGLONG now = GetTickCount64();
	if (now - EngineReportedAt > 10000)
	{
		if (EngineReportedAt && (EngineRan || EngineSkipped))
			MESSAGE_INFO("[prediction] engine: ran %d times, skipped %d repeat passes in the same tick (skip repeats %s)", EngineRan, EngineSkipped,
				EngineSkipRepeats ? "on" : "off");
		EngineReportedAt = now;
		EngineRan = EngineSkipped = 0;
	}
	return s_EngineTick != 0 && s_EngineTick == tick;
}
