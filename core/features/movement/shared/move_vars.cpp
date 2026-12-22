#include "move_vars.h"
#include "../texturebug/knobs.h"
#include "../leg_surf/knobs.h"
#include "../strafe/advanced_strafe.h"
#include "../fireman/options.h"

#include "../../practice/practice.h"
#include "../../../config/variables.h"

#include <algorithm>
#include <cstring>

namespace
{
	bool On( std::uint32_t var ) { return GET_VARIABLE( var, bool ); }

	float Flt( std::uint32_t var, float lo, float hi ) { return std::clamp( GET_VARIABLE( var, float ), lo, hi ); }

	int Int( std::uint32_t var, int lo, int hi ) { return std::clamp( GET_VARIABLE( var, int ), lo, hi ); }

	void Bind( Keybind& out, std::uint32_t var ) { out.Active = n_practice::bind_active( GET_VARIABLE( var, key_bind_t ) ); }
}

void MoveVars::Sync( )
{
	using namespace Variables::Misc;

	SafeMode = On( g_variables.m_safe_mode );

	Bhop          = On( g_variables.m_mv_bhop );
	BhopKey.Active = true;
	AutoStrafe    = On( g_variables.m_mv_air_strafe );
	Bind( AutoStrafeKey, g_variables.m_mv_air_strafe_key );
	JumpBug       = On( g_variables.m_mv_jump_bug );
	Bind( JumpBugKey, g_variables.m_mv_jump_bug_key );

	EdgeBug = On( g_variables.m_mv_edge_bug );
	Bind( EdgeBugKey, g_variables.m_mv_edge_bug_key );
	EdgeSkip = On( g_variables.m_mv_edge_skip );

	PixelSurf = On( g_variables.m_mv_pixel_surf );
	Bind( PixelSurfKey, g_variables.m_mv_pixel_surf_key );
	PixelSurfLines    = On( g_variables.m_mv_pixel_surf_lines );
	PixelSurfSimple   = On( g_variables.m_mv_pixel_surf_simple );
	PixelSurfDistance = Int( g_variables.m_mv_pixel_surf_distance, 100, 2000 );
	PixelSurfMap      = On( g_variables.m_mv_pixel_surf_map );

	TextureBug = On( g_variables.m_mv_texture_bug );
	Bind( TextureBugKey, g_variables.m_mv_texture_bug_key );
	TextureBugAssistFov   = Flt( g_variables.m_mv_texture_bug_assist_fov, 0.f, 90.f );
	TextureBugAssistTicks = Int( g_variables.m_mv_texture_bug_assist_ticks, 0, 64 );

	Bounce     = On( g_variables.m_mv_bounce );
	Bind( BounceKey, g_variables.m_mv_bounce_key );
	BounceLeg  = On( g_variables.m_mv_bounce_leg );
	BounceHead = On( g_variables.m_mv_bounce_head );
	BounceDuckPose    = On( g_variables.m_mv_bounce_duck_pose );
	BounceAssistFov   = Flt( g_variables.m_mv_bounce_assist_fov, 0.f, 90.f );
	BounceAssistTicks = Int( g_variables.m_mv_bounce_assist_ticks, 0, 64 );

	LegSurfVars::DuckPose    = On( g_variables.m_mv_leg_surf_duck_pose );
	LegSurfVars::Accel       = On( g_variables.m_mv_leg_surf_accel );
	LegSurfVars::AccelLegit  = On( g_variables.m_mv_leg_surf_accel_legit );
	LegSurfVars::AssistFov   = Flt( g_variables.m_mv_leg_surf_assist_fov, 0.f, 90.f );
	LegSurfVars::AssistTicks = Int( g_variables.m_mv_leg_surf_assist_ticks, 0, 64 );

	RiseBug = On( g_variables.m_mv_rise_bug );
	Bind( RiseBugKey, g_variables.m_mv_rise_bug_key );
	RiseBugVisualise = On( g_variables.m_mv_rise_bug_visualise );
	RiseBugSimple    = On( g_variables.m_mv_rise_bug_simple );
	RiseBugDistance  = Int( g_variables.m_mv_rise_bug_distance, 100, 2000 );
	RiseBugMinLength = Int( g_variables.m_mv_rise_bug_min_length, 0, 500 );

	HeadSurf = On( g_variables.m_mv_head_surf );
	Bind( HeadSurfKey, g_variables.m_mv_head_surf_key );
	HeadSurfVisualise = On( g_variables.m_mv_head_surf_visualise );
	HeadSurfLines     = On( g_variables.m_mv_head_surf_lines );
	HeadSurfSimple    = On( g_variables.m_mv_head_surf_simple );
	HeadSurfDistance  = Int( g_variables.m_mv_head_surf_distance, 100, 2000 );
	HeadSurfReverseBrake = On( g_variables.m_mv_head_surf_reverse_brake );
	HeadSurfTurn         = On( g_variables.m_mv_head_surf_turn );
	HeadSurfAdvanced     = On( g_variables.m_mv_head_surf_advanced );
	HeadSurfAdvancedMs   = Flt( g_variables.m_mv_head_surf_advanced_ms, 1.f, 50.f );
	HeadSurfDuckPose     = On( g_variables.m_mv_head_surf_duck_pose );
	AirStuckVars::Type = std::clamp( GET_VARIABLE( g_variables.m_mv_air_strafe_type, int ), 0, 1 );

	SurfGlueVars::Enabled = On( g_variables.m_mv_surf_glue );
	Bind( SurfGlueVars::Key, g_variables.m_mv_surf_glue_key );

	FiremanVars::Enabled     = On( g_variables.m_mv_fireman );
	FiremanVars::SidesOnly   = On( g_variables.m_mv_fireman_sides_only );
	FiremanVars::Approach    = On( g_variables.m_mv_fireman_approach );
	FiremanVars::Diagnostics = On( g_variables.m_mv_fireman_diagnostics );
}
