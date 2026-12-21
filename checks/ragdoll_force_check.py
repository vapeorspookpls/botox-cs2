# ragdoll gravity: force must go in through the game's ragdoll builder ( 12-20: a frame stage write came after the body was built )
import pathlib, re, struct, sys

root = pathlib.Path(__file__).resolve().parent.parent
src = (root / "core/features/materials/materials.cpp").read_text(encoding="utf-8")

assert "ragdoll_frame" not in src, "late poll is back"
hook = re.search(r'CreateHook\( "BuildRagdoll", "client\.dll",\s*"([^"]+)"', src)
assert hook, "ragdoll builder not hooked"
assert 'o_build_ragdoll( pawn, bone, &pushed, "", headshot )' in src, "weapon name passed on: game swaps force length for a fixed one"

dll = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else
                   r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll")
data = dll.read_bytes()
wild = lambda sig: b"".join(b"." if b == "?" else re.escape(bytes([int(b, 16)])) for b in sig.split())
hits = [m.start() for m in re.finditer(wild(hook[1]), data, re.S)]
assert len(hits) == 1, f"builder pattern hits {len(hits)} times, cs2 update?"

# both network update readers load bone / force / name off the pawn, then call the builder ( same section, file delta = address delta )
loads = wild("F2 0F 10 83 ? ? ? ? 4C 8D 44 24 30 8B 93 ? ? ? ? 48 8B CB 89 44 24 38 0F B6 83 ? ? ? ? 88 44 24 20 F2 0F 11 44 24 30 E8")
calls = [m.end() for m in re.finditer(loads, data, re.S)]
good = [c for c in calls if c + 4 + struct.unpack_from("<i", data, c)[0] == hits[0]]
assert len(good) == 2, f"{len(good)} of 2 callers reach the builder"
print("ok")
