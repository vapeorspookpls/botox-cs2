#include "menu_internal.h"
#include "particle_shapes.h"
#include "../features/movement/head_surf/head_lips.h"

void n_menu::impl_t::tab_movement( )
{
	switch ( this->m_subtab ) {
	case 0: {
		menu_columns_begin( );

		const auto leg_surf_knobs = [ & ]( const char* id, float& fov, int& ticks ) {
			ImGui::PushID( id );
			ImGui::Checkbox( "use duck pose", &GET_VARIABLE( g_variables.m_mv_leg_surf_duck_pose, bool ) );
			ImGui::Checkbox( "acceleration", &GET_VARIABLE( g_variables.m_mv_leg_surf_accel, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_leg_surf_accel, bool ) )
				ImGui::Checkbox( "legit acceleration", &GET_VARIABLE( g_variables.m_mv_leg_surf_accel_legit, bool ) );
			ImGui::SliderFloat( "assist max fov", &fov, 0.f, 90.f, fov <= 0.f ? "off" : "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
			ImGui::SliderInt( "assist max ticks", &ticks, 0, 64, ticks <= 0 ? "off" : "%d", ImGuiSliderFlags_AlwaysClamp );
			ImGui::PopID( );
		};

		if ( menu_group_begin( "movement" ) ) {
			ImGui::Checkbox( "bunny hop", &GET_VARIABLE( g_variables.m_mv_bhop, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_bhop, bool ) ) {
				ImGui::OptionPopup(
					"bunny hop settings",
					[ & ]( ) {
						ImGui::SliderInt( "hit chance##mvbhophit", &GET_VARIABLE( g_variables.m_mv_bhop_hit_chance, int ), 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp );
						ImGui::Checkbox( "duck slow landings##mvbhoplandduck", &GET_VARIABLE( g_variables.m_mv_bhop_landing_duck, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "delay hop", &GET_VARIABLE( g_variables.m_mv_delay_hop, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_delay_hop, bool ) ) {
				ImGui::OptionPopup(
					"delay hop settings",
					[ & ]( ) {
						ImGui::Label( "delay hop keybind" );
						ImGui::Keybind( "delay hop key", &GET_VARIABLE( g_variables.m_mv_delay_hop_key, key_bind_t ) );
						ImGui::SliderInt( "ticks to wait##mvdhticks", &GET_VARIABLE( g_variables.m_mv_delay_hop_ticks, int ), 1, 8, "%d", ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "edge jump", &GET_VARIABLE( g_variables.m_mv_edge_jump, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_jump, bool ) ) {
				ImGui::OptionPopup(
					"edge jump settings",
					[ & ]( ) {
						ImGui::Label( "edge jump keybind" );
						ImGui::Keybind( "edge jump key", &GET_VARIABLE( g_variables.m_mv_edge_jump_key, key_bind_t ) );
						ImGui::Checkbox( "on ladders##mvejladder", &GET_VARIABLE( g_variables.m_mv_edge_jump_ladder, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "long jump", &GET_VARIABLE( g_variables.m_mv_long_jump, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_long_jump, bool ) ) {
				ImGui::OptionPopup(
					"long jump settings",
					[ & ]( ) {
						ImGui::Label( "long jump keybind" );
						ImGui::Keybind( "long jump key", &GET_VARIABLE( g_variables.m_mv_long_jump_key, key_bind_t ) );
						ImGui::Checkbox( "adaptive key cancelling", &GET_VARIABLE( g_variables.m_mv_long_jump_adaptive, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_long_jump_adaptive, bool ) ) {
							auto& stop = GET_VARIABLE( g_variables.m_mv_long_jump_adaptive_stop, std::vector< bool > );
							ImGui::MultiCombo( "stop cancelling when##mvljadstop", stop, { "let go", "landed", "time passes" }, stop.size( ) );
							if ( stop.size( ) > 2 && stop[ 2 ] )
								ImGui::SliderFloat( "time after jump##mvljadtime", &GET_VARIABLE( g_variables.m_mv_long_jump_adaptive_time, float ), 0.02f,
								                    1.f, "%.2f s" );
						}
						ImGui::Checkbox( "edge jump##mvljej", &GET_VARIABLE( g_variables.m_mv_long_jump_edge_jump, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_long_jump_edge_jump, bool ) )
							ImGui::Checkbox( "on ladders##mvljejladder", &GET_VARIABLE( g_variables.m_mv_long_jump_edge_jump_ladder, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "mini jump", &GET_VARIABLE( g_variables.m_mv_mini_jump, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_mini_jump, bool ) ) {
				ImGui::OptionPopup(
					"mini jump settings",
					[ & ]( ) {
						ImGui::Label( "mini jump keybind" );
						ImGui::Keybind( "mini jump key", &GET_VARIABLE( g_variables.m_mv_mini_jump_key, key_bind_t ) );
						ImGui::Checkbox( "edge jump##mvmjej", &GET_VARIABLE( g_variables.m_mv_mini_jump_edge_jump, bool ) );
						ImGui::Checkbox( "hold crouch##mvmjduck", &GET_VARIABLE( g_variables.m_mv_mini_jump_hold_duck, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "jump bug", &GET_VARIABLE( g_variables.m_mv_jump_bug, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_jump_bug, bool ) ) {
				ImGui::OptionPopup(
					"jump bug settings",
					[ & ]( ) {
						ImGui::Label( "jump bug keybind" );
						ImGui::Keybind( "jump bug key", &GET_VARIABLE( g_variables.m_mv_jump_bug_key, key_bind_t ) );
						ImGui::Checkbox( "standing##mvjbstand", &GET_VARIABLE( g_variables.m_mv_jump_bug_standing, bool ) );
						ImGui::Checkbox( "crouching##mvjbcrouch", &GET_VARIABLE( g_variables.m_mv_jump_bug_crouching, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "crouch bug", &GET_VARIABLE( g_variables.m_mv_crouch_bug, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_crouch_bug, bool ) ) {
				ImGui::OptionPopup(
					"crouch bug settings",
					[ & ]( ) {
						ImGui::Label( "crouch bug keybind" );
						ImGui::Keybind( "crouch bug key", &GET_VARIABLE( g_variables.m_mv_crouch_bug_key, key_bind_t ) );
						ImGui::Checkbox( "standing##mvcbstand", &GET_VARIABLE( g_variables.m_mv_crouch_bug_standing, bool ) );
						ImGui::Checkbox( "crouching##mvcbcrouch", &GET_VARIABLE( g_variables.m_mv_crouch_bug_crouching, bool ) );
						ImGui::Checkbox( "only vs fall damage##mvcbfall", &GET_VARIABLE( g_variables.m_mv_crouch_bug_fall_damage, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "air duck", &GET_VARIABLE( g_variables.m_mv_air_duck, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_air_duck, bool ) ) {
				ImGui::OptionPopup(
					"air duck settings",
					[ & ]( ) {
						ImGui::Label( "air duck keybind" );
						ImGui::Keybind( "air duck key", &GET_VARIABLE( g_variables.m_mv_air_duck_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "auto duck", &GET_VARIABLE( g_variables.m_mv_auto_duck, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_auto_duck, bool ) ) {
				ImGui::OptionPopup(
					"auto duck settings",
					[ & ]( ) {
						ImGui::Label( "auto duck keybind" );
						ImGui::Keybind( "auto duck key", &GET_VARIABLE( g_variables.m_mv_auto_duck_key, key_bind_t ) );
						ImGui::SliderInt( "ticks##mvautoduck", &GET_VARIABLE( g_variables.m_mv_auto_duck_ticks, int ), 1, 32, "%d", ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "air strafe", &GET_VARIABLE( g_variables.m_mv_air_strafe, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_air_strafe, bool ) ) {
				ImGui::OptionPopup(
					"air strafe settings",
					[ & ]( ) {
						ImGui::Label( "air strafe keybind" );
						ImGui::Keybind( "air strafe key", &GET_VARIABLE( g_variables.m_mv_air_strafe_key, key_bind_t ) );
						ImGui::Combo( "type##mvastype", &GET_VARIABLE( g_variables.m_mv_air_strafe_type, int ), "normal\0advanced\0" );
						ImGui::Checkbox( "fully directional##mvasdir", &GET_VARIABLE( g_variables.m_mv_air_strafe_directional, bool ) );
						ImGui::Checkbox( "sub tick strafer##mvasquant", &GET_VARIABLE( g_variables.m_mv_strafe_quantized, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "legit auto strafer", &GET_VARIABLE( g_variables.m_mv_legit_strafe, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_legit_strafe, bool ) ) {
				ImGui::OptionPopup(
					"legit auto strafer settings",
					[ & ]( ) {
						ImGui::Label( "legit auto strafer keybind" );
						ImGui::Keybind( "legit auto strafer key", &GET_VARIABLE( g_variables.m_mv_legit_strafe_key, key_bind_t ) );
						ImGui::Checkbox( "check mouse##mvlsmouse", &GET_VARIABLE( g_variables.m_mv_legit_strafe_check_mouse, bool ) );
						ImGui::Checkbox( "check buttons##mvlsbuttons", &GET_VARIABLE( g_variables.m_mv_legit_strafe_check_buttons, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "no ladder regrab", &GET_VARIABLE( g_variables.m_mv_no_ladder_regrab, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_no_ladder_regrab, bool ) ) {
				ImGui::OptionPopup(
					"no ladder regrab settings",
					[ & ]( ) { ImGui::Checkbox( "ignore held keys##mvnlrheld", &GET_VARIABLE( g_variables.m_mv_no_ladder_regrab_ignore_held, bool ) ); },
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "ladder glide", &GET_VARIABLE( g_variables.m_mv_ladder_glide, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_ladder_glide, bool ) ) {
				ImGui::OptionPopup(
					"ladder glide settings",
					[ & ]( ) {
						ImGui::Label( "ladder glide keybind" );
						ImGui::Keybind( "ladder glide key", &GET_VARIABLE( g_variables.m_mv_ladder_glide_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "fast ladder", &GET_VARIABLE( g_variables.m_mv_fast_ladder, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_fast_ladder, bool ) ) {
				ImGui::OptionPopup(
					"fast ladder settings",
					[ & ]( ) {
						ImGui::Label( "fast ladder keybind" );
						ImGui::Keybind( "fast ladder key", &GET_VARIABLE( g_variables.m_mv_fast_ladder_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "instant descent", &GET_VARIABLE( g_variables.m_mv_instant_descent, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_instant_descent, bool ) ) {
				ImGui::OptionPopup(
					"instant descent settings",
					[ & ]( ) {
						ImGui::Label( "instant descent keybind" );
						ImGui::Keybind( "instant descent key", &GET_VARIABLE( g_variables.m_mv_instant_descent_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "auto fireman", &GET_VARIABLE( g_variables.m_mv_fireman, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_fireman, bool ) ) {
				ImGui::OptionPopup(
					"auto fireman settings",
					[ & ]( ) {
						ImGui::Label( "fireman keybind" );
						ImGui::Keybind( "fireman key", &GET_VARIABLE( g_variables.m_mv_fireman_key, key_bind_t ) );
						ImGui::Checkbox( "move to ladder##mvfrapproach", &GET_VARIABLE( g_variables.m_mv_fireman_approach, bool ) );
						ImGui::Checkbox( "sides only##mvfrsides", &GET_VARIABLE( g_variables.m_mv_fireman_sides_only, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_fireman_sides_only, bool ) ) {
							ImGui::Label( "side keybind" );
							ImGui::Keybind( "fireman side key", &GET_VARIABLE( g_variables.m_mv_fireman_side_key, key_bind_t ) );
						}
						ImGui::Checkbox( "diagnostics##mvfrdiag", &GET_VARIABLE( g_variables.m_mv_fireman_diagnostics, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "edge bug", &GET_VARIABLE( g_variables.m_mv_edge_bug, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_bug, bool ) ) {
				ImGui::OptionPopup(
					"edge bug settings",
					[ & ]( ) {
						ImGui::Label( "edgebug keybind" );
						ImGui::Keybind( "edge bug key", &GET_VARIABLE( g_variables.m_mv_edge_bug_key, key_bind_t ) );
						/* standing -> standing ebs only, holding duck -> ducked ebs only */
						if ( ImGui::Checkbox( "current stance only##ebcurstance", &GET_VARIABLE( g_variables.m_mv_edge_bug_cur_stance, bool ) ) &&
						     GET_VARIABLE( g_variables.m_mv_edge_bug_cur_stance, bool ) )
							GET_VARIABLE( g_variables.m_mv_edge_bug_dont_unduck, bool ) = false;
						/* standing -> both, holding duck -> ducked ebs only, never released */
						if ( ImGui::Checkbox( "dont unduck##ebdontunduck", &GET_VARIABLE( g_variables.m_mv_edge_bug_dont_unduck, bool ) ) &&
						     GET_VARIABLE( g_variables.m_mv_edge_bug_dont_unduck, bool ) )
							GET_VARIABLE( g_variables.m_mv_edge_bug_cur_stance, bool ) = false;
						ImGui::SliderFloat( "edge bug predict time", &GET_VARIABLE( g_variables.m_mv_edge_bug_predict_time, float ), 0.02f, 2.f, "%.2f s" );
						/* none picked = both */
						if ( !GET_VARIABLE( g_variables.m_mv_edge_bug_cur_stance, bool ) && !GET_VARIABLE( g_variables.m_mv_edge_bug_dont_unduck, bool ) )
							ImGui::MultiCombo( "stance##ebtypes", GET_VARIABLE( g_variables.m_mv_edge_bug_types, std::vector< bool > ), { "ducked", "standing" },
							                   GET_VARIABLE( g_variables.m_mv_edge_bug_types, std::vector< bool > ).size( ) );

						ImGui::Checkbox( "autostrafe to edge", &GET_VARIABLE( g_variables.m_mv_edge_bug_autostrafe_to_edge, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_autostrafe_to_edge, bool ) ) {
							/* cone on the PATH, not the push: max bend off the starting course; lips outside it are never picked. 180 = unclamped */
							ImGui::SliderFloat( "max path bend##ebstrafemax", &GET_VARIABLE( g_variables.m_mv_edge_bug_autostrafe_max_angle, float ), 0.f, 180.f,
							                    "%.0f deg" );
							/* all the turning a plan may do, left + right added up: low = only small nudges, high = more catches but curvy paths */
							ImGui::SliderFloat( "max turn##ebmaxturn", &GET_VARIABLE( g_variables.m_mv_edge_bug_max_turn, float ), 15.f, 360.f, "%.0f deg" );
							/* steer shapes on the air model first ( ~20x cheaper than a game run ), finds confirmed by the game */
							ImGui::Checkbox( "scout##ebscout", &GET_VARIABLE( g_variables.m_mv_edge_bug_scout, bool ) );
							/* bisect a sideways push between a run that lands on the lip and one that misses it */
							ImGui::Checkbox( "lip refine##ebrefine", &GET_VARIABLE( g_variables.m_mv_edge_bug_lip_refine, bool ) );
							/* push off the lip late ( on it ) or hook in then out ( beside it ): leaves the edge faster = wider eb window */
							ImGui::Checkbox( "lip exit##ebexit", &GET_VARIABLE( g_variables.m_mv_edge_bug_lip_exit, bool ) );
							if ( GET_VARIABLE( g_variables.m_mv_edge_bug_lip_refine, bool ) || GET_VARIABLE( g_variables.m_mv_edge_bug_lip_exit, bool ) )
								ImGui::SliderInt( "refine steps##ebrefsteps", &GET_VARIABLE( g_variables.m_mv_edge_bug_refine_steps, int ), 1, 12 );
							ImGui::Checkbox( "path bend##ebbend", &GET_VARIABLE( g_variables.m_mv_edge_bug_path_bend, bool ) );
							ImGui::Checkbox( "ebanat shapes##ebshapes", &GET_VARIABLE( g_variables.m_mv_edge_bug_ebanat_shapes, bool ) );
						}
						ImGui::Checkbox( "duck timing##ebducktiming", &GET_VARIABLE( g_variables.m_mv_edge_bug_duck_timing, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_duck_timing, bool ) )
							ImGui::Checkbox( "full window##ebfullwin", &GET_VARIABLE( g_variables.m_mv_edge_bug_full_window, bool ) );
						/* sim budget per search: 1x = csgo cost ( 0.3 tick ), 3x = 0.9 tick: more finds, fewer fps while falling with the key */
						ImGui::SliderFloat( "search effort##ebeffort", &GET_VARIABLE( g_variables.m_mv_edge_bug_search_effort, float ), 0.25f, 3.f, "%.2fx" );
						/* search from takeoff, not only once falling: more cmds searched per jump, eb may own the keys from the jump on */
						ImGui::Checkbox( "search while rising##ebrising", &GET_VARIABLE( g_variables.m_mv_edge_bug_search_rising, bool ) );

						ImGui::Checkbox( "mouse steer##ebsteer", &GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_steer, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_steer, bool ) ) {
							ImGui::SliderInt( "paths##ebpaths", &GET_VARIABLE( g_variables.m_mv_edge_bug_paths, int ), 1, 8 );
							ImGui::Checkbox( "prevent changing stance##ebkeepst", &GET_VARIABLE( g_variables.m_mv_edge_bug_steer_keep_stance, bool ) );
						}

						ImGui::Checkbox( "lock mouse on find", &GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock, bool ) ) {
							ImGui::Combo( "lock type##eblocktype", &GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock_type, int ), "smooth\0full\0" );
							ImGui::SliderFloat( "lock strength##eblockstr", &GET_VARIABLE( g_variables.m_mv_edge_bug_mouse_lock_strength, float ), 0.f, 100.f,
							                    "%.0f%%" );
						}

						detection_sound_combo( "detection sound##ebsound", GET_VARIABLE( g_variables.m_mv_edge_bug_sound, int ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_sound, int ) == 5 )
							sound_file_combo( "sound file##ebsndpath", GET_VARIABLE( g_variables.m_mv_edge_bug_sound_file, std::string ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_sound, int ) > 0 )
							ImGui::SliderFloat( "sound volume##ebsndvol", &GET_VARIABLE( g_variables.m_mv_edge_bug_sound_volume, float ), 0.f, 2.f, "%.2f" );

						ImGui::Combo( "detection mode##ebdetectmode", &GET_VARIABLE( g_variables.m_mv_edge_bug_detection_mode, int ), "normal\0enhanced\0ebanat\0" );
						ImGui::Checkbox( "allow dirty detections##mvebdirty", &GET_VARIABLE( g_variables.m_mv_edge_bug_dirty_detections, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "edgebug visualize", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_bug_visualize, bool ) ) {
				ImGui::OptionPopup(
					"edgebug visualize settings",
					[ & ]( ) {
						ImGui::ColorEdit4( "outline color##ebvizcolor", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_color, c_color ), color_picker_alpha_flags );
						ImGui::SliderFloat( "visualize thickness##ebvizthick", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_thickness, float ), 0.5f, 10.f,
						                    "%.1f" );
						ImGui::Combo( "pad shape##ebvizshape", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_shape, int ), "square\0circle\0" );
						ImGui::Combo( "pad fill##ebvizfill", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_fill, int ), "outline\0filled\0filled + outline\0" );
						if ( GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_fill, int ) != 0 ) {
							ImGui::ColorEdit4( "pad color##ebvizpadcolor", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_pad_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderFloat( "fill opacity##ebvizfilla", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_fill_alpha, float ), 0.05f, 1.f,
							                    "%.2f" );
						}
						ImGui::SliderFloat( "pad size##ebvizsize", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_size, float ), 4.f, 64.f, "%.0f" );
						ImGui::Checkbox( "project onto geometry", &GET_VARIABLE( g_variables.m_mv_edge_bug_visualize_projected, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "edge bug flash", &GET_VARIABLE( g_variables.m_mv_edge_bug_flash, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_bug_flash, bool ) ) {
				ImGui::OptionPopup(
					"edge bug flash settings",
					[ & ]( ) {
						ImGui::ColorEdit4( "flash color##mvebflash", &GET_VARIABLE( g_variables.m_mv_edge_bug_flash_color, c_color ),
						                   color_picker_alpha_flags );
						ImGui::SliderInt( "flash duration##mvebflashdur", &GET_VARIABLE( g_variables.m_mv_edge_bug_flash_duration, int ), 50, 1500,
						                  "%d ms", ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			/* edge skip: walk off / bug on a lip, strafe back + air duck onto it. own key, never while holding duck */
			ImGui::Checkbox( "edge skip", &GET_VARIABLE( g_variables.m_mv_edge_skip, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_skip, bool ) ) {
				ImGui::OptionPopup(
					"edge skip settings",
					[ & ]( ) {
						ImGui::Label( "edge skip keybind" );
						ImGui::Keybind( "edge skip key", &GET_VARIABLE( g_variables.m_mv_edge_skip_key, key_bind_t ) );
						ImGui::Checkbox( "use edgebug settings##esuseeb", &GET_VARIABLE( g_variables.m_mv_edge_skip_use_eb, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_skip_use_eb, bool ) )
							return;
						ImGui::SliderFloat( "predict time##esptime", &GET_VARIABLE( g_variables.m_mv_edge_skip_predict_time, float ), 0.02f, 2.f, "%.2f s" );
						ImGui::SliderFloat( "max path bend##esbend", &GET_VARIABLE( g_variables.m_mv_edge_skip_max_angle, float ), 0.f, 180.f, "%.0f deg" );
						ImGui::SliderInt( "search amount##essearch", &GET_VARIABLE( g_variables.m_mv_edge_skip_search_amount, int ), 1, 4 );

						ImGui::Checkbox( "lock mouse on find##eslock", &GET_VARIABLE( g_variables.m_mv_edge_skip_mouse_lock, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_skip_mouse_lock, bool ) ) {
							ImGui::Combo( "lock type##eslocktype", &GET_VARIABLE( g_variables.m_mv_edge_skip_mouse_lock_type, int ), "smooth\0full\0" );
							ImGui::SliderFloat( "lock strength##eslockstr", &GET_VARIABLE( g_variables.m_mv_edge_skip_mouse_lock_strength, float ), 0.f,
							                    100.f, "%.0f%%" );
						}

						detection_sound_combo( "detection sound##essound", GET_VARIABLE( g_variables.m_mv_edge_skip_sound, int ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_skip_sound, int ) == 5 )
							sound_file_combo( "sound file##essndpath", GET_VARIABLE( g_variables.m_mv_edge_skip_sound_file, std::string ) );
						if ( GET_VARIABLE( g_variables.m_mv_edge_skip_sound, int ) > 0 )
							ImGui::SliderFloat( "sound volume##essndvol", &GET_VARIABLE( g_variables.m_mv_edge_skip_sound_volume, float ), 0.f, 2.f, "%.2f" );

						ImGui::Checkbox( "visualize##esviz", &GET_VARIABLE( g_variables.m_mv_edge_skip_visualize, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "pixel surf", &GET_VARIABLE( g_variables.m_mv_pixel_surf, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_pixel_surf, bool ) ) {
				ImGui::OptionPopup(
					"pixel surf settings",
					[ & ]( ) {
						ImGui::Label( "pixel surf keybind" );
						ImGui::Keybind( "pixel surf key", &GET_VARIABLE( g_variables.m_mv_pixel_surf_key, key_bind_t ) );
						leg_surf_knobs( "mvpsleg", GET_VARIABLE( g_variables.m_mv_leg_surf_assist_fov, float ), GET_VARIABLE( g_variables.m_mv_leg_surf_assist_ticks, int ) );
						ImGui::Checkbox( "lines##mvpslines", &GET_VARIABLE( g_variables.m_mv_pixel_surf_lines, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_pixel_surf_lines, bool ) )
						{
							ImGui::Checkbox( "simple visuals##mvpssimple", &GET_VARIABLE( g_variables.m_mv_pixel_surf_simple, bool ) );
							ImGui::SliderInt( "render distance##mvpsdist", &GET_VARIABLE( g_variables.m_mv_pixel_surf_distance, int ), 100, 2000, "%d u",
							                  ImGuiSliderFlags_AlwaysClamp );
							ImGui::Checkbox( "map lines##mvpsmap", &GET_VARIABLE( g_variables.m_mv_pixel_surf_map, bool ) );
							if ( GET_VARIABLE( g_variables.m_mv_pixel_surf_map, bool ) ) {
								if ( ImGui::Button( "bake map lines##mvpsbake", ImVec2( 160.f, 0.f ) ) )
									HeadLips::RequestPixelBake();
								const auto map = HeadLips::GetPixelMapStatus();
								ImGui::SameLine();
								if ( map.Baking )
									ImGui::Text( map.Waiting ? "bake: waiting map..." : "bake: %d / %d edges", map.EdgesDone, map.EdgesTotal );
								else if ( map.Loaded )
									ImGui::Text( "map cache: %d lines", map.Lines );
								else
									ImGui::Text( "no map cache" );
							}
						}
						detection_sound_combo( "detection sound##pssound", GET_VARIABLE( g_variables.m_mv_pixel_surf_sound, int ) );
						if ( GET_VARIABLE( g_variables.m_mv_pixel_surf_sound, int ) == 5 )
							sound_file_combo( "sound file##pssndpath", GET_VARIABLE( g_variables.m_mv_pixel_surf_sound_file, std::string ) );
						if ( GET_VARIABLE( g_variables.m_mv_pixel_surf_sound, int ) > 0 )
							ImGui::SliderFloat( "sound volume##pssndvol", &GET_VARIABLE( g_variables.m_mv_pixel_surf_sound_volume, float ), 0.f, 2.f, "%.2f" );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "head surf", &GET_VARIABLE( g_variables.m_mv_head_surf, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_head_surf, bool ) ) {
				ImGui::OptionPopup(
					"head surf settings",
					[ & ]( ) {
						ImGui::Label( "head surf keybind" );
						ImGui::Keybind( "head surf key", &GET_VARIABLE( g_variables.m_mv_head_surf_key, key_bind_t ) );
						ImGui::Checkbox( "reverse & brake##mvhsbrake", &GET_VARIABLE( g_variables.m_mv_head_surf_reverse_brake, bool ) );
						ImGui::Checkbox( "change direction##mvhsturn", &GET_VARIABLE( g_variables.m_mv_head_surf_turn, bool ) );
						ImGui::Checkbox( "use duck pose##mvhsduck", &GET_VARIABLE( g_variables.m_mv_head_surf_duck_pose, bool ) );
						ImGui::Checkbox( "advanced##mvhsadv", &GET_VARIABLE( g_variables.m_mv_head_surf_advanced, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_head_surf_advanced, bool ) )
							ImGui::SliderFloat( "cpu allowance##mvhsadvms", &GET_VARIABLE( g_variables.m_mv_head_surf_advanced_ms, float ), 1.f, 50.f, "%.1f ms" );
						ImGui::Checkbox( "visualise##mvhsviz", &GET_VARIABLE( g_variables.m_mv_head_surf_visualise, bool ) );
						ImGui::Checkbox( "lines##mvhslines", &GET_VARIABLE( g_variables.m_mv_head_surf_lines, bool ) );
						ImGui::Checkbox( "simple visuals##mvhssimple", &GET_VARIABLE( g_variables.m_mv_head_surf_simple, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_head_surf_lines, bool ) )
							ImGui::SliderInt( "render distance##mvhsdist", &GET_VARIABLE( g_variables.m_mv_head_surf_distance, int ), 100, 2000, "%d u",
							                  ImGuiSliderFlags_AlwaysClamp );
						detection_sound_combo( "detection sound##hssound", GET_VARIABLE( g_variables.m_mv_head_surf_sound, int ) );
						if ( GET_VARIABLE( g_variables.m_mv_head_surf_sound, int ) == 5 )
							sound_file_combo( "sound file##hssndpath", GET_VARIABLE( g_variables.m_mv_head_surf_sound_file, std::string ) );
						if ( GET_VARIABLE( g_variables.m_mv_head_surf_sound, int ) > 0 )
							ImGui::SliderFloat( "sound volume##hssndvol", &GET_VARIABLE( g_variables.m_mv_head_surf_sound_volume, float ), 0.f, 2.f, "%.2f" );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "rise bug", &GET_VARIABLE( g_variables.m_mv_rise_bug, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_rise_bug, bool ) ) {
				ImGui::OptionPopup(
					"rise bug settings",
					[ & ]( ) {
						ImGui::Label( "rise bug keybind" );
						ImGui::Keybind( "rise bug key", &GET_VARIABLE( g_variables.m_mv_rise_bug_key, key_bind_t ) );
						ImGui::Checkbox( "visualise##mvrbviz", &GET_VARIABLE( g_variables.m_mv_rise_bug_visualise, bool ) );
						ImGui::Checkbox( "simple visuals##mvrbsimple", &GET_VARIABLE( g_variables.m_mv_rise_bug_simple, bool ) );
						auto& min_length = GET_VARIABLE( g_variables.m_mv_rise_bug_min_length, int );
						ImGui::SliderInt( "minimum length##mvrbmin", &min_length, 0, 500, min_length <= 0 ? "any" : "%d u", ImGuiSliderFlags_AlwaysClamp );
						if ( GET_VARIABLE( g_variables.m_mv_rise_bug_visualise, bool ) )
							ImGui::SliderInt( "render distance##mvrbdist", &GET_VARIABLE( g_variables.m_mv_rise_bug_distance, int ), 100, 2000, "%d u",
							                  ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "bounce", &GET_VARIABLE( g_variables.m_mv_bounce, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_bounce, bool ) ) {
				ImGui::OptionPopup(
					"bounce settings",
					[ & ]( ) {
						ImGui::Label( "bounce keybind" );
						ImGui::Keybind( "bounce key", &GET_VARIABLE( g_variables.m_mv_bounce_key, key_bind_t ) );
						ImGui::Checkbox( "leg bounce##mvbnleg", &GET_VARIABLE( g_variables.m_mv_bounce_leg, bool ) );
						ImGui::Checkbox( "head bounce##mvbnhead", &GET_VARIABLE( g_variables.m_mv_bounce_head, bool ) );
						ImGui::Checkbox( "use duck pose##mvbnduck", &GET_VARIABLE( g_variables.m_mv_bounce_duck_pose, bool ) );
						auto& fov = GET_VARIABLE( g_variables.m_mv_bounce_assist_fov, float );
						ImGui::SliderFloat( "assist max fov##mvbnfov", &fov, 0.f, 90.f, fov <= 0.f ? "off" : "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
						auto& ticks = GET_VARIABLE( g_variables.m_mv_bounce_assist_ticks, int );
						ImGui::SliderInt( "assist max ticks##mvbnticks", &ticks, 0, 64, ticks <= 0 ? "off" : "%d", ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "auto bounce", &GET_VARIABLE( g_variables.m_mv_auto_bounce, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_auto_bounce, bool ) ) {
				ImGui::OptionPopup(
					"auto bounce settings",
					[ & ]( ) {
						ImGui::Label( "auto bounce keybind" );
						ImGui::Keybind( "auto bounce key", &GET_VARIABLE( g_variables.m_mv_auto_bounce_key, key_bind_t ) );

						auto& ab_mode = GET_VARIABLE( g_variables.m_mv_auto_bounce_mode, int );
						if ( ab_mode < 0 || ab_mode > 2 )
							ab_mode = 0;
						ImGui::Combo( "mode##abmode", &ab_mode, "drop in\0keep speed\0stop\0" );
						ImGui::SliderFloat( "min speed gain", &GET_VARIABLE( g_variables.m_mv_auto_bounce_min_gain, float ), 0.f, 500.f, "%.0f" );
						ImGui::SliderFloat( "max sim reach##abreach", &GET_VARIABLE( g_variables.m_mv_auto_bounce_reach, float ), 16.f, 512.f, "%.0f u" );
						ImGui::Checkbox( "auto jump", &GET_VARIABLE( g_variables.m_mv_auto_bounce_jump, bool ) );
						ImGui::Checkbox( "crouch jump##abcrouch", &GET_VARIABLE( g_variables.m_mv_auto_bounce_crouch, bool ) );
						ImGui::Checkbox( "auto align##abalign", &GET_VARIABLE( g_variables.m_mv_auto_bounce_align, bool ) );
						ImGui::Checkbox( "visualize##abviz", &GET_VARIABLE( g_variables.m_mv_auto_bounce_visualize, bool ) );
						ImGui::ColorEdit4( "visualize color##abvizcolor", &GET_VARIABLE( g_variables.m_mv_auto_bounce_visualize_color, c_color ),
						                   color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "texture bug", &GET_VARIABLE( g_variables.m_mv_texture_bug, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_texture_bug, bool ) ) {
				ImGui::OptionPopup(
					"texture bug settings",
					[ & ]( ) {
						ImGui::Label( "texture bug keybind" );
						ImGui::Keybind( "texture bug key", &GET_VARIABLE( g_variables.m_mv_texture_bug_key, key_bind_t ) );
						leg_surf_knobs( "mvtbleg", GET_VARIABLE( g_variables.m_mv_texture_bug_assist_fov, float ), GET_VARIABLE( g_variables.m_mv_texture_bug_assist_ticks, int ) );
						detection_sound_combo( "detection sound##tbsound", GET_VARIABLE( g_variables.m_mv_texture_bug_sound, int ) );
						if ( GET_VARIABLE( g_variables.m_mv_texture_bug_sound, int ) == 5 )
							sound_file_combo( "sound file##tbsndpath", GET_VARIABLE( g_variables.m_mv_texture_bug_sound_file, std::string ) );
						if ( GET_VARIABLE( g_variables.m_mv_texture_bug_sound, int ) > 0 )
							ImGui::SliderFloat( "sound volume##tbsndvol", &GET_VARIABLE( g_variables.m_mv_texture_bug_sound_volume, float ), 0.f, 2.f, "%.2f" );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "surf glue", &GET_VARIABLE( g_variables.m_mv_surf_glue, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_surf_glue, bool ) ) {
				ImGui::OptionPopup(
					"surf glue settings",
					[ & ]( ) {
						ImGui::Label( "surf glue keybind" );
						ImGui::Keybind( "surf glue key", &GET_VARIABLE( g_variables.m_mv_surf_glue_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "corner stuck", &GET_VARIABLE( g_variables.m_mv_corner_stuck, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_corner_stuck, bool ) ) {
				ImGui::OptionPopup(
					"corner stuck settings",
					[ & ]( ) {
						ImGui::Label( "corner stuck keybind" );
						ImGui::Keybind( "corner stuck key", &GET_VARIABLE( g_variables.m_mv_corner_stuck_key, key_bind_t ) );
						ImGui::SliderFloat( "search allowance##mvcsms", &GET_VARIABLE( g_variables.m_mv_corner_stuck_search_ms, float ), 0.5f, 50.f, "%.1f ms" );
						ImGui::Checkbox( "steer to edges##mvcssteer", &GET_VARIABLE( g_variables.m_mv_corner_stuck_steer, bool ) );
						if ( GET_VARIABLE( g_variables.m_mv_corner_stuck_steer, bool ) )
							ImGui::SliderFloat( "steer range##mvcssr", &GET_VARIABLE( g_variables.m_mv_corner_stuck_steer_range, float ), 4.f, 64.f, "%.0f u" );
						ImGui::Checkbox( "visualize##mvcsviz", &GET_VARIABLE( g_variables.m_mv_corner_stuck_visualize, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}
		}
		menu_group_end( );

		menu_columns_next( );

		if ( menu_group_begin( "other" ) ) {
			ImGui::Checkbox( "null strafes", &GET_VARIABLE( g_variables.m_mv_null_strafes, bool ) );

			ImGui::Checkbox( "snap tap", &GET_VARIABLE( g_variables.m_mv_snap_tap, bool ) );

			ImGui::Checkbox( "blockbot", &GET_VARIABLE( g_variables.m_mv_blockbot, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_blockbot, bool ) ) {
				ImGui::OptionPopup(
					"blockbot settings",
					[ & ]( ) {
						ImGui::Label( "blockbot keybind" );
						ImGui::Keybind( "blockbot key", &GET_VARIABLE( g_variables.m_mv_blockbot_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "quick stop", &GET_VARIABLE( g_variables.m_mv_quick_stop, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_quick_stop, bool ) ) {
				ImGui::OptionPopup(
					"quick stop settings",
					[ & ]( ) { ImGui::Checkbox( "on land##mvqsland", &GET_VARIABLE( g_variables.m_mv_quick_stop_on_land, bool ) ); },
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "edge stop", &GET_VARIABLE( g_variables.m_mv_edge_stop, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_edge_stop, bool ) ) {
				ImGui::OptionPopup(
					"edge stop settings",
					[ & ]( ) {
						ImGui::Label( "edge stop keybind" );
						ImGui::Keybind( "edge stop key", &GET_VARIABLE( g_variables.m_mv_edge_stop_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "slow walk", &GET_VARIABLE( g_variables.m_mv_slow_walk, bool ) );
			if ( GET_VARIABLE( g_variables.m_mv_slow_walk, bool ) ) {
				ImGui::OptionPopup(
					"slow walk settings",
					[ & ]( ) {
						ImGui::Label( "slow walk keybind" );
						ImGui::Keybind( "slow walk key", &GET_VARIABLE( g_variables.m_mv_slow_walk_key, key_bind_t ) );
						ImGui::SliderFloat( "speed##mvslowwalk", &GET_VARIABLE( g_variables.m_mv_slow_walk_speed, float ), 1.f, 100.f, "%.0f",
						                    ImGuiSliderFlags_AlwaysClamp );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "distance calculator", &GET_VARIABLE( g_variables.m_dist_calc, bool ) );
			if ( GET_VARIABLE( g_variables.m_dist_calc, bool ) ) {
				ImGui::OptionPopup(
					"distance calculator settings",
					[ & ]( ) {
						ImGui::Label( "point key" );
						ImGui::Keybind( "distance calculator key", &GET_VARIABLE( g_variables.m_dist_calc_key, key_bind_t ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "pixel finder", &GET_VARIABLE( g_variables.m_pixel_finder, bool ) );
			if ( GET_VARIABLE( g_variables.m_pixel_finder, bool ) ) {
				ImGui::OptionPopup(
					"pixel finder settings",
					[ & ]( ) {
						ImGui::Label( "scan key" );
						ImGui::Keybind( "pixel finder key", &GET_VARIABLE( g_variables.m_pixel_finder_key, key_bind_t ) );
						ImGui::Checkbox( "texturebugs", &GET_VARIABLE( g_variables.m_pixel_finder_texturebugs, bool ) );
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##pixel finder texturebug color", &GET_VARIABLE( g_variables.m_pixel_finder_texturebugs_color, c_color ), color_picker_alpha_flags );
						ImGui::Checkbox( "bounces", &GET_VARIABLE( g_variables.m_pixel_finder_bounces, bool ) );
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##pixel finder bounce color", &GET_VARIABLE( g_variables.m_pixel_finder_bounces_color, c_color ), color_picker_alpha_flags );
						ImGui::Checkbox( "headsurfs", &GET_VARIABLE( g_variables.m_pixel_finder_headsurfs, bool ) );
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##pixel finder headsurf color", &GET_VARIABLE( g_variables.m_pixel_finder_headsurfs_color, c_color ), color_picker_alpha_flags );
						ImGui::Checkbox( "draw length", &GET_VARIABLE( g_variables.m_pixel_finder_length, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "practice window", &GET_VARIABLE( g_variables.m_practice_window, bool ) );
			if ( GET_VARIABLE( g_variables.m_practice_window, bool ) ) {
				ImGui::OptionPopup(
					"practice window settings",
					[ & ]( ) {
						ImGui::Label( "practice checkpoint key" );
						ImGui::Keybind( "practice cp key", &GET_VARIABLE( g_variables.m_practice_cp_key, key_bind_t ) );
						ImGui::Label( "practice teleport key" );
						ImGui::Keybind( "practice tp key", &GET_VARIABLE( g_variables.m_practice_tp_key, key_bind_t ) );
						ImGui::Checkbox( "show window", &GET_VARIABLE( g_variables.m_practice_window_show, bool ) );
						ImGui::Checkbox( "sourcemod commands", &GET_VARIABLE( g_variables.m_practice_sourcemod, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "jumpstats", &GET_VARIABLE( g_variables.m_jump_stats, bool ) );
			if ( GET_VARIABLE( g_variables.m_jump_stats, bool ) ) {
				ImGui::OptionPopup(
					"jumpstats settings",
					[ & ]( ) {
						ImGui::Checkbox( "show fails##jumpstats", &GET_VARIABLE( g_variables.m_jump_stats_show_fails, bool ) );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "hide sourcemod", &GET_VARIABLE( g_variables.m_hide_sourcemod, bool ) );
		}
		menu_group_end( );

		menu_columns_end( );
		break;
	}
	case 1: {
		menu_columns_begin( );

		if ( menu_group_begin( "indicators" ) ) {
			ImGui::Checkbox( "velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator, bool ) );
			if ( GET_VARIABLE( g_variables.m_velocity_indicator, bool ) ) {
				ImGui::OptionPopup(
					"velocity indicator settings",
					[ & ]( ) {
						ImGui::Combo( "style##velocity indicator style", &GET_VARIABLE( g_variables.m_velocity_indicator_style, int ),
						              k_indicator_style_names );

						if ( const int st = GET_VARIABLE( g_variables.m_velocity_indicator_style, int ); st == indicator_style_smooth || st == indicator_style_kamibebra ) {
							ImGui::Combo( "comes from##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_smooth_origin, int ),
							              k_smooth_origin_names );
							/* kamibebra auto = fades in place, no direction */
							if ( const int o = GET_VARIABLE( g_variables.m_velocity_indicator_smooth_origin, int );
							     o != smooth_origin_center && ( st == indicator_style_smooth || o != smooth_origin_auto ) ) {
								ImGui::Checkbox( "drive by##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_smooth_drive_by, bool ) );
								/* random = pre speed rolls its own angle in +-max each show */
								ImGui::Checkbox( "random angle##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_smooth_random_angle, bool ) );
								if ( GET_VARIABLE( g_variables.m_velocity_indicator_smooth_random_angle, bool ) )
									ImGui::SliderFloat( "max angle##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_smooth_angle, float ), 0.f,
									                    90.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
								else
									ImGui::SliderFloat( "angle##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_smooth_angle, float ), -90.f,
									                    90.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
							}
						}

						if ( GET_VARIABLE( g_variables.m_velocity_indicator_style, int ) == indicator_style_kamidere )
							ImGui::ColorEdit4( "kami shadow color##velocity indicator", &GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ),
							                   color_picker_alpha_flags );

						if ( GET_VARIABLE( g_variables.m_velocity_indicator_custom_color, bool ) ) {
							ImGui::ColorEdit4( "velocity colors##velocity indicator color 1",
						                       &GET_VARIABLE( g_variables.m_velocity_indicator_color1, c_color ), color_picker_alpha_flags );

							ImGui::SameLine( );
							ImGui::ColorEdit4( "##velocity indicator color 2", &GET_VARIABLE( g_variables.m_velocity_indicator_color2, c_color ),
						                       color_picker_alpha_flags, 1 );
						} else {
							ImGui::ColorEdit4( "velocity colors##velocity indicator color 3",
						                       &GET_VARIABLE( g_variables.m_velocity_indicator_color3, c_color ), color_picker_alpha_flags );

							ImGui::SameLine( );
							ImGui::ColorEdit4( "##velocity indicator color 4", &GET_VARIABLE( g_variables.m_velocity_indicator_color4, c_color ),
						                       color_picker_alpha_flags, 1 );

							ImGui::SameLine( );
							ImGui::ColorEdit4( "##velocity indicator color 5", &GET_VARIABLE( g_variables.m_velocity_indicator_color5, c_color ),
						                       color_picker_alpha_flags, 2 );
						}

						ImGui::Checkbox( "show pre speed##velocity indicator",
					                     &GET_VARIABLE( g_variables.m_velocity_indicator_show_pre_speed, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_indicator_show_pre_speed, bool ) ) {
							ImGui::Combo( "pre speed position##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_pre_layout, int ),
							              k_pre_layout_names );
							ImGui::SliderFloat( "pre speed scale##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_pre_scale, float ), 0.25f,
							                    2.f, "%.2fx" );
							if ( GET_VARIABLE( g_variables.m_velocity_indicator_pre_layout, int ) == pre_layout_right )
								ImGui::Combo( "pre speed align##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_pre_align, int ),
								              k_pre_align_names );
						}

						ImGui::Checkbox( "fade alpha##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_fade_alpha, bool ) );

						ImGui::Checkbox( "custom color##velocity indicator",
					                     &GET_VARIABLE( g_variables.m_velocity_indicator_custom_color, bool ) );

						ImGui::Checkbox( "shadow##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_indicator_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_shadow_blur, float ), 0.f,
							                    20.f, "%.1f" );
							if ( GET_VARIABLE( g_variables.m_velocity_indicator_style, int ) != indicator_style_kamidere )
								ImGui::ColorEdit4( "shadow color##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_shadow_color, c_color ),
								                   color_picker_alpha_flags );
							ImGui::SliderInt( "shadow x##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_indicator_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_outline_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_outline_px, int ), 1, 5,
							                  "%d px" );
						}

						ImGui::SliderFloat( "scale##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_scale, float ), k_indicator_scale_min, 3.f, "%.2fx" );

						ImGui::SliderInt( "position##velocity indicator", &GET_VARIABLE( g_variables.m_velocity_indicator_padding, int ), 30,
					                      g_ctx.m_height );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator, bool ) );
			if ( GET_VARIABLE( g_variables.m_stamina_indicator, bool ) ) {
				ImGui::OptionPopup(
					"stamina indicator settings",
					[ & ]( ) {
						ImGui::Combo( "style##stamina indicator style", &GET_VARIABLE( g_variables.m_stamina_indicator_style, int ),
						              k_indicator_style_names );

						if ( const int st = GET_VARIABLE( g_variables.m_stamina_indicator_style, int ); st == indicator_style_smooth || st == indicator_style_kamibebra ) {
							ImGui::Combo( "comes from##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_smooth_origin, int ),
							              k_smooth_origin_names );
							if ( const int o = GET_VARIABLE( g_variables.m_stamina_indicator_smooth_origin, int );
							     o != smooth_origin_center && ( st == indicator_style_smooth || o != smooth_origin_auto ) ) {
								ImGui::Checkbox( "drive by##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_smooth_drive_by, bool ) );
								ImGui::SliderFloat( "angle##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_smooth_angle, float ), -90.f, 90.f,
								                    "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
							}
						}

						if ( GET_VARIABLE( g_variables.m_stamina_indicator_style, int ) == indicator_style_kamidere )
							ImGui::ColorEdit4( "kami shadow color##stamina indicator", &GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ),
							                   color_picker_alpha_flags );

						ImGui::ColorEdit4( "stamina colors##stamina indicator color 1",
					                       &GET_VARIABLE( g_variables.m_stamina_indicator_color1, c_color ), color_picker_alpha_flags );

						ImGui::SameLine( );
						ImGui::ColorEdit4( "##stamina indicator color 2", &GET_VARIABLE( g_variables.m_stamina_indicator_color2, c_color ),
					                       color_picker_alpha_flags, 1 );

						ImGui::Checkbox( "show pre speed##stamina indicator",
					                     &GET_VARIABLE( g_variables.m_stamina_indicator_show_pre_speed, bool ) );
						if ( GET_VARIABLE( g_variables.m_stamina_indicator_show_pre_speed, bool ) ) {
							ImGui::Combo( "pre speed position##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_pre_layout, int ),
							              k_pre_layout_names );
							ImGui::SliderFloat( "pre speed scale##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_pre_scale, float ), 0.25f,
							                    2.f, "%.2fx" );
							if ( GET_VARIABLE( g_variables.m_stamina_indicator_pre_layout, int ) == pre_layout_right )
								ImGui::Combo( "pre speed align##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_pre_align, int ),
								              k_pre_align_names );
						}

						ImGui::Checkbox( "fade alpha##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_fade_alpha, bool ) );

						ImGui::Checkbox( "shadow##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_stamina_indicator_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_shadow_blur, float ), 0.f,
							                    20.f, "%.1f" );
							if ( GET_VARIABLE( g_variables.m_stamina_indicator_style, int ) != indicator_style_kamidere )
								ImGui::ColorEdit4( "shadow color##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_shadow_color, c_color ),
								                   color_picker_alpha_flags );
							ImGui::SliderInt( "shadow x##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_stamina_indicator_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_outline_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_outline_px, int ), 1, 5,
							                  "%d px" );
						}

						ImGui::SliderFloat( "scale##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_scale, float ), k_indicator_scale_min, 3.f, "%.2fx" );

						ImGui::SliderInt( "position##stamina indicator", &GET_VARIABLE( g_variables.m_stamina_indicator_padding, int ), 30,
					                      g_ctx.m_height );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph, bool ) );
			if ( GET_VARIABLE( g_variables.m_velocity_graph, bool ) ) {
				ImGui::OptionPopup(
					"velocity graph settings",
					[ & ]( ) {
						ImGui::ColorEdit4( "line color##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_color, c_color ), color_picker_alpha_flags );
						ImGui::SliderFloat( "thickness##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_thickness, float ), 0.5f, 6.f, "%.1f" );
						ImGui::SliderInt( "smoothing##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_smooth, int ), 0, 32,
						                  GET_VARIABLE( g_variables.m_velocity_graph_smooth, int ) <= 0 ? "off" : "%d ticks" );

						ImGui::Checkbox( "gain colors##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_gain_colors, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_graph_gain_colors, bool ) ) {
							ImGui::ColorEdit4( "gain / loss##velocity graph gain", &GET_VARIABLE( g_variables.m_velocity_graph_color_gain, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SameLine( );
							ImGui::ColorEdit4( "##velocity graph loss", &GET_VARIABLE( g_variables.m_velocity_graph_color_loss, c_color ), color_picker_alpha_flags,
							                   1 );
						}

						ImGui::Checkbox( "fill##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_fill, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_graph_fill, bool ) ) {
							ImGui::ColorEdit4( "fill color##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_fill_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::Checkbox( "height gradient##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_fill_height, bool ) );
						}

						ImGui::Checkbox( "fade sides##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_fade_sides, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_graph_fade_sides, bool ) )
							ImGui::SliderFloat( "fade width##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_fade, float ), 0.01f, 0.5f, "%.2f" );

						ImGui::Checkbox( "jump speeds##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_jump_speeds, bool ) );
						if ( GET_VARIABLE( g_variables.m_velocity_graph_jump_speeds, bool ) ) {
							ImGui::ColorEdit4( "text color##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_text_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::Checkbox( "text shadow##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_text_shadow, bool ) );
							ImGui::SliderFloat( "text scale##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_text_scale, float ), k_indicator_scale_min,
							                    3.f, "%.2fx" );
						}

						ImGui::SliderInt( "length##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_length, int ), 16, 1024 );
						ImGui::SliderFloat( "max speed##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_max, float ), 0.f, 1000.f,
						                    GET_VARIABLE( g_variables.m_velocity_graph_max, float ) <= 0.f ? "auto" : "%.0f" );
						ImGui::SliderInt( "width##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_width, int ), 50, g_ctx.m_width );
						ImGui::SliderInt( "height##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_height, int ), 10, 400 );
						ImGui::SliderInt( "offset x##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_offset_x, int ), -g_ctx.m_width / 2,
						                  g_ctx.m_width / 2 );
						ImGui::SliderInt( "position##velocity graph", &GET_VARIABLE( g_variables.m_velocity_graph_position, int ), 0, g_ctx.m_height );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "jump units indicator", &GET_VARIABLE( g_variables.m_units_indicator, bool ) );
			if ( GET_VARIABLE( g_variables.m_units_indicator, bool ) ) {
				ImGui::OptionPopup(
					"jump units settings",
					[ & ]( ) {
						ImGui::Combo( "style##units indicator style", &GET_VARIABLE( g_variables.m_units_indicator_style, int ), k_indicator_style_names );

						if ( const int st = GET_VARIABLE( g_variables.m_units_indicator_style, int ); st == indicator_style_smooth || st == indicator_style_kamibebra ) {
							ImGui::Combo( "comes from##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_smooth_origin, int ), k_smooth_origin_names );
							if ( const int o = GET_VARIABLE( g_variables.m_units_indicator_smooth_origin, int );
							     o != smooth_origin_center && ( st == indicator_style_smooth || o != smooth_origin_auto ) ) {
								ImGui::Checkbox( "drive by##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_smooth_drive_by, bool ) );
								ImGui::Checkbox( "random angle##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_smooth_random_angle, bool ) );
								if ( GET_VARIABLE( g_variables.m_units_indicator_smooth_random_angle, bool ) )
									ImGui::SliderFloat( "max angle##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_smooth_angle, float ), 0.f, 90.f,
									                    "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
								else
									ImGui::SliderFloat( "angle##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_smooth_angle, float ), -90.f, 90.f,
									                    "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
							}
						}

						if ( GET_VARIABLE( g_variables.m_units_indicator_style, int ) == indicator_style_kamidere )
							ImGui::ColorEdit4( "kami shadow color##units indicator", &GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ),
							                   color_picker_alpha_flags );

						ImGui::Checkbox( "include vertical##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_vertical, bool ) );
						ImGui::ColorEdit4( "color##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_color, c_color ), color_picker_alpha_flags );
						ImGui::Checkbox( "shadow##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_units_indicator_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_shadow_blur, float ), 0.f, 20.f, "%.1f" );
							if ( GET_VARIABLE( g_variables.m_units_indicator_style, int ) != indicator_style_kamidere )
								ImGui::ColorEdit4( "shadow color##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_shadow_color, c_color ),
								                   color_picker_alpha_flags );
							ImGui::SliderInt( "shadow x##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_units_indicator_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_outline_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_outline_px, int ), 1, 5, "%d px" );
						}
						ImGui::SliderFloat( "stay time##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_stay, float ), 0.5f, 10.f, "%.1f s" );
						ImGui::SliderFloat( "scale##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_scale, float ), k_indicator_scale_min, 3.f, "%.2fx" );
						ImGui::SliderInt( "position##units indicator", &GET_VARIABLE( g_variables.m_units_indicator_padding, int ), 0, g_ctx.m_height );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "shot stamina indicator", &GET_VARIABLE( g_variables.m_shot_stamina_indicator, bool ) );
			if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator, bool ) ) {
				ImGui::OptionPopup(
					"shot stamina settings",
					[ & ]( ) {
						ImGui::Combo( "style##shot stamina style", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_style, int ), k_indicator_style_names );

						if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_style, int ) == indicator_style_smooth ) {
							ImGui::Combo( "comes from##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_origin, int ), k_smooth_origin_names );
							if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_origin, int ) != smooth_origin_center ) {
								ImGui::Checkbox( "drive by##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_drive_by, bool ) );
								ImGui::SliderFloat( "angle##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_smooth_angle, float ), -90.f, 90.f, "%.0f deg",
								                    ImGuiSliderFlags_AlwaysClamp );
							}
						}

						if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_style, int ) == indicator_style_kamidere )
							ImGui::ColorEdit4( "kami shadow color##shot stamina", &GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ),
							                   color_picker_alpha_flags );

						ImGui::Combo( "gradient##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_gradient, int ), k_shot_stamina_gradient_names );
						const bool grad = GET_VARIABLE( g_variables.m_shot_stamina_indicator_gradient, int ) != 0;
						ImGui::ColorEdit4( grad ? "start color##shot stamina" : "color##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_color, c_color ),
						                   color_picker_alpha_flags );
						if ( grad )
							ImGui::ColorEdit4( "end color##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_color2, c_color ), color_picker_alpha_flags );
						ImGui::ColorEdit4( "background##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_bg_color, c_color ), color_picker_alpha_flags );
						ImGui::Checkbox( "shadow##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_blur, float ), 0.f, 20.f, "%.1f" );
							if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_style, int ) != indicator_style_kamidere )
								ImGui::ColorEdit4( "shadow color##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_color, c_color ),
								                   color_picker_alpha_flags );
							ImGui::SliderInt( "shadow x##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_shot_stamina_indicator_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_outline_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_outline_px, int ), 1, 5, "%d px" );
						}
						ImGui::SliderInt( "width##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_width, int ), 10, 600, "%d px" );
						ImGui::SliderInt( "height##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_height, int ), 1, 40, "%d px" );
						ImGui::SliderInt( "rounding##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_rounding, int ), 0, 20,
						                  GET_VARIABLE( g_variables.m_shot_stamina_indicator_rounding, int ) == 0 ? "auto" : "%d px" );
						ImGui::SliderInt( "position##shot stamina", &GET_VARIABLE( g_variables.m_shot_stamina_indicator_padding, int ), 0, g_ctx.m_height );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_enable, bool ) );
			if ( GET_VARIABLE( g_variables.m_key_indicators_enable, bool ) ) {
				const bool label_column = GET_VARIABLE( g_variables.m_key_indicators_custom_labels, bool );
				ImGui::OptionPopup(
					"keybind indicator settings",
					[ & ]( ) {
						/* popup = AlwaysAutoResize -> default table sizing is FixedFit, force stretch */
						if ( label_column ) {
							if ( !ImGui::BeginTable( "##keybind indicator columns", 2, ImGuiTableFlags_SizingStretchSame ) )
								return;
							ImGui::TableNextColumn( );
						}

						ImGui::Combo( "style##keybind indicator style", &GET_VARIABLE( g_variables.m_key_indicators_style, int ),
						              k_indicator_style_names );

						if ( const int st = GET_VARIABLE( g_variables.m_key_indicators_style, int ); st == indicator_style_smooth || st == indicator_style_kamibebra ) {
							ImGui::Combo( "comes from##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_smooth_origin, int ),
							              k_smooth_origin_names );
							if ( GET_VARIABLE( g_variables.m_key_indicators_smooth_origin, int ) != smooth_origin_center ) {
								ImGui::Checkbox( "drive by##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_smooth_drive_by, bool ) );
								/* random = each tag rolls its own angle in +-max on turn on */
								ImGui::Checkbox( "random angle##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_smooth_random_angle, bool ) );
								if ( GET_VARIABLE( g_variables.m_key_indicators_smooth_random_angle, bool ) )
									ImGui::SliderFloat( "max angle##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_smooth_angle, float ), 0.f,
									                    90.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
								else
									ImGui::SliderFloat( "angle##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_smooth_angle, float ), -90.f,
									                    90.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp );
							}
						}

						if ( GET_VARIABLE( g_variables.m_key_indicators_style, int ) == indicator_style_static )
							ImGui::SliderFloat( "fade in##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_static_fade, float ), 0.f, 1.f,
							                    "%.2f s" );

						if ( GET_VARIABLE( g_variables.m_key_indicators_style, int ) == indicator_style_kamidere )
							ImGui::ColorEdit4( "kami shadow color##keybind indicator", &GET_VARIABLE( g_variables.m_indicator_kami_shadow_color, c_color ),
							                   color_picker_alpha_flags );

						const bool kamibebra_keys = GET_VARIABLE( g_variables.m_key_indicators_style, int ) == indicator_style_kamibebra;
						if ( kamibebra_keys )
							ImGui::ColorEdit4( "detect accent##keybind indicator", &GET_VARIABLE( g_variables.m_indicator_kamibebra_accent, c_color ),
							                   color_picker_alpha_flags );

						ImGui::ColorEdit4( "keybind colors##keybind color", &GET_VARIABLE( g_variables.m_key_color, c_color ),
					                       color_picker_alpha_flags );

						ImGui::SameLine( );
						ImGui::ColorEdit4( "##keybind success color", &GET_VARIABLE( g_variables.m_key_color_success, c_color ),
					                       color_picker_alpha_flags, 1 );

						ImGui::ColorEdit4( "in prediction color##keybind predict color", &GET_VARIABLE( g_variables.m_key_color_predict, c_color ),
						                   color_picker_alpha_flags );

						ImGui::Checkbox( "horizontal layout", &GET_VARIABLE( g_variables.m_key_indicators_horizontal, bool ) );

						ImGui::SliderInt( "spacing##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_spacing, int ), -10, 40, "%d px" );

						ImGui::Checkbox( "shadow##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_indicators_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_shadow_blur, float ), 0.f, 20.f,
							                    "%.1f" );

							if ( GET_VARIABLE( g_variables.m_key_indicators_style, int ) != indicator_style_kamidere )
								ImGui::ColorEdit4( "shadow color##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_shadow_color, c_color ),
								                   color_picker_alpha_flags );

							ImGui::Checkbox( "detect on shadow", &GET_VARIABLE( g_variables.m_key_indicators_shadow_detect, bool ) );
							ImGui::SliderInt( "shadow x##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_indicators_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_outline_color, c_color ),
							                   color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_outline_px, int ), 1, 5,
							                  "%d px" );
						}

						ImGui::SliderFloat( "scale##keybind indicators", &GET_VARIABLE( g_variables.m_key_indicators_scale, float ), k_indicator_scale_min, 3.f, "%.2fx" );

						ImGui::Checkbox( "detection particles", &GET_VARIABLE( g_variables.m_key_indicators_particles, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_indicators_particles, bool ) ) {
							ImGui::Combo( "shape##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_shape, int ), n_particle_shape::k_names );
							ImGui::Checkbox( "random colors##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_random, bool ) );
							if ( !GET_VARIABLE( g_variables.m_key_indicators_particle_random, bool ) )
								ImGui::ColorEdit4( "particle color##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_color, c_color ),
								                   color_picker_alpha_flags );
							ImGui::SliderInt( "amount##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_amount, int ), 1, 60 );
							ImGui::SliderFloat( "size##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_size, float ), 1.f, 12.f, "%.1f" );
							ImGui::SliderFloat( "speed##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_speed, float ), 10.f, 600.f, "%.0f" );
							ImGui::SliderFloat( "gravity##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_gravity, float ), -300.f, 800.f,
							                    "%.0f" );
							ImGui::SliderFloat( "life##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_life, float ), 0.2f, 3.f, "%.1f s" );
							ImGui::SliderFloat( "cooldown##key particles", &GET_VARIABLE( g_variables.m_key_indicators_particle_cooldown, float ), 0.f, 2.f,
							                    "%.2f s" );
						}

						ImGui::Checkbox( "detection glow", &GET_VARIABLE( g_variables.m_key_indicators_glow, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_indicators_glow, bool ) ) {
							ImGui::ColorEdit4( "glow color##key glow", &GET_VARIABLE( g_variables.m_key_indicators_glow_color, c_color ), color_picker_alpha_flags );
							ImGui::SliderFloat( "blur##key glow", &GET_VARIABLE( g_variables.m_key_indicators_glow_blur, float ), 2.f, 30.f, "%.1f" );
							ImGui::SliderInt( "strength##key glow", &GET_VARIABLE( g_variables.m_key_indicators_glow_strength, int ), 1, 4 );
							ImGui::SliderFloat( "life##key glow", &GET_VARIABLE( g_variables.m_key_indicators_glow_life, float ), 0.1f, 3.f, "%.1f s" );
						}

						ImGui::SliderInt( "position##sub indicators", &GET_VARIABLE( g_variables.m_key_indicators_position, int ), 30,
					                      g_ctx.m_height );

						/* only lamps of live features; config indices stay e_keybind_indicators */
						static const std::vector< const char* > key_names = { "edgebug", "edge skip", "pixelsurf", "edgejump", "longjump", "minijump", "jumpbug",
						                                                      "texturebug", "headsurf", "risebug", "bounce", "auto bounce", "surf glue", "corner stuck", "air strafe", "fast ladder", "fireman", "ladder glide" };
						static const std::vector< int > key_map = { key_eb, key_es, key_ps, key_ej, key_lj, key_mj, key_jb, key_tb, key_hs, key_rb, key_bounce, key_ab, key_sg, key_cs, key_st, key_fl, key_fr, key_lg };
						auto& key_items = GET_VARIABLE( g_variables.m_key_indicators, std::vector< bool > );
						std::vector< bool > key_shown;
						for ( const int index : key_map )
							key_shown.push_back( index < static_cast< int >( key_items.size( ) ) && key_items[ index ] );
						if ( ImGui::MultiCombo( "displayed keybinds", key_shown, key_names, static_cast< int >( key_shown.size( ) ) ) )
							for ( std::size_t i = 0; i < key_map.size( ); i++ )
								if ( key_map[ i ] < static_cast< int >( key_items.size( ) ) )
									key_items[ key_map[ i ] ] = key_shown[ i ];

						/* per-bind label override; empty = stock label (hint). buffer 16 = 15 chars keeps the
						   string in MSVC's SSO buffer, so paint_traverse copying mid-edit never hits freed heap */
						ImGui::Checkbox( "custom labels", &GET_VARIABLE( g_variables.m_key_indicators_custom_labels, bool ) );
						if ( label_column && GET_VARIABLE( g_variables.m_key_indicators_custom_labels, bool ) ) {
							ImGui::TableNextColumn( );

							auto&       labels                    = GET_VARIABLE( g_variables.m_key_indicators_labels, std::vector< std::string > );
							static char buffers[ label_max ][ 16 ] = { };

							float name_width = 0.f;
							for ( int i = 0; i < label_max; i++ )
								name_width = ImMax( name_width, ImGui::CalcTextSize( k_keybind_labels[ i ][ 0 ] ).x );
							name_width += 8.f;

							for ( int i = 0; i < label_max && i < static_cast< int >( labels.size( ) ); i++ ) {
								if ( i != label_eb && i != label_es && i != label_ps && i != label_ej && i != label_lj && i != label_mj && i != label_jb && i != label_tb &&
								     i != label_hs && i != label_rb && i != label_bounce && i != label_ab && i != label_sg && i != label_cs && i != label_as && i != label_fl && i != label_fr && i != label_lg )
									continue;
								ImGui::PushID( i );
								ImGui::SetCursorPosY( ImGui::GetCursorPosY( ) - 7.f - ( i > 0 ? ImGui::GetStyle( ).ItemSpacing.y : 0.f ) );
								ImGui::SetCursorPosX( ImGui::GetCursorPosX( ) + name_width );
								text_buffer_sync( "##label", labels[ i ], buffers[ i ], sizeof( buffers[ i ] ), k_keybind_labels[ i ][ 1 ] );
								const ImVec2 box = ImGui::GetItemRectMin( );
								ImGui::GetWindowDrawList( )->AddText( ImVec2( box.x - name_width, box.y + ( 17.f - ImGui::GetFontSize( ) ) * 0.5f ),
								                                      ImGui::GetColorU32( ImGuiCol_Text ), k_keybind_labels[ i ][ 0 ] );
								ImGui::PopID( );
							}
						}

						if ( label_column )
							ImGui::EndTable( );
					},
					ImVec2( label_column ? 440.f : 220.f, -1.f ) );
			}

			ImGui::Checkbox( "keystroke indicators", &GET_VARIABLE( g_variables.m_key_press_indicator, bool ) );
			if ( GET_VARIABLE( g_variables.m_key_press_indicator, bool ) ) {
				ImGui::OptionPopup(
					"keystroke indicator settings",
					[ & ]( ) {
						ImGui::Combo( "layout##key press", &GET_VARIABLE( g_variables.m_key_press_layout, int ),
						              "clarity (a w d / c s j)\0keyboard (c w j / a s d)\0" );

						ImGui::Combo( "released##key press", &GET_VARIABLE( g_variables.m_key_press_released, int ), "underscore\0dim letter\0hidden\0" );

						ImGui::ColorEdit4( "key colors##key press color", &GET_VARIABLE( g_variables.m_key_press_color, c_color ), color_picker_alpha_flags );

						ImGui::SameLine( );
						ImGui::ColorEdit4( "##key press released color", &GET_VARIABLE( g_variables.m_key_press_color_released, c_color ),
						                   color_picker_alpha_flags, 1 );

						ImGui::Checkbox( "duck / jump##key press", &GET_VARIABLE( g_variables.m_key_press_duck_jump, bool ) );
						ImGui::Checkbox( "mouse direction##key press", &GET_VARIABLE( g_variables.m_key_press_mouse, bool ) );

						ImGui::Checkbox( "shadow##key press", &GET_VARIABLE( g_variables.m_key_press_shadow, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_press_shadow, bool ) ) {
							ImGui::SliderFloat( "shadow blur##key press", &GET_VARIABLE( g_variables.m_key_press_shadow_blur, float ), 0.f, 20.f, "%.1f" );
							ImGui::SliderInt( "shadow x##key press", &GET_VARIABLE( g_variables.m_key_press_shadow_x, int ), -10, 10, "%d px" );
							ImGui::SliderInt( "shadow y##key press", &GET_VARIABLE( g_variables.m_key_press_shadow_y, int ), -10, 10, "%d px" );
						}

						ImGui::Checkbox( "outline##key press", &GET_VARIABLE( g_variables.m_key_press_outline, bool ) );
						if ( GET_VARIABLE( g_variables.m_key_press_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##key press", &GET_VARIABLE( g_variables.m_key_press_outline_color, c_color ), color_picker_alpha_flags );
							ImGui::SliderInt( "outline thickness##key press", &GET_VARIABLE( g_variables.m_key_press_outline_px, int ), 1, 5, "%d px" );
						}

						ImGui::SliderFloat( "fade##key press", &GET_VARIABLE( g_variables.m_key_press_fade, float ), 0.f, 0.3f, "%.2f s" );

						ImGui::SliderInt( "key gap##key press", &GET_VARIABLE( g_variables.m_key_press_gap_x, int ), 0, 60 );
						ImGui::SliderInt( "row gap##key press", &GET_VARIABLE( g_variables.m_key_press_gap_y, int ), -10, 60 );

						ImGui::SliderFloat( "scale##key press", &GET_VARIABLE( g_variables.m_key_press_scale, float ), k_indicator_scale_min, 3.f, "%.2fx" );

						ImGui::SliderInt( "position##key press", &GET_VARIABLE( g_variables.m_key_press_position, int ), 30,
						                  static_cast< int >( g_ctx.m_height ) );
						ImGui::SliderInt( "x offset##key press", &GET_VARIABLE( g_variables.m_key_press_offset_x, int ),
						                  -static_cast< int >( g_ctx.m_width / 2.f ), static_cast< int >( g_ctx.m_width / 2.f ) );
					},
					ImVec2( 220.f, -1.f ) );
			}
		}
		menu_group_end( );

		menu_columns_next( );

		if ( menu_group_begin( "detections" ) ) {
			/* chat detections: label list order must match e_detection_types */
			ImGui::Checkbox( "detections", &GET_VARIABLE( g_variables.m_detections, bool ) );
			if ( GET_VARIABLE( g_variables.m_detections, bool ) ) {
				ImGui::OptionPopup(
					"detection settings",
					[ & ]( ) {
						/* configs saved before a type was added load a shorter list */
						if ( auto& types = GET_VARIABLE( g_variables.m_detection_types, std::vector< bool > ); types.size( ) < detect_max )
							types.resize( detect_max, false );
						ImGui::MultiCombo( "detections", GET_VARIABLE( g_variables.m_detection_types, std::vector< bool > ),
					                       { "edgebug", "texturebug", "surf glue", "pixelsurf", "headsurf", "risebug", "bounce", "corner stuck" },
					                       GET_VARIABLE( g_variables.m_detection_types, std::vector< bool > ).size( ) );
						ImGui::Checkbox( "stack edgebugs##detstack", &GET_VARIABLE( g_variables.m_detection_stack_eb, bool ) );

						auto&       label_var = GET_VARIABLE( g_variables.m_detection_label, std::string );
						static char label_buffer[ 64 ] = { };
						text_buffer_sync( "chat label##detlabel", label_var, label_buffer, sizeof( label_buffer ) );

						static char separator_buffer[ 32 ] = { };
						text_buffer_sync( "separator##detsep", GET_VARIABLE( g_variables.m_detection_separator, std::string ), separator_buffer,
						                  sizeof( separator_buffer ), " | " );
						ImGui::ColorEdit4( "separator color##detsepcol", &GET_VARIABLE( g_variables.m_detection_separator_color, c_color ),
						                   color_picker_no_alpha_flags );
						ImGui::ColorEdit4( "trick label color##detlabelcol", &GET_VARIABLE( g_variables.m_detection_label_color, c_color ),
						                   color_picker_no_alpha_flags );

						ImGui::Combo( "prefix##detprefixmode", &GET_VARIABLE( g_variables.m_detection_prefix_mode, int ), "off\0static\0random\0" );
						const int prefix_mode = GET_VARIABLE( g_variables.m_detection_prefix_mode, int );
						if ( prefix_mode != 0 )
							ImGui::ColorEdit4( "prefix color##detprefixcol", &GET_VARIABLE( g_variables.m_detection_prefix_color, c_color ),
							                   color_picker_no_alpha_flags );
						if ( prefix_mode == 1 ) {
							static char prefix_buffer[ 64 ] = { };
							text_buffer_sync( "prefix text##detprefix", GET_VARIABLE( g_variables.m_detection_prefix, std::string ), prefix_buffer,
							                  sizeof( prefix_buffer ), "nice" );
						} else if ( prefix_mode == 2 )
							name_entry_list( "##detprefixes", g_variables.m_detection_prefixes, g_variables.m_detection_prefixes_count, "+ add prefix" );
					},
					ImVec2( 220.f, -1.f ) );
			}
		}
		menu_group_end( );

		menu_columns_end( );
		break;
	}
	case 2: {
		auto& mr = g_movement_recorder;

		static bool first_list = true;
		if ( first_list ) {
			mr.refresh_clips( );
			first_list = false;
		}

		menu_columns_begin( );

		if ( menu_group_begin( "recorder" ) ) {
			ImGui::Checkbox( "movement recorder", &GET_VARIABLE( g_variables.m_movement_rec, bool ) );
			ImGui::Checkbox( "show route lines", &GET_VARIABLE( g_variables.m_movement_rec_show_line, bool ) );
			ImGui::Checkbox( "route lines near start", &GET_VARIABLE( g_variables.m_movement_rec_preview_line, bool ) );
			ImGui::Checkbox( "show recorder timer", &GET_VARIABLE( g_variables.m_movement_rec_render, bool ) );
			if ( GET_VARIABLE( g_variables.m_movement_rec_render, bool ) ) {
				ImGui::OptionPopup(
					"recorder timer settings",
					[ & ]( ) {
						ImGui::Combo( "position##recorder timer", &GET_VARIABLE( g_variables.m_movement_rec_position, int ),
						              "top left\0bottom left\0bottom right\0" );
					},
					ImVec2( 220.f, -1.f ) );
			}
			ImGui::Checkbox( "clipper", &GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) );
			if ( GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) ) {
				ImGui::Checkbox( "show clipper box", &GET_VARIABLE( g_variables.m_movement_rec_clipper_box, bool ) );
				ImGui::SliderFloat( "clip stop delay##recorder", &GET_VARIABLE( g_variables.m_movement_rec_clip_stop_delay, float ), 0.f, 2.f,
				                    GET_VARIABLE( g_variables.m_movement_rec_clip_stop_delay, float ) > 0.005f ? "%.2f s" : "instant" );
				ImGui::SliderFloat( "max clip length##recorder", &GET_VARIABLE( g_variables.m_movement_rec_clip_max, float ), 5.f, 300.f, "%.0f s" );
			}
			ImGui::Checkbox( "original playback viewangles", &GET_VARIABLE( g_variables.m_movement_rec_lockva, bool ) );
			ImGui::Combo( "playback yaw", &GET_VARIABLE( g_variables.m_movement_rec_yaw, int ), "original\0left\0right\0backwards\0spinning\0" );
			if ( GET_VARIABLE( g_variables.m_movement_rec_yaw, int ) != 0 ) {
				ImGui::Label( "fake viewangle" );
				ImGui::Keybind( "recorder fake view key", &GET_VARIABLE( g_variables.m_movement_rec_keyfakeview, key_bind_t ) );
				ImGui::SliderFloat( "fake view blend##recorder", &GET_VARIABLE( g_variables.m_movement_rec_fake_blend, float ), 0.f, 1.f,
				                    GET_VARIABLE( g_variables.m_movement_rec_fake_blend, float ) > 0.01f ? "%.2f s" : "off" );
			}
			if ( GET_VARIABLE( g_variables.m_movement_rec_yaw, int ) == 4 )
				ImGui::SliderFloat( "spin speed##recorder", &GET_VARIABLE( g_variables.m_movement_rec_spin_speed, float ), -1800.f, 1800.f, "%.0f deg/s" );
			ImGui::SliderFloat( "smooth start##recorder", &GET_VARIABLE( g_variables.m_movement_rec_smooth_start, float ), 0.f, 3.f,
			                    GET_VARIABLE( g_variables.m_movement_rec_smooth_start, float ) > 0.01f ? "%.2f s" : "off" );
			ImGui::SliderFloat( "smooth end##recorder", &GET_VARIABLE( g_variables.m_movement_rec_smooth_end, float ), 0.f, 3.f,
			                    GET_VARIABLE( g_variables.m_movement_rec_smooth_end, float ) > 0.01f ? "%.2f s" : "off" );
			ImGui::Checkbox( "lock while aiming to position", &GET_VARIABLE( g_variables.m_movement_rec_lockgoingtostart, bool ) );
			ImGui::Checkbox( "stop playback on movement", &GET_VARIABLE( g_variables.m_movement_rec_stop_on_move, bool ) );
			ImGui::Checkbox( "record after interrupt", &GET_VARIABLE( g_variables.m_movement_rec_take_over_rec, bool ) );
			ImGui::Checkbox( "force same weapons", &GET_VARIABLE( g_variables.m_movement_rec_force_weapon, bool ) );

			/* press actions: a style ( always on / toggle ) would fire them on every menu close */
			ImGui::Label( "start recording" );
			ImGui::Keybind( "recorder start rec key", &GET_VARIABLE( g_variables.m_movement_rec_keystartrecord, key_bind_t ), false );
			ImGui::Label( "stop recording" );
			ImGui::Keybind( "recorder stop rec key", &GET_VARIABLE( g_variables.m_movement_rec_keystoprecord, key_bind_t ), false );
			ImGui::Label( "save route" );
			ImGui::Keybind( "recorder save key", &GET_VARIABLE( g_variables.m_movement_rec_keysaveroute, key_bind_t ), false );
			ImGui::Label( "start playback" );
			ImGui::Keybind( "recorder start play key", &GET_VARIABLE( g_variables.m_movement_rec_keystartplay, key_bind_t ), false );
			ImGui::Label( "stop playback" );
			ImGui::Keybind( "recorder stop play key", &GET_VARIABLE( g_variables.m_movement_rec_keystopplay, key_bind_t ), false );
			ImGui::Label( "clear route" );
			ImGui::Keybind( "recorder clear key", &GET_VARIABLE( g_variables.m_movement_rec_keyclearrecord, key_bind_t ), false );
			if ( GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) ) {
				ImGui::Label( "save clip" );
				ImGui::Keybind( "recorder clip key", &GET_VARIABLE( g_variables.m_movement_rec_keyclip, key_bind_t ), false );
			}
		}
		menu_group_end( );

		if ( menu_group_begin( "actions" ) ) {
			using namespace n_movement_recorder;

			static constexpr std::pair< const char*, e_action > k_actions[ ] = {
				{ "start recording", action_start_rec }, { "stop recording", action_stop_rec }, { "save route", action_save },
				{ "start playback", action_start_play }, { "stop playback", action_stop_play }, { "clear route", action_clear },
				{ "save clip", action_clip },
			};

			ImGui::BeginDisabled( !GET_VARIABLE( g_variables.m_movement_rec, bool ) );
			for ( const auto& [ label, action ] : k_actions ) {
				if ( action == action_clip && !GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) )
					continue;
				if ( ImGui::Button( std::format( "{}##recorder action", label ).c_str( ), ImVec2( -1.f, 15.f ) ) )
					mr.request( action );
			}
			ImGui::EndDisabled( );
		}
		menu_group_end( );

		menu_columns_next( );

		if ( menu_group_begin( "routes" ) ) {
			std::scoped_lock lock( mr.m_clips_mutex );

			if ( mr.m_current_map.empty( ) )
				ImGui::TextDisabled( "join a map to see its routes" );
			else
				ImGui::TextDisabled( "%s   %d routes   server %d tick", mr.m_current_map.c_str( ), static_cast< int >( mr.m_clips.size( ) ),
				                     mr.server_tickrate( ) );

			if ( ImGui::BeginListBox( "##recorder routes", ImVec2( -1.f, 220.f ) ) ) {
				for ( std::size_t i = 0; i < mr.m_clips.size( ); ++i ) {
					const auto& clip      = mr.m_clips[ i ];
					const float seconds   = static_cast< float >( clip.frames.size( ) ) / static_cast< float >( std::max( clip.tickrate, 1 ) );
					const std::string row = std::format( "{}   {} ticks  {:.1f} s##route {}", clip.label( ), clip.frames.size( ), seconds, i );
					if ( ImGui::Selectable( row.c_str( ), mr.m_selected_clip == static_cast< int >( i ), ImGuiSelectableFlags_AllowDoubleClick ) ) {
						mr.m_selected_clip = static_cast< int >( i );
						if ( ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
							mr.open_clip_editor( i );
					}
				}
				ImGui::EndListBox( );
			}

			const bool has_selection = mr.m_selected_clip >= 0 && mr.m_selected_clip < static_cast< int >( mr.m_clips.size( ) );

			ImGui::BeginDisabled( !has_selection );
			if ( ImGui::Button( "edit route", ImVec2( -1.f, 15.f ) ) && has_selection )
				mr.open_clip_editor( static_cast< std::size_t >( mr.m_selected_clip ) );
			if ( ImGui::Button( "delete route", ImVec2( -1.f, 15.f ) ) && has_selection )
				mr.delete_clip( static_cast< std::size_t >( mr.m_selected_clip ) );
			ImGui::EndDisabled( );

			if ( ImGui::Button( "refresh routes", ImVec2( -1.f, 15.f ) ) )
				mr.refresh_clips( );
		}
		menu_group_end( );

		if ( GET_VARIABLE( g_variables.m_movement_rec_clipper, bool ) ) {
			if ( menu_group_begin( "clip buffer" ) ) {
				std::scoped_lock lock( mr.m_clips_mutex );

				ImGui::TextDisabled( mr.m_clip_active ? "clipping...   move, stop = clip" : "move from standing, stop = clip" );

				if ( ImGui::BeginListBox( "##recorder clip buffer", ImVec2( -1.f, 110.f ) ) ) {
					const float tick = static_cast< float >( std::max( mr.server_tickrate( ), 1 ) );
					for ( std::size_t i = 0; i < mr.m_clip_history.size( ); ++i ) {
						const auto& c         = mr.m_clip_history[ i ];
						const std::string row = std::format( "#{}   {:.1f} s   {} ticks{}{}##clip {}", i + 1, static_cast< float >( c.frames.size( ) ) / tick,
						                                     c.frames.size( ), c.rolled ? "   cut" : "", c.saved_as.empty( ) ? "" : "   saved", i );
						if ( ImGui::Selectable( row.c_str( ), mr.m_clip_selected == static_cast< int >( i ), ImGuiSelectableFlags_AllowDoubleClick ) ) {
							mr.m_clip_selected = static_cast< int >( i );
							if ( ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
								mr.save_buffered( i );
						}
					}
					ImGui::EndListBox( );
				}

				/* newest = same path as the key: a session in progress gets cut and saved */
				const bool picked = mr.m_clip_selected >= 0 && mr.m_clip_selected < static_cast< int >( mr.m_clip_history.size( ) );
				ImGui::BeginDisabled( mr.m_clip_history.empty( ) && !mr.m_clip_active );
				if ( ImGui::Button( picked ? "save picked clip" : "save newest clip", ImVec2( -1.f, 15.f ) ) ) {
					if ( picked )
						mr.save_buffered( static_cast< std::size_t >( mr.m_clip_selected ) );
					else
						mr.request( n_movement_recorder::action_clip );
				}
				if ( ImGui::Button( "clear clip buffer", ImVec2( -1.f, 15.f ) ) )
					mr.clear_clip_history( );
				ImGui::EndDisabled( );
			}
			menu_group_end( );
		}

		menu_columns_end( );
		break;
	}
	}
}
