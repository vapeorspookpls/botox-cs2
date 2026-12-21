# points hud: every trick cs2 detects must reach points_on_trick (12-20: port had no caller at all)
import pathlib, re

root = pathlib.Path(__file__).resolve().parent.parent
src = (root / "core/features/indicators/indicators.cpp").read_text(encoding="utf-8")
body = src[src.index("void run_detections("):]

# no cs2 detector for wall_climb / edge_surf
held = ["pixel_surf", "texture_bug", "surf_glue"]
missing = [t for t in ["edge_bug", "fireman", "jump_bug", "head_ceiling"]
           if not re.search(rf"points_on_trick\( e_points_trick::{t} \)", body)]
missing += [t for t in held if not re.search(rf"fresh_points\([^;{{]*e_points_trick::{t}, e_points_trick::{t}_ride \)", body)]
assert not missing, f"no points for: {missing}"
assert "JumpBugCommand == d.m_prev_cmd" in body, "jumpbug points would pay every bhop"
print("ok")
