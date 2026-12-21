# map sun: ui scenes ( buy menu, mvp, intro ) own a light_environment too, only the player's world group is the map ( 12-20: first one was taken )
import pathlib

world = pathlib.Path(__file__).resolve().parent.parent / "core/features/world"
users = [p.name for p in world.glob("*.cpp") if '"C_LightEnvironmentEntity"' in p.read_text(encoding="utf-8")]
assert users == ["sun.cpp"], f"second sun finder: {users}"
src = (world / "sun.cpp").read_text(encoding="utf-8")
body = src[src.index("C_BaseEntity* n_world::find_map_sun("):src.index("void n_world::sun_update(")]
assert '"m_worldGroupId"' in src and "group == own" in body, "world group filter gone"
assert body.index("if ( map ) {") < body.index("return entity;"), "light returned without the group test"
assert "find_map_sun( g_light.m_index )" in (world / "vp_sky.cpp").read_text(encoding="utf-8"), "vp_sky not on the shared finder"
print("ok")
