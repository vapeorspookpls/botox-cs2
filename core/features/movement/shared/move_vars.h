#pragma once

// Variables::Misc settings as plain globals, refreshed from the botox config by MoveVars::Sync()
// every CreateMove and paint. Keybind::IsActive() = botox key semantics (0 always, 1 hold, 2 toggle; dead while binds_blocked).

struct Keybind
{
	bool Active = false;
	bool IsActive() const { return Active; }
};

namespace Variables::Misc
{
	inline bool SafeMode = false;

	inline bool Bhop = false;
	inline Keybind BhopKey;
	inline bool AutoStrafe = false;
	inline Keybind AutoStrafeKey;
	inline bool JumpBug = false;
	inline Keybind JumpBugKey;

	inline bool EdgeBug = false;
	inline Keybind EdgeBugKey;
	inline bool EdgeSkip = false; // edge skip ( its key read in edgebug.cpp )

	inline bool PixelSurf = false;
	inline Keybind PixelSurfKey;
	inline bool PixelSurfLines = true;    // pixel surf lines (leg surf edges, drawn like head surf lines)
	inline bool PixelSurfSimple = false;  // plain white lines without outline
	inline int PixelSurfDistance = 500;   // render / scan distance (100 .. 2000)
	inline bool PixelSurfMap = true;      // use precomputed full-map cache when present (fallback: live scan)

	inline bool TextureBug = false;
	inline Keybind TextureBugKey;
	inline float TextureBugAssistFov = 30.f; // 0 = off
	inline int TextureBugAssistTicks = 32;   // 0 = off

	// bounce bind: the leg surf engine's rising path (Interium Leg Bounce / Head Bounce)
	inline bool Bounce = false;
	inline Keybind BounceKey;
	inline bool BounceLeg = true;
	inline bool BounceHead = true;
	inline bool BounceDuckPose = true;
	inline float BounceAssistFov = 30.f; // 0 = off
	inline int BounceAssistTicks = 32;   // 0 = off

	inline bool RiseBug = false;
	inline Keybind RiseBugKey;
	inline bool RiseBugVisualise = true;
	inline bool RiseBugSimple = false;
	inline int RiseBugDistance = 500;
	inline int RiseBugMinLength = 0;

	inline bool HeadSurf = false;
	inline Keybind HeadSurfKey;
	inline bool HeadSurfVisualise = true;
	inline bool HeadSurfLines = true;
	inline bool HeadSurfSimple = false;
	inline int HeadSurfDistance = 500;
	inline bool HeadSurfReverseBrake = false; // "endpoint braking": off = no brake / reverse at a lip end
	inline bool HeadSurfTurn = false;         // "change direction": a key held back along the lip turns the ride around
	inline bool HeadSurfAdvanced = false;     // "advanced": head surf + texturebug seam solver race per cmd
	inline float HeadSurfAdvancedMs = 9.f;    // "CPU allowance" 1 .. 50
	inline bool HeadSurfDuckPose = false;     // the leg surf engine's head mode may duck (user: opt-in, default off)
}

namespace MoveVars
{
	// game thread (CreateMove, paint)
	void Sync();
}
