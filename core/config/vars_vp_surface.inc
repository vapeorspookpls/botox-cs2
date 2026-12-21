/* visual port 12-07 unit surface: ADD_VARIABLE lines only, appended inside n_variables::impl_t */
ADD_VARIABLE( bool, m_model_wetness, false );
ADD_VARIABLE( float, m_model_wetness_coverage, 4.f );
ADD_VARIABLE( float, m_model_wetness_speed, 1.f );
ADD_VARIABLE( bool, m_model_frosting, false );
ADD_VARIABLE( float, m_model_frosting_amount, 1.f );
ADD_VARIABLE( bool, m_world_wireframe, false );
ADD_VARIABLE( c_color, m_world_wireframe_color, c_color( 140, 204, 255, 217 ) );
