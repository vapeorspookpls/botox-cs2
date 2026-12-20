#pragma once

#include "../features.h"
#include "../../../ext/imgui/imgui.h"
#include "../../../valve/vectors/vectors.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class C_CSPlayerPawn;

namespace f_esp { BOTOX_FEATURE_MODULE_API }

namespace n_esp
{
	enum e_esp_font : int {
		esp_font_text = 0,
		esp_font_bold,
		esp_font_small,
		esp_font_icon
	};

	struct esp_box_t {
		float left   = 0.f;
		float top    = 0.f;
		float right  = 0.f;
		float bottom = 0.f;
		float width  = 0.f;
		float height = 0.f;
	};

	struct esp_skeleton_edge_t {
		int child  = 0;
		int parent = 0;
		Vector3D child_pos{ };
		Vector3D parent_pos{ };
	};

	struct esp_player_t {
		float alpha         = 1.f;
		esp_box_t box{ };

		std::string name    = { };
		bool bot            = false;
		int health          = 100;
		float health_factor = 1.f;
		bool visible        = false;
		float distance      = 0.f;

		std::uint16_t weapon_def_idx = 0;
		float ammo_factor            = 1.f;

		bool flags[ 16 ] = { };
		int money        = 0;

		bool has_obb = false;
		Vector3D obb_mins{ };
		Vector3D obb_maxs{ };
		Matrix3x4_t frame{ };

		std::vector< esp_skeleton_edge_t > skeleton_edges = { };
		std::vector< Vector2D > skeleton_2d_points        = { }; // optional pre-projected 2D segments (pairs) for preview

		bool has_los     = false;
		Vector3D los_start{ };
		Vector3D los_end{ };
	};

	enum class e_cmd_type : std::uint8_t {
		line = 0,
		rect,
		rect_filled,
		gradient_rect,
		poly_filled,
		poly_outline,
		polyline,
		polyline_gradient, // col1 top -> col2 bottom, p1.y .. p2.y
		circle,
		circle_filled,
		text
	};

	struct esp_draw_cmd_t {
		e_cmd_type type = e_cmd_type::line;
		ImVec2 p1{ };
		ImVec2 p2{ };
		ImVec2 p3{ };
		ImVec2 p4{ };
		std::uint32_t col1 = 0;
		std::uint32_t col2 = 0;
		std::uint32_t col3 = 0;
		float thickness    = 1.f;
		float rounding     = 0.f;
		float radius       = 0.f;
		int font_slot      = esp_font_text;
		int text_flags     = 0; // 0 = none, 1 = dropshadow, 2 = outline
		std::string str    = { };
		std::vector< ImVec2 > pts = { };
	};

	ImFont* resolve_font( int font_slot );
	ImVec2 measure_text( int font_slot, const char* text );

	void push_line( std::vector< esp_draw_cmd_t >& out, ImVec2 a, ImVec2 b, std::uint32_t col, float thickness = 1.f );
	void push_rect( std::vector< esp_draw_cmd_t >& out, ImVec2 min, ImVec2 max, std::uint32_t col, float thickness = 1.f, float rounding = 0.f );
	void push_rect_filled( std::vector< esp_draw_cmd_t >& out, ImVec2 min, ImVec2 max, std::uint32_t col, float rounding = 0.f );
	void push_gradient_rect( std::vector< esp_draw_cmd_t >& out, ImVec2 min, ImVec2 max, std::uint32_t top, std::uint32_t bottom, float rounding = 0.f );
	void push_corner_rect( std::vector< esp_draw_cmd_t >& out, float left, float top, float right, float bottom, std::uint32_t col, float thickness = 1.f, float rounding = 0.f );
	void push_text( std::vector< esp_draw_cmd_t >& out, int font_slot, ImVec2 pos, const std::string& text, std::uint32_t col, std::uint32_t shadow_col = 0xFF000000u, int text_flags = 1 );
	void push_ring_arrow( std::vector< esp_draw_cmd_t >& out, ImVec2 pos, float dir_x, float dir_y, float width, float height, std::uint32_t col );

	using w2s_fn = std::function< bool( const Vector3D&, Vector2D& ) >;
	void draw_player( const esp_player_t& player, const w2s_fn& w2s, std::vector< esp_draw_cmd_t >& out );

	// world hitbox: capsule a..b ( radius > 0 ) or box mins / maxs in frame
	struct esp_hitbox_t {
		Vector3D a{ }, b{ };
		float radius = 0.f;
		Matrix3x4_t frame{ };
		Vector3D mins{ }, maxs{ };
		int group = 0;
	};

	// menu esp preview agent ( preview_model.cpp, agent space at the origin facing +x ) + the camera it was drawn with
	struct preview_agent_t {
		float view_proj[ 4 ][ 4 ]{ }; // n_preview_proj, uv of the panel texture
		Vector3D cam_origin{ };
		Vector3D head{ }, forward{ };
		Matrix3x4_t frame{ };
		std::vector< esp_skeleton_edge_t > edges = { };
		std::vector< esp_hitbox_t > hitboxes     = { };
	};
	// agent-space bones ( game BONE_* order, at least BONE_ANKLE_R + 1 ) -> skeleton edges / head / frame; view_proj + cam_origin are the caller's
	void preview_snapshot( const Vector3D* bones, preview_agent_t& out );
	// preview: hitboxes ( live esp pushes these in collect_players, draw_player never does )
	void draw_preview_extras( const esp_player_t& player, const preview_agent_t* live, const w2s_fn& w2s, std::vector< esp_draw_cmd_t >& out );
	// preview: glow ring from the agent texture's alpha ( the panorama scene has no glow pass ), call before drawing the image itself
	void draw_preview_glow( ImDrawList* list, void* texture, ImVec2 min, ImVec2 max, bool visible );

	// esp_grenades.cpp, game thread ( on_paint ): held grenade path, live trajectories, proximity warning
	void collect_grenades( std::vector< esp_draw_cmd_t >& out );
	void reset_grenades( );
	void render_commands( ImDrawList* list, const std::vector< esp_draw_cmd_t >& cmds );
	void reapply_glow( void* glow_property ); // DrawGlow hook, after original

	// game bullet walk eye -> point: damage reaching target_index after going through something, 0 = blocked / clear line. hitgroup + armor not applied
	float wall_damage( C_CSPlayerPawn* local, const Vector3D& eye, const Vector3D& point, int target_index, int hitgroup = 0 );
	// game hitbox set, matched by bone name ( model independent ): out[ j ] = centre of bones[ j ]'s hitbox, bit j set = found
	std::uint32_t hitbox_centers( void* pawn, const char* const* bones, int n_bones, Vector3D* out );
	// every hitbox of the game set as a world capsule ( a, b, radius )
	bool hitbox_capsules( void* pawn, std::vector< esp_hitbox_t >& out );
}
