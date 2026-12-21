#include "menu_internal.h"
#include "../features/world/vp_surface.h"

/* visuals > world page "materials" group rows ( Mori world page: model wetness / model frosting, map visual controls: map wireframe ) */
void menu_vp_surface( )
{
	ImGui::Checkbox( "old shaders", &GET_VARIABLE( g_variables.m_old_shaders, bool ) );

	ImGui::Checkbox( "model wetness", &GET_VARIABLE( g_variables.m_model_wetness, bool ) );
	if ( GET_VARIABLE( g_variables.m_model_wetness, bool ) ) {
		ImGui::OptionPopup(
			"model wetness settings",
			[ & ]( ) {
				ImGui::SliderFloat( "coverage##model wetness", &GET_VARIABLE( g_variables.m_model_wetness_coverage, float ), 0.f, 4.f, "%.2f" );
				ImGui::SliderFloat( "speed##model wetness", &GET_VARIABLE( g_variables.m_model_wetness_speed, float ), 0.f, 10.f, "%.2f" );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "model frosting", &GET_VARIABLE( g_variables.m_model_frosting, bool ) );
	if ( GET_VARIABLE( g_variables.m_model_frosting, bool ) ) {
		ImGui::OptionPopup(
			"model frosting settings",
			[ & ]( ) {
				/* amphs: on = never melts ( forced amount ), off = native grow outdoors / melt under a roof */
				ImGui::Checkbox( "keep indoors##frost", &GET_VARIABLE( g_variables.m_vp_rain_frost_indoors, bool ) );
				if ( GET_VARIABLE( g_variables.m_vp_rain_frost_indoors, bool ) )
					ImGui::SliderFloat( "amount##model frosting", &GET_VARIABLE( g_variables.m_model_frosting_amount, float ), 0.f, 1.f, "%.2f" );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "map wireframe", &GET_VARIABLE( g_variables.m_world_wireframe, bool ) );
	if ( GET_VARIABLE( g_variables.m_world_wireframe, bool ) ) {
		ImGui::OptionPopup(
			"map wireframe settings",
			[ & ]( ) {
				ImGui::ColorEdit4( "color##map wireframe", &GET_VARIABLE( g_variables.m_world_wireframe_color, c_color ), color_picker_alpha_flags );
				ImGui::TextWrapped( "Draws edges of the rendered world meshes, independently of mat_wireframe." );
				ImGui::TextWrapped( "%s", n_vp_surface::status( ).c_str( ) );
			},
			ImVec2( 220.f, -1.f ) );
	}
}
