# cuts the real style / font / pass code out of core/ for hud_styles_test.cpp
import re, sys
out = sys.argv[1] + '/'
rd = lambda p: open(p, encoding='utf-8').read()
def between(t, a, b):
    i = t.index(a); return t[i:t.index(b, i)]
s = rd('core/features/hud/spectator_list.cpp')
w = lambda n, t: open(out + n, 'w', encoding='utf-8').write(t)
w('styles_cut.inc',
  between(s, 'static std::string spectator_row_text(', '/* bots: flat team icon') +
  between(s, 'static void drag_placed_panel( const float panel_width, const float panel_height, int&', 'void n_misc::impl_t::draw_spectator_list_interwebz( )') +
  between(s, '/* ---- celerity / velocity / murky / nonagon ---- */', '/* ---- end celerity / velocity'))
r = rd('core/renderer/render.cpp')
w('fonts_cut.inc', between(r, '/* celerity fonts.cpp:', '\t}\n\n\t{\n\t\t/* fpsoverlay minesweeper'))
w('advances_cut.inc', between(r, 'static void fractional_advances(', 'static bool build_fonts('))
w('donor_font_cut.inc', between(r, '\tconst auto add_donor_font = ', '\tfonts[ e_font_names::font_name_lobotomy_13 ]'))
def strip(p, keep):
    t = re.sub(r'#include "\.\./[^\n]*\n', '', rd(p)); return t.replace('#include "fx.h"', keep)
w('fx_cut.cpp', strip('core/features/screen/fx.cpp', '#include "../core/features/screen/fx.h"'))
w('blur_cut.cpp', strip('core/features/screen/screen_blur.cpp', ''))
