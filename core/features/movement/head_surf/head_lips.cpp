#include "head_lips.h"
#include "hull_faces.h"
#include "../leg_surf/leg_surf_internal.h"
#include <cfloat>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "../../../cache/cache.h"
#include "../../world/map_geo/resource_runtime.h"
#include "../../world/map_geo/geometry_view.h"

using namespace TrickCore;
using namespace PhysicsMesh;
namespace mg = n_vp_mapgeo;

namespace
{
	using namespace HeadLips;

	constexpr float STAND_TOP = 72.f;
	constexpr float DUCK_TOP = 54.f;
	constexpr float HALF_WIDTH = 16.f;

	constexpr float COLLECT_FLAT = 512.f;       // how far along a wall its lips are read
	constexpr float COLLECT_UP = 320.f;
	constexpr float RECOLLECT = 256.f;          // moved this far: read again
	constexpr float TEST_REACH = 300.f;         // lips farther away than this are tried later
	constexpr float SCAN_REACH = 500.f;         // 256 found 1.5 % fewer of the places that hold in time (lab 12-16)
	constexpr float DRAW_ABOVE = 260.f;         // over the head
	constexpr size_t MAX_LIPS = 256;            // of one wall, lower and top edges each
	constexpr size_t MAX_WALLS = 256;           // a scan round is 128 traces: 96 threw walls out and read them again all the time (live 12-16)
	constexpr ULONGLONG WALL_LIFE = 6000;       // ms without seeing it
	constexpr size_t MAX_QUEUE = 1024;          // pieces waiting for a try
	constexpr int SAMPLES = 60;                 // traces of one try of a piece
	constexpr int SAMPLES_KNOWN = 90;           // of a lip that holds somewhere (lab 12-16: 0.8 % of its places first carry after 90, was 180)
	constexpr double TEST_BUDGET_MS = 0.25;     // a command (lab 12-15: twice the lips known of the old 0.5 ms that threw its tries away)

	// Props, pipes and beams are convex hulls (de_nuke: 5988 of them), not meshes: the trace's shape has no RnMesh_t, so their
	// faces come from the map file the map geometry runtime decodes. Their walls carry this instead of a mesh address.
	constexpr uintptr_t HULLS = ~uintptr_t(0);
	constexpr float HULL_RECOLLECT = 128.f;

	struct Wall
	{
		uintptr_t Mesh = 0;
		Vector3D Normal;                        // level
		double Face = 0.0;
		Vector3D Normal3;                       // the face's own (a wall: Normal; leaning back: z up to MAX_LEAN)
		double Plane = 0.0;                     // Normal3 . a point of it (a wall: Face)
		Vector3D Centre;                        // where it was read from
		float Flat = 0.f;                       // and how far along
		ULONGLONG Seen = 0;
		std::vector<Lip> Lips;
		size_t Tops = 0;                        // of Lips: top edges (AddLips counts them)
		uint64_t Key = 0;                       // hull walls: the plane
		uint64_t Parts = 0;                     // and which hull faces it was made of
	};

	struct HullPiece
	{
		uint64_t Key = 0;
		Wall Of;
	};

	struct Line
	{
		Vector3D From;
		Vector3D To;
		bool Ducked = false;                    // only with the duck held
	};

	struct Pending
	{
		float Distance = 0.f;
		int Wall = 0;
		int Lip = 0;
		int Piece = 0;
		bool Ducked = false;
	};

	// the piece the last cmd's time ran out in: its try goes on at Sample
	struct
	{
		uint64_t Lip = 0;                       // KeyOf
		int Piece = -1;
		bool Ducked = false;
		int Sample = 0;
		uint32_t Version = 0;                   // WallsVersion of that cmd
	} Trying;

	std::vector<Wall> Walls;
	uint32_t WallsVersion = 1;                  // another one: the indices of the queue are stale
	std::vector<Pending> Queue;                 // the nearest last
	uint32_t QueueVersion = 0;
	ULONGLONG QueueTime = 0;
	uint32_t ScanStep = 0;
	float GroundZ = 0.f;                        // and the feet
	Vector3D GroundAt;
	float HeadZ = 0.f;                          // the head where the player last stood
	bool HaveGround = false;
	ULONGLONG LogTime = 0;
	ULONGLONG LinesTime = 0;
	size_t LoggedCarrying = 0;

	SRWLOCK LinesLock = SRWLOCK_INIT;
	std::vector<Line> Drawn;

	struct HullShape
	{
		float Min[3], Max[3];
		double CentreX = 0.0, CentreY = 0.0;
		uint32_t Shape = 0;
		bool Read = false;
		std::vector<HullPiece> Pieces;          // its wall faces with level edges, read once
	};

	std::shared_ptr<const n_vp_mapgeo::Geometry> HullGeometry;   // kept alive while its shapes are indexed
	std::vector<HullShape> HullShapes;
	Vector3D HullAt;
	bool HullsRead = false;

	// What the tries of a lip gave, for when its wall is read again: hull walls are every 128 u, and each time every lip near them was
	// tried anew, so the tries never ended (live 12-15: 1.5-2 ms of every cmd, half of all the movement's time)
	struct Tried
	{
		uint64_t Since = 0;
		std::vector<uint8_t> Standing, Ducked, FloorStanding, FloorDucked;
	};
	std::unordered_map<uint64_t, Tried> Tries;
	constexpr uint64_t TRIES_LIFE = 30000;      // ms: a door or a player may have been in the way
	constexpr size_t MAX_TRIES = 20000;         // lips

	uint64_t KeyOf(const Lip& lip)
	{
		const float bits[10] = { lip.A.x, lip.A.y, lip.A.z, lip.B.x, lip.B.y, lip.Normal.x, lip.Normal.y, lip.Lean, lip.Top ? 1.f : 0.f, 0.f };
		uint64_t words[5], key = 0;
		std::memcpy(words, bits, sizeof(words));
		for (const uint64_t word : words)
		{
			key = (key ^ word) * 0x9E3779B97F4A7C15ull;
			key ^= key >> 32;
		}
		return key;
	}

	// before a wall's lips go
	void Keep(Wall& wall)
	{
		if (Tries.size() > MAX_TRIES)
			Tries.clear();
		for (Lip& lip : wall.Lips)
			if (lip.Since)
				Tries[KeyOf(lip)] = { lip.Since, std::move(lip.Standing), std::move(lip.Ducked), std::move(lip.FloorStanding), std::move(lip.FloorDucked) };
	}

	// the same lips read again
	void Recall(Wall& wall)
	{
		const uint64_t now = GetTickCount64();
		for (Lip& lip : wall.Lips)
		{
			const auto it = Tries.find(KeyOf(lip));
			if (it == Tries.end())
				continue;
			Tried& tried = it->second;
			if (now - tried.Since < TRIES_LIFE && tried.Standing.size() == lip.Standing.size() && tried.Ducked.size() == lip.Ducked.size())
			{
				lip.Since = tried.Since;
				lip.Standing = std::move(tried.Standing);
				lip.Ducked = std::move(tried.Ducked);
				lip.FloorStanding = std::move(tried.FloorStanding);
				lip.FloorDucked = std::move(tried.FloorDucked);
			}
			Tries.erase(it);
		}
	}

	// How far the lines go (the slider). No lines: nothing wants the far lips, the catches read those next to the player (lab 12-16:
	// as many near lips known at 100 as at 2000, for half the cost)
	float Distance()
	{
		return Variables::Misc::HeadSurfLines ? static_cast<float>(std::clamp(Variables::Misc::HeadSurfDistance, 100, 2000)) : 0.f;
	}

	// pixel surf lines: same wall scan, own toggle / slider (pixel surf feature + lines on)
	bool PixelWanted()
	{
		return Variables::Misc::PixelSurf && Variables::Misc::PixelSurfLines;
	}

	float PixelDistance()
	{
		return PixelWanted() ? static_cast<float>(std::clamp(Variables::Misc::PixelSurfDistance, 100, 2000)) : 0.f;
	}

	float ScanDistance()
	{
		return (std::max)(Distance(), PixelDistance());
	}

	float CollectFlat()
	{
		return (std::max)(COLLECT_FLAT, ScanDistance() + 160.f);
	}

	// the level lower edges of one triangle of the wall, and the top edges of a plain wall (face below, open above)
	void AddLips(Wall& wall, const Vector3D corners[3])
	{
		Vector3D normal = Cross(Sub(corners[1], corners[0]), Sub(corners[2], corners[0]));
		const float size = Length(normal);
		if (size < 0.001f)
			return;

		normal = Vector3D(normal.x / size, normal.y / size, normal.z / size);

		// A level wall plane through the lower edge of a face leaning back: what the hull's contact gives at that edge (the trace
		// meets the edge, not the face). A fall from a ledge reaches the lip before the scan turns to the face (de_nuke A clip).
		float edgeLean = 0.f;
		if (Dot(normal, wall.Normal3) < 0.999f)
		{
			const float flat = std::hypot(normal.x, normal.y);
			if (wall.Normal3.z != 0.f || !(normal.z > 0.01f && normal.z <= MAX_LEAN) || normal.x * wall.Normal.x + normal.y * wall.Normal.y < 0.999f * flat)
				return;
			edgeLean = normal.z / flat;
		}
		else
		{
			for (int i = 0; i < 3; ++i)
				if (std::fabs(static_cast<double>(wall.Normal3.x) * corners[i].x + static_cast<double>(wall.Normal3.y) * corners[i].y +
					static_cast<double>(wall.Normal3.z) * corners[i].z - wall.Plane) > 0.05)
					return;
		}

		for (int i = 0; i < 3; ++i)
		{
			const Vector3D& a = corners[i];
			const Vector3D& b = corners[(i + 1) % 3];
			const Vector3D& third = corners[(i + 2) % 3];
			const bool top = third.z < a.z - 0.05f && edgeLean == 0.f && wall.Normal3.z == 0.f;
			if (std::fabs(a.z - b.z) > 0.02f || !(third.z > a.z + 0.05f || top) || (top ? wall.Tops : wall.Lips.size() - wall.Tops) >= MAX_LIPS)
				continue;
			if (edgeLean > 0.f && (std::fabs(static_cast<double>(wall.Normal.x) * a.x + static_cast<double>(wall.Normal.y) * a.y - wall.Face) > 0.05 ||
				std::fabs(static_cast<double>(wall.Normal.x) * b.x + static_cast<double>(wall.Normal.y) * b.y - wall.Face) > 0.05))
				continue;

			Vector3D dir = Sub(b, a);
			dir.z = 0.f;
			const float length = Length(dir);
			if (length < PIECE)
				continue;

			Lip lip;
			lip.A = a;
			lip.B = b;
			lip.Dir = Vector3D(dir.x / length, dir.y / length, 0.f);
			lip.Normal = wall.Normal;
			lip.Face = wall.Normal3.z == 0.f && edgeLean == 0.f ? wall.Face : static_cast<double>(wall.Normal.x) * a.x + static_cast<double>(wall.Normal.y) * a.y;
			lip.Lean = edgeLean > 0.f ? edgeLean : wall.Normal3.z / std::hypot(wall.Normal3.x, wall.Normal3.y);
			lip.Top = top;
			lip.Length = length;
			lip.Pieces = std::clamp(static_cast<int>(std::ceil(length / PIECE)), 1, 512);
			lip.Standing.assign(lip.Pieces, Untested);
			lip.Ducked.assign(lip.Pieces, Untested);
			lip.LegStanding.assign(lip.Pieces, Untested);
			lip.LegDucked.assign(lip.Pieces, Untested);
			wall.Lips.push_back(lip);
			wall.Tops += top;
		}
	}

	// joins pieces of one edge; lower and top edges apart (a seam has both on one line)
	void Stitch(Wall& wall)
	{
		const auto mid = std::stable_partition(wall.Lips.begin(), wall.Lips.end(), [](const Lip& lip) { return !lip.Top; });
		std::vector<Lip> tops(std::make_move_iterator(mid), std::make_move_iterator(wall.Lips.end()));
		wall.Lips.erase(mid, wall.Lips.end());
		head_continuation::stitch(wall.Lips);
		head_continuation::stitch(tops);
		wall.Tops = tops.size();
		wall.Lips.insert(wall.Lips.end(), std::make_move_iterator(tops.begin()), std::make_move_iterator(tops.end()));
		for (Lip& lip : wall.Lips)
			if (static_cast<int>(lip.LegStanding.size()) != lip.Pieces || static_cast<int>(lip.LegDucked.size()) != lip.Pieces)
			{
				lip.LegStanding.assign(lip.Pieces, Untested);
				lip.LegDucked.assign(lip.Pieces, Untested);
			}
		Recall(wall);
	}

	void Collect(Wall& wall)
	{
		Keep(wall);
		wall.Lips.clear();
		wall.Tops = 0;

		const Vector3D along(-wall.Normal.y, wall.Normal.x, 0.f);
		const double off = wall.Face - (static_cast<double>(wall.Normal.x) * wall.Centre.x + static_cast<double>(wall.Normal.y) * wall.Centre.y);
		const Vector3D middle = Add(wall.Centre, wall.Normal, static_cast<float>(off));
		const float flat = wall.Flat = CollectFlat();
		const Vector3D lowest(middle.x - std::fabs(along.x) * flat - 0.2f, middle.y - std::fabs(along.y) * flat - 0.2f, middle.z - COLLECT_UP);
		const Vector3D highest(middle.x + std::fabs(along.x) * flat + 0.2f, middle.y + std::fabs(along.y) * flat + 0.2f, middle.z + COLLECT_UP);

		// AddLips takes edges within 0.05 of the plane
		ForTriangles(wall.Mesh, lowest, highest, Slab{ wall.Normal3, wall.Plane, 0.1 }, [&](int, const Vector3D corners[3]) -> bool
			{
				AddLips(wall, corners);
				return wall.Lips.size() < 2 * MAX_LIPS;
			});
		Stitch(wall);
	}

	void DropHullWalls()
	{
		for (Wall& wall : Walls)
			if (wall.Mesh == HULLS)
				Keep(wall);
		if (std::erase_if(Walls, [](const Wall& wall) { return wall.Mesh == HULLS; }))
			++WallsVersion;
	}

	// the solid hulls of the loaded map, boxed once a map. False: the map file is not decoded (yet).
	bool IndexHulls()
	{
		const auto snapshot = mg::ResourceSnapshotNow();
		const std::shared_ptr<const mg::Geometry> geometry = snapshot && snapshot->status == mg::RuntimeStatus::Ready && snapshot->prepared ? snapshot->prepared->geometry : nullptr;
		if (geometry == HullGeometry)
			return geometry != nullptr;

		HullGeometry = geometry;
		HullShapes.clear();
		HullsRead = false;
		DropHullWalls();
		Tries.clear();
		if (!geometry)
			return false;

		const mg::Geometry& g = *geometry;
		for (uint32_t s = 0; s < g.shapes.size(); ++s)
		{
			const mg::Shape& shape = g.shapes[s];
			if (shape.kind != mg::ShapeKind::Hull || !(shape.flags & (mg::Solid | mg::PlayerClip)) || !shape.triangleCount ||
				static_cast<size_t>(shape.firstTriangle) + shape.triangleCount > g.triangles.size())
				continue;

			HullShape hull{ { FLT_MAX, FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX, -FLT_MAX } };
			hull.Shape = s;
			size_t points = 0;
			for (uint32_t t = shape.firstTriangle; t < shape.firstTriangle + shape.triangleCount; ++t)
			{
				for (const uint32_t index : { g.triangles[t].a, g.triangles[t].b, g.triangles[t].c })
				{
					if (index >= g.vertices.size())
						continue;
					const mg::Vec3& p = g.vertices[index];
					const float at[3] = { p.x, p.y, p.z };
					for (int k = 0; k < 3; ++k)
					{
						hull.Min[k] = (std::min)(hull.Min[k], at[k]);
						hull.Max[k] = (std::max)(hull.Max[k], at[k]);
					}
					hull.CentreX += p.x;
					hull.CentreY += p.y;
					++points;
				}
			}
			if (!points)
				continue;
			hull.CentreX /= static_cast<double>(points);
			hull.CentreY /= static_cast<double>(points);
			HullShapes.push_back(hull);
		}

		MESSAGE_INFO("[headsurf] %zu solid hulls of the map (props, pipes, beams) read for lips", HullShapes.size());
		return true;
	}

	void ReadHull(HullShape& hull)
	{
		hull.Read = true;
		const mg::Geometry& g = *HullGeometry;
		const mg::Shape& shape = g.shapes[hull.Shape];
		for (uint32_t t = shape.firstTriangle; t < shape.firstTriangle + shape.triangleCount; ++t)
		{
			const mg::Triangle& triangle = g.triangles[t];
			if (triangle.a >= g.vertices.size() || triangle.b >= g.vertices.size() || triangle.c >= g.vertices.size())
				continue;

			const mg::Vec3 &a = g.vertices[triangle.a], &b = g.vertices[triangle.b], &c = g.vertices[triangle.c];
			Vector3D corners[3] = { Vector3D(a.x, a.y, a.z), Vector3D(b.x, b.y, b.z), Vector3D(c.x, c.y, c.z) };
			head_hulls::Face face;
			if (!head_hulls::Vertical(corners[0], corners[1], corners[2], hull.CentreX, hull.CentreY, face, MAX_LEAN_HULL))
				continue;

			HullPiece piece;
			piece.Of.Mesh = HULLS;
			piece.Of.Normal = Vector3D(face.NormalX, face.NormalY, 0.f);
			piece.Of.Face = face.Plane;
			piece.Of.Normal3 = Vector3D(face.Normal[0], face.Normal[1], face.Normal[2]);
			piece.Of.Plane = face.Plane3;
			AddLips(piece.Of, corners);
			if (piece.Of.Lips.empty())
				continue;

			// one wall a plane (faces 0.1 apart may land in two: both are found)
			piece.Key = (static_cast<uint64_t>(static_cast<uint32_t>(std::lround(face.Plane3 * 10.0))) << 32) |
				(static_cast<uint64_t>(std::lround(face.Normal[2] * 1000.f)) << 30) ^
				(static_cast<uint64_t>(std::lround(face.NormalX * 10000.f) + 20000) << 16) | static_cast<uint64_t>(std::lround(face.NormalY * 10000.f) + 20000);
			hull.Pieces.push_back(std::move(piece));
		}
	}

	// the hull faces around the player as walls, their level lower edges as lips, the nearest walls first
	void CollectHulls(const Vector3D& origin)
	{
		if (!IndexHulls())
			return;
		if (HullsRead && std::fabs(origin.x - HullAt.x) < HULL_RECOLLECT && std::fabs(origin.y - HullAt.y) < HULL_RECOLLECT &&
			std::fabs(origin.z - HullAt.z) < HULL_RECOLLECT)
			return;

		HullsRead = true;
		HullAt = origin;

		// the faces in reach by plane: a chain of its faces each, in the hulls' order
		struct Plane
		{
			uint64_t Key = 0, Parts = 0;
			int First = -1, Last = -1;
			int Old = -1;                           // the wall it already is
		};
		struct Part
		{
			const Wall* pOf = nullptr;
			int Next = -1;
		};
		std::vector<Plane> planes;                  // de_nuke A site: ~1350 planes with lips in reach, mostly crate bottoms
		std::vector<Part> parts;
		std::unordered_map<uint64_t, int> index;
		index.reserve(2048);
		for (HullShape& hull : HullShapes)
		{
			if (hull.Min[0] > origin.x + COLLECT_FLAT || hull.Max[0] < origin.x - COLLECT_FLAT || hull.Min[1] > origin.y + COLLECT_FLAT ||
				hull.Max[1] < origin.y - COLLECT_FLAT || hull.Min[2] > origin.z + COLLECT_UP || hull.Max[2] < origin.z - COLLECT_UP)
				continue;

			if (!hull.Read)
				ReadHull(hull);
			for (const HullPiece& piece : hull.Pieces)
			{
				const auto [it, fresh] = index.try_emplace(piece.Key, static_cast<int>(planes.size()));
				if (fresh)
					planes.push_back({ piece.Key });
				Plane& plane = planes[it->second];
				const int part = static_cast<int>(parts.size());
				parts.push_back({ &piece.Of });
				(plane.First < 0 ? plane.First : parts[plane.Last].Next) = part;
				plane.Last = part;
				plane.Parts = (plane.Parts ^ reinterpret_cast<uintptr_t>(&piece)) * 0x9E3779B97F4A7C15ull;
				plane.Parts ^= plane.Parts >> 32;
			}
		}

		// a wall of the same faces stays as it is (a step of 128 u changes few), the others go
		for (size_t i = 0; i < Walls.size(); ++i)
		{
			if (Walls[i].Mesh != HULLS)
				continue;
			const auto it = index.find(Walls[i].Key);
			if (it != index.end() && planes[it->second].Parts == Walls[i].Parts)
				planes[it->second].Old = static_cast<int>(i);
			else
				Keep(Walls[i]);
		}

		const ULONGLONG now = GetTickCount64();
		std::vector<Wall> found;
		found.reserve(planes.size());
		for (const Plane& plane : planes)
		{
			if (plane.Old >= 0)
			{
				Wall& wall = found.emplace_back(std::move(Walls[plane.Old]));
				for (Lip& lip : wall.Lips)
					if (lip.Since && now - lip.Since >= TRIES_LIFE)
					{
						lip.Since = 0;
						lip.Standing.assign(lip.Pieces, Untested);
						lip.Ducked.assign(lip.Pieces, Untested);
						lip.LegStanding.assign(lip.Pieces, Untested);
						lip.LegDucked.assign(lip.Pieces, Untested);
						lip.FloorStanding.clear();
						lip.FloorDucked.clear();
					}
				continue;
			}

			Wall& wall = found.emplace_back(*parts[plane.First].pOf);
			wall.Key = plane.Key;
			wall.Parts = plane.Parts;
			for (int part = parts[plane.First].Next; part >= 0; part = parts[part].Next)
				for (const Lip& lip : parts[part].pOf->Lips)
					if ((lip.Top ? wall.Tops : wall.Lips.size() - wall.Tops) < MAX_LIPS)
					{
						wall.Tops += lip.Top;
						wall.Lips.push_back(lip);
					}
			Stitch(wall);
		}

		std::erase_if(Walls, [](const Wall& wall) { return wall.Mesh == HULLS; });
		Walls.insert(Walls.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
		++WallsVersion;
	}

	// ---- the tries ----

	double Milliseconds()
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	float Part(float value)
	{
		return value - std::floor(value);
	}

	// where along the lip the part of the hull is that touches the wall, from the hull's middle (a wall on the axes: the middle of
	// the side, else a corner)
	float ContactAlong(const Lip& lip)
	{
		if (std::fabs(lip.Normal.x) < 0.001f || std::fabs(lip.Normal.y) < 0.001f)
			return 0.f;
		return (lip.Normal.x > 0.f ? -HALF_WIDTH : HALF_WIDTH) * lip.Dir.x + (lip.Normal.y > 0.f ? -HALF_WIDTH : HALF_WIDTH) * lip.Dir.y;
	}

	// the hull's middle with its contact in front of a place of the edge
	Vector3D Beside(const Lip& lip, float at, float gap)
	{
		const float support = (std::fabs(lip.Normal.x) + std::fabs(lip.Normal.y)) * HALF_WIDTH;
		return Add(Add(lip.A, lip.Dir, at - ContactAlong(lip)), lip.Normal, support + gap);
	}

	// The hull's top just over the edge, moved under it and through the face, with many depths: whether the plane comes back as
	// the edge's (it points into the wall then) hangs on the last bits, about one in ten gives it where the lip holds.
	// i = the sample to go on at; Untested: out of time (one piece is up to 180 traces, 3 times the cmd's allowance live)
	uint8_t TryPiece(const Lip& lip, int piece, bool ducked, int samples, int& i, double until)
	{
		const float top = ducked ? DUCK_TOP : STAND_TOP;
		const Vector3D mins(-HALF_WIDTH, -HALF_WIDTH, 0.f);
		const Vector3D maxs(HALF_WIDTH, HALF_WIDTH, top);
		const float at = (std::min)((static_cast<float>(piece) + 0.5f) * PIECE, lip.Length - 0.5f);

		// another face a hair in front of this one: the hull never comes within its 1/32
		if (i == 0)
		{
			Vector3D from = Beside(lip, at, 0.25f), to = Beside(lip, at, -0.25f);
			from.z = to.z = lip.A.z - top + 0.05f;
			CGameTrace trace{};
			TraceHull("head surf lip try", from, to, mins, maxs, trace);
			if (!StartSolid(trace) && trace.Fraction < 1.f && 0.25f - 0.5f * trace.Fraction - 0.03125f > 0.0025f && 0.25f - 0.5f * trace.Fraction < 0.2f)
				return No;
		}

		// a top edge the face goes on over (a seam of the wall, not its top)
		if (lip.Top && i == 0)
		{
			Vector3D from = Add(Add(lip.A, lip.Dir, at), lip.Normal, 1.f);
			from.z += 0.5f;
			const Vector3D to = Add(from, lip.Normal, -1.5f);
			CGameTrace trace{};
			TraceHull("head surf lip try", from, to, Vector3D(-0.125f, -0.125f, 0.f), Vector3D(0.125f, 0.125f, 0.125f), trace);
			if (StartSolid(trace) || trace.Fraction < 1.f)
				return No;
		}

		for (bool first = true; i < samples; ++i, first = false)
		{
			if (!first && Milliseconds() >= until)
				return Untested;

			// how far the top is over the edge, and the approaches the move meets the face with after the edge's plane
			const float gap = 0.0274f + 0.003f * Part(static_cast<float>(i) * 0.7548777f);
			const float inside = 0.02f + 0.14f * Part(static_cast<float>(i) * 0.4142136f);
			const float longest = 0.1953125f / inside;
			const float shortest = (std::max)(longest - 0.031f / gap, 1.001f);
			const float factor = shortest + (longest * 0.997f - shortest) * Part(static_cast<float>(i) * 0.6180340f);

			Vector3D start = Beside(lip, at + static_cast<float>(i % 5) - 2.f, gap);
			start.z = lip.A.z - top + inside;
			Vector3D end = Add(start, lip.Dir, (i & 1) ? 2.5f : -2.5f);
			end = Add(end, lip.Normal, -gap * factor);
			end.z -= 0.1953125f;

			CGameTrace trace{};
			TraceHull("head surf lip try", start, end, mins, maxs, trace);
			if (StartSolid(trace))
				return Blocked;

			if (trace.Fraction < 1.f && Dot(trace.Normal, lip.Normal) < -0.5f)
				return Carries;
		}

		return No;
	}

	void BuildQueue(const Vector3D& origin)
	{
		Queue.clear();
		QueueVersion = WallsVersion;
		QueueTime = GetTickCount64();
		const float reach = (std::max)(TEST_REACH, Distance());

		for (size_t w = 0; w < Walls.size(); ++w)
		{
			for (size_t l = 0; l < Walls[w].Lips.size(); ++l)
			{
				const Lip& lip = Walls[w].Lips[l];
				const float ax = origin.x - lip.A.x, ay = origin.y - lip.A.y;
				const float across = ax * lip.Dir.y - ay * lip.Dir.x, beside = ax * lip.Dir.x + ay * lip.Dir.y;
				for (int ducked = 0; ducked < 2; ++ducked)
				{
					const float top = ducked ? DUCK_TOP : STAND_TOP;

					// the pieces in reach (one more each side: the test of each stays)
					const float up = lip.A.z - top - origin.z, left = reach * reach - across * across - up * up;
					if (left < -64.f)
						continue;
					const float half = std::sqrt((std::max)(left, 0.f)) + 2.f * PIECE;
					const int from = (std::max)(static_cast<int>((beside - half) / PIECE), 0), to = (std::min)(static_cast<int>((beside + half) / PIECE) + 1, lip.Pieces);
					if (from >= to)
						continue;

					const std::vector<uint8_t>& states = lip.States(ducked != 0);
					const bool carries = lip.Any(ducked != 0);
					for (int piece = from; piece < to; ++piece)
					{
						// every third place first, the rest only of a lip that holds at one of them
						if (states[piece] != Untested || (!carries && lip.Pieces > 3 && piece % 3 != 1))
							continue;

						const Vector3D point = Add(lip.A, lip.Dir, (static_cast<float>(piece) + 0.5f) * PIECE);
						const float dx = point.x - origin.x, dy = point.y - origin.y, dz = point.z - top - origin.z;

						Pending pending;
						pending.Distance = dx * dx + dy * dy + dz * dz;
						if (pending.Distance > reach * reach)
							continue;

						if (ducked)
							pending.Distance += 64.f * 64.f;

						pending.Wall = static_cast<int>(w);
						pending.Lip = static_cast<int>(l);
						pending.Piece = piece;
						pending.Ducked = ducked != 0;
						Queue.push_back(pending);
					}
				}
			}
		}

		// the nearest are all that get a try before the next rebuild (an empty queue rebuilds too)
		if (Queue.size() > MAX_QUEUE)
		{
			std::nth_element(Queue.begin(), Queue.begin() + MAX_QUEUE, Queue.end(), [](const Pending& a, const Pending& b) { return a.Distance < b.Distance; });
			Queue.resize(MAX_QUEUE);
		}
		std::sort(Queue.begin(), Queue.end(), [](const Pending& a, const Pending& b) { return a.Distance > b.Distance; });
	}

	// the queue or the walls are others than last cmd: the piece it left half tried goes first, found by its lip (the indices moved)
	void Resume()
	{
		Trying.Version = WallsVersion;
		if (Trying.Piece < 0)
			return;
		for (size_t w = 0; w < Walls.size(); ++w)
			for (size_t l = 0; l < Walls[w].Lips.size(); ++l)
				if (KeyOf(Walls[w].Lips[l]) == Trying.Lip)
				{
					Queue.push_back({ 0.f, static_cast<int>(w), static_cast<int>(l), Trying.Piece, Trying.Ducked });
					return;
				}
		Trying.Piece = -1;
	}

	void TestLips(const Vector3D& origin)
	{
		const ULONGLONG age = GetTickCount64() - QueueTime;
		// the rebuild walks every lip piece outside the test budget (live 12-14: 2.6-3.1 ms a cmd, the scan bumps the version every cmd)
		const bool rebuild = (QueueVersion != WallsVersion && age > 250) || (Queue.empty() && age > 250) || age > 800;
		if (rebuild)
			BuildQueue(origin);
		if (rebuild || Trying.Version != WallsVersion)
			Resume();

		const double until = Milliseconds() + TEST_BUDGET_MS;
		while (!Queue.empty() && Milliseconds() < until)
		{
			const Pending pending = Queue.back();
			Queue.pop_back();

			// the queue may be up to 250 ms older than the walls: skip what is gone (an index that moved tests another real piece)
			if (pending.Wall < 0 || static_cast<size_t>(pending.Wall) >= Walls.size() || pending.Lip < 0 ||
				static_cast<size_t>(pending.Lip) >= Walls[pending.Wall].Lips.size())
				continue;
			Lip& lip = Walls[pending.Wall].Lips[pending.Lip];
			std::vector<uint8_t>& states = lip.States(pending.Ducked);
			if (pending.Piece < 0 || static_cast<size_t>(pending.Piece) >= states.size() || pending.Piece >= lip.Pieces || states[pending.Piece] != Untested)
				continue;

			const uint64_t key = KeyOf(lip);
			if (Trying.Lip != key || Trying.Piece != pending.Piece || Trying.Ducked != pending.Ducked)
				Trying = { key, pending.Piece, pending.Ducked, 0, WallsVersion };
			if (!lip.Since)
				lip.Since = GetTickCount64();

			const bool carried = lip.Any(pending.Ducked);
			states[pending.Piece] = TryPiece(lip, pending.Piece, pending.Ducked, carried ? SAMPLES_KNOWN : SAMPLES, Trying.Sample, until);
			if (states[pending.Piece] == Untested)
			{
				Queue.push_back(pending);
				break;
			}
			Trying.Piece = -1;

			// now the rest of it is worth a look
			if (states[pending.Piece] == Carries && !carried)
			{
				for (uint8_t& state : states)
					if (state == No)
						state = Untested;
				QueueTime = 0;
			}
		}
	}

	// ---- the lines ----

	// Whether the player can come to a place of a lip: a floor under it that a jump goes from, or it is in the way of a jump from where
	// he last stood.
	bool Reached(const Lip& lip, int piece, float at, bool ducked)
	{
		const float top = ducked ? DUCK_TOP : STAND_TOP;
		const float jump = ducked ? 60.f : 52.f;  // the feet, some units less than a jump brings them
		Vector3D spot = Beside(lip, at, 0.5f);
		spot.z = lip.A.z - top + 3.f;             // the head has to come over the lip

		// the floor under it does not change
		std::vector<uint8_t>& floors = ducked ? lip.FloorDucked : lip.FloorStanding;
		if (floors.size() != static_cast<size_t>(lip.Pieces))
			floors.assign(lip.Pieces, Untested);
		if (floors[piece] == Untested)
		{
			const Vector3D mins(-HALF_WIDTH, -HALF_WIDTH, 0.f), maxs(HALF_WIDTH, HALF_WIDTH, top);
			const Vector3D low(spot.x, spot.y, spot.z - jump);
			CGameTrace trace{};
			TraceHull("head surf floor", spot, low, mins, maxs, trace);
			floors[piece] = !StartSolid(trace) && trace.Fraction < 1.f && trace.Normal.z > 0.7f && trace.Fraction * jump > 8.f ? Carries : No;
		}
		if (floors[piece] == Carries)
			return true;

		// A plain jump from the last ground, up 57 and down onto it, at most 220 u/s: the hull along its whole way (the spot is in front
		// of the wall, so it comes from outside of it).
		const float up = GroundZ + 57.f - spot.z;
		if (up < 5.f)
			return false;

		constexpr float RISE = 301.993377f;
		const float time = RISE / 800.f + std::sqrt(2.f * up / 800.f);
		const float dx = spot.x - GroundAt.x, dy = spot.y - GroundAt.y;
		const float flat = std::sqrt(dx * dx + dy * dy);
		if (flat > 220.f * time || flat < 8.f)
			return false;

		// not along the wall for long and not from behind it
		if ((dx * lip.Normal.x + dy * lip.Normal.y) / flat > 0.2f)
			return false;

		const Vector3D mins(-HALF_WIDTH + 0.5f, -HALF_WIDTH + 0.5f, 1.f), maxs(HALF_WIDTH - 0.5f, HALF_WIDTH - 0.5f, top);
		Vector3D from(GroundAt.x, GroundAt.y, GroundZ + 1.f);
		for (int i = 1; i <= 5; ++i)
		{
			const float t = time * static_cast<float>(i) / 5.f;
			Vector3D to(GroundAt.x + dx * t / time, GroundAt.y + dy * t / time, GroundZ + RISE * t - 400.f * t * t + 1.f);
			if (i == 5)
				to = spot;
			CGameTrace trace{};
			TraceHull("head surf way", from, to, mins, maxs, trace);
			if (StartSolid(trace) || trace.Fraction < 0.995f)
				return false;
			from = to;
		}
		return true;
	}

	// The lines are looked at a little every command (a whole round of it took the time of the search, "no time"): a lip after the
	// other, what is drawn changes when the round is done.
	constexpr double LINES_BUDGET_MS = 0.3;
	constexpr int LEAST_PIECES = 3;             // a shorter stretch is no line

	struct Round
	{
		bool Active = false;
		size_t Version = 0;
		size_t Wall = 0;
		size_t Lip = 0;
		int Piece = 0;
		std::vector<uint8_t> Kinds;
		std::vector<Line> Lines;
		size_t Carrying = 0;
	};

	Round Building;

	// false: not done yet
	bool BuildLines(const Vector3D& origin, bool duckedNow)
	{
		const Vector3D eye(origin.x, origin.y, origin.z + 62.f);
		const double until = Milliseconds() + LINES_BUDGET_MS;
		if (!Building.Active || Building.Version != static_cast<size_t>(WallsVersion))
		{
			Building = Round{};
			Building.Active = true;
			Building.Version = static_cast<size_t>(WallsVersion);
		}

		std::vector<Line>& lines = Building.Lines;
		size_t& carrying = Building.Carrying;

		for (; Building.Wall < Walls.size(); ++Building.Wall, Building.Lip = 0)
		{
			const Wall& wall = Walls[Building.Wall];
			for (; Building.Lip < wall.Lips.size(); ++Building.Lip, Building.Piece = 0)
			{
				const Lip& lip = wall.Lips[Building.Lip];

				// lower than the head it cannot be met from where the player stands, higher than a jump not either
				if (!HaveGround || lip.A.z < HeadZ - 0.5f || lip.A.z > HeadZ + DRAW_ABOVE)
					continue;

				// ducked ones only while you duck (nothing a plain jump comes to)
				const auto kind = [&](int piece) -> int
					{
						const float at = (std::min)((static_cast<float>(piece) + 0.5f) * PIECE, lip.Length);
						for (int ducked = 0; ducked < (duckedNow ? 2 : 1); ++ducked)
						{
							if (lip.States(ducked != 0)[piece] == Untested || !lip.Good(piece, ducked != 0))
								continue;

							const Vector3D place = Add(Add(lip.A, lip.Dir, at), lip.Normal, 0.3f);
							if (Length(Sub(place, origin)) > Distance())
								return 0;
							if (Reached(lip, piece, at, ducked != 0) && SeenFrom(eye, place, 1.5f))
								return ducked + 1;
						}
						return 0;
					};

				std::vector<uint8_t>& kinds = Building.Kinds;
				if (Building.Piece == 0)
					kinds.assign(lip.Pieces, 0);
				for (; Building.Piece < lip.Pieces; ++Building.Piece)
				{
					if (Milliseconds() > until)
						return false;
					kinds[Building.Piece] = static_cast<uint8_t>(kind(Building.Piece));
				}

				for (int piece = 0; piece < lip.Pieces;)
				{
					const int what = kinds[piece];
					const int first = piece;
					while (piece < lip.Pieces && kinds[piece] == what)
						++piece;

					if (!what || piece - first < LEAST_PIECES)
						continue;

					++carrying;

					Line line;
					line.From = Add(Add(lip.A, lip.Dir, static_cast<float>(first) * PIECE), lip.Normal, 0.3f);
					line.To = Add(Add(lip.A, lip.Dir, (std::min)(static_cast<float>(piece) * PIECE, lip.Length)), lip.Normal, 0.3f);
					line.Ducked = what == 2;
					lines.push_back(line);
				}
			}
		}

		if (carrying != LoggedCarrying && GetTickCount64() - LogTime > 2000)
		{
			LogTime = GetTickCount64();
			LoggedCarrying = carrying;

			size_t lips = 0, tops = 0;
			for (const Wall& wall : Walls)
			{
				lips += wall.Lips.size();
				tops += static_cast<size_t>(std::count_if(wall.Lips.begin(), wall.Lips.end(), [](const Lip& lip) { return lip.Top; }));
			}
			MESSAGE_INFO("[headsurf] %zu walls around you with %zu level edges (%zu top edges), %zu stretches of them at the head or above hold (the lines)", Walls.size(), lips, tops, carrying);
		}

		AcquireSRWLockExclusive(&LinesLock);
		Drawn.swap(lines);
		ReleaseSRWLockExclusive(&LinesLock);
		Building = Round{};
		return true;
	}

	// a wall that was hit: known already, or read now
	void Note(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, float half, const Vector3D& origin)
	{
		if (!ValidHit(hit) || hit.Fraction <= 0.f || hit.Normal.z < -0.01f || hit.Normal.z > MAX_LEAN)
			return;

		const uintptr_t mesh = MeshOf(hit);
		if (!mesh)
			return;

		float nx = hit.Normal.x, ny = hit.Normal.y;
		const float flat = std::hypot(nx, ny);
		if (flat < 0.75f)
			return;

		nx /= flat;
		ny /= flat;
		SnapAxis(nx, ny);

		// the box stopped 1/32 in front of the face with the corner that is nearest to it
		const double reach = 0.03125 + static_cast<double>(std::fabs(nx) + std::fabs(ny)) * half;
		const double x = static_cast<double>(start.x) + (static_cast<double>(end.x) - start.x) * hit.Fraction;
		const double y = static_cast<double>(start.y) + (static_cast<double>(end.y) - start.y) * hit.Fraction;
		const double face = static_cast<double>(nx) * x + static_cast<double>(ny) * y - reach;
		const ULONGLONG now = GetTickCount64();

		// leaning back: the plane from the box's corner nearest to it (the low front one), 1/32 off
		Vector3D normal3(nx, ny, 0.f);
		double plane = face;
		if (std::fabs(hit.Normal.z) > 0.01f)
		{
			const float size = Length(hit.Normal);
			normal3 = Vector3D(hit.Normal.x / size, hit.Normal.y / size, hit.Normal.z / size);
			const double z = static_cast<double>(start.z) + (static_cast<double>(end.z) - start.z) * hit.Fraction;
			plane = static_cast<double>(normal3.x) * x + static_cast<double>(normal3.y) * y + static_cast<double>(normal3.z) * z - 0.03125 -
				static_cast<double>(std::fabs(normal3.x) + std::fabs(normal3.y) + std::fabs(normal3.z)) * half;
		}

		for (Wall& wall : Walls)
		{
			if (wall.Mesh != mesh || Dot(wall.Normal3, normal3) < 0.9999f || std::fabs(wall.Plane - plane) > 0.1)
				continue;

			wall.Seen = now;
			if (Length(Sub(wall.Centre, origin)) > RECOLLECT || wall.Flat < CollectFlat())   // the lines came on, the slider went up
			{
				wall.Centre = origin;
				Collect(wall);
				++WallsVersion;
			}
			return;
		}

		if (std::count_if(Walls.begin(), Walls.end(), [](const Wall& wall) { return wall.Mesh != HULLS; }) >= static_cast<ptrdiff_t>(MAX_WALLS))
		{
			size_t oldest = Walls.size();
			for (size_t i = 0; i < Walls.size(); ++i)
				if (Walls[i].Mesh != HULLS && (oldest == Walls.size() || Walls[i].Seen < Walls[oldest].Seen))
					oldest = i;
			Keep(Walls[oldest]);
			Walls.erase(Walls.begin() + oldest);
		}

		Wall wall;
		wall.Mesh = mesh;
		wall.Normal = Vector3D(nx, ny, 0.f);
		wall.Face = face;
		wall.Normal3 = normal3;
		wall.Plane = plane;
		wall.Centre = origin;
		wall.Seen = now;

		Collect(wall);
		Walls.push_back(std::move(wall));
		++WallsVersion;
	}

	// ---- pixel surf lines ----
	//
	// Same walls / level edges as the head surf lips, tested for the leg surf: a falling hull beside the wall
	// (the pixel finder's fall recipes) must get its vz bumped by the edge and stay on its height for the tick.
	// Budgeted / cached per lip piece like the head lip tries, so the passive scan never costs a frame.

	constexpr double PIXEL_TEST_BUDGET_MS = 0.25;
	constexpr double PIXEL_LINE_BUDGET_MS = 0.3;
	constexpr int LEAST_PIXEL_PIECES = 1;
	constexpr float PIXEL_BELOW = 16.f;

	struct PixelFall
	{
		float Vz, Part, Gap;
		int Way;
	};
	constexpr PixelFall k_pixel_falls[] = {
		{ -150.f, 0.5f, 0.03125f, 1 },  { -200.f, 0.4f, 0.0259f, -1 },  { -260.f, 0.3f, 0.03125f, -1 },
		{ -120.f, 0.7f, 0.0259f, 1 },   { -60.f, 0.7f, 0.03125f, 1 },   { -280.f, 0.6f, 0.0265f, -1 },
		{ -100.f, 0.25f, 0.03125f, -1 }, { -230.f, 0.8f, 0.0253f, 1 },  { -60.f, 0.4f, 0.0262f, -1 },
	};
	constexpr int k_pixel_stand_order[] = { 8, 3, 4, 1, 6, 7 };
	constexpr int k_pixel_duck_order[]  = { 8, 3, 0, 2, 5, 4 };
	constexpr int k_pixel_all_order[]   = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
	constexpr int k_pixel_order_count   = 6;
	constexpr int k_pixel_all_count     = 9;

	struct PixelRound
	{
		bool Active = false;
		size_t Version = 0, Wall = 0, Lip = 0;
		int Piece = 0;
		std::vector<uint8_t> Kinds;
		std::vector<Line> Lines;
		size_t Carrying = 0;
	};
	PixelRound PixelBuilding;
	std::vector<Line> PixelDrawn;
	std::vector<Pending> PixelQueue;
	uint32_t PixelQueueVersion = 0;
	ULONGLONG PixelQueueTime = 0;
	ULONGLONG PixelLinesTime = 0;
	bool PixelDirty = false;

	std::vector<uint8_t>& PixelStates(Lip& lip, bool ducked) { return ducked ? lip.LegDucked : lip.LegStanding; }
	const std::vector<uint8_t>& PixelStates(const Lip& lip, bool ducked) { return ducked ? lip.LegDucked : lip.LegStanding; }

	void BuildPixelQueue(const Vector3D& origin)
	{
		PixelQueue.clear();
		PixelQueueVersion = WallsVersion;
		PixelQueueTime = GetTickCount64();
		const float reach = PixelDistance();
		if (reach <= 0.f)
			return;
		for (size_t w = 0; w < Walls.size(); ++w)
			for (size_t l = 0; l < Walls[w].Lips.size(); ++l)
			{
				const Lip& lip = Walls[w].Lips[l];
				if (std::fabs(lip.Lean) > 0.001f || !HaveGround || lip.A.z < GroundZ - PIXEL_BELOW || lip.A.z > GroundZ + DRAW_ABOVE)
					continue;
				for (int ducked = 0; ducked < 2; ++ducked)
				{
					const std::vector<uint8_t>& states = PixelStates(lip, ducked != 0);
					if (static_cast<int>(states.size()) != lip.Pieces)
						continue;
					for (int piece = 0; piece < lip.Pieces; ++piece)
					{
						if (states[piece] != Untested)
							continue;
						const Vector3D point = Add(lip.A, lip.Dir, (static_cast<float>(piece) + 0.5f) * PIECE);
						const float dx = point.x - origin.x, dy = point.y - origin.y, dz = point.z - origin.z;
						const float d = dx * dx + dy * dy + dz * dz;
						if (d > reach * reach)
							continue;
						Pending pending;
						pending.Distance = d + (ducked ? 64.f * 64.f : 0.f);
						pending.Wall = static_cast<int>(w);
						pending.Lip = static_cast<int>(l);
						pending.Piece = piece;
						pending.Ducked = ducked != 0;
						PixelQueue.push_back(pending);
					}
				}
			}
		if (PixelQueue.size() > MAX_QUEUE)
		{
			std::nth_element(PixelQueue.begin(), PixelQueue.begin() + MAX_QUEUE, PixelQueue.end(), [](const Pending& a, const Pending& b) { return a.Distance < b.Distance; });
			PixelQueue.resize(MAX_QUEUE);
		}
		std::sort(PixelQueue.begin(), PixelQueue.end(), [](const Pending& a, const Pending& b) { return a.Distance > b.Distance; });
	}

	uint8_t TryPixelPiece(const Lip& lip, int piece, bool ducked, LegSurf::World& w, double until, bool all_recipes = false)
	{
		if (std::fabs(lip.Lean) > 0.001f)
			return No;
		const float line_z = lip.A.z;
		const float at = std::clamp((static_cast<float>(piece) + 0.5f) * PIECE, 0.5f, (std::max)(lip.Length - 0.5f, 0.5f));
		const float gravity_tick = w.Rules.Gravity * LegSurf::TICK;
		const int* const order = all_recipes ? k_pixel_all_order : ducked ? k_pixel_duck_order : k_pixel_stand_order;
		const int order_count = all_recipes ? k_pixel_all_count : k_pixel_order_count;
		const float top = ducked ? DUCK_TOP : STAND_TOP;
		const Vector3D mins(-HALF_WIDTH, -HALF_WIDTH, 0.f), maxs(HALF_WIDTH, HALF_WIDTH, top);
		for (int i = 0; i < order_count; ++i)
		{
			if (Milliseconds() >= until)
				return Untested;
			const PixelFall& f = k_pixel_falls[order[i]];
			LegSurf::Body b;
			b.P.Origin = Beside(lip, at, f.Gap);
			b.P.Origin.z = line_z + (0.5f * gravity_tick - f.Vz) * LegSurf::TICK + (1.5f * gravity_tick - f.Vz) * LegSurf::TICK * f.Part;
			b.P.Velocity = LegSurf::NetVelocity(w, Vector3D(lip.Dir.x * (200.f * static_cast<float>(f.Way)), lip.Dir.y * (200.f * static_cast<float>(f.Way)), f.Vz));
			b.P.Friction = f.Vz > 0.f && f.Vz <= 140.f ? 0.25f : 1.f;
			b.P.Ducked = ducked;
			b.P.OnGround = false;
			b.Ok = true;
			b.Walk = true;
			b.Tick = 1000;
			b.Held = ducked ? IN_DUCK : 0;
			b.ViewYaw = std::atan2(-lip.Normal.y, -lip.Normal.x) * 57.2957795f;
			CGameTrace trace{};
			if (!LegSurf::TraceHull(w, b.P.Origin, b.P.Origin, mins, maxs, trace) || StartSolid(trace))
				continue;
			LegSurf::Plan empty{};
			int held = 0;
			for (int tick = 0; tick < 6; ++tick)
			{
				if (Milliseconds() >= until)
					return Untested;
				LegSurf::Body end;
				const LegSurf::TickRec t = LegSurf::SimPlan(w, b, empty, &end);
				if (!t.Ok || t.Ended || t.Origin.z < line_z - 0.5f)
					break;
				held = t.Vz > -9.5f && t.Vz <= LegSurf::RISE_VZ && std::fabs(t.Origin.z - line_z) < 0.5f ? held + 1 : 0;
				if (held >= 3)
					return Carries;
				b = end;
			}
		}
		return No;
	}

	void TestPixels(const Vector3D& origin)
	{
		if (!PixelWanted())
			return;
		const ULONGLONG now = GetTickCount64();
		const ULONGLONG age = now - PixelQueueTime;
		const bool rebuild = (PixelQueueVersion != WallsVersion && age > 250) || (PixelQueue.empty() && age > 800) || age > 800;
		if (rebuild)
			BuildPixelQueue(origin);
		if (PixelQueue.empty())
			return;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		if (!services)
			return;
		LegSurf::World w;
		if (!LegSurf::BuildWorld(pawn, services, w))
			return;
		w.Times = LegSurf::GameTimes{};
		w.AccelMult = 1.f;
		const double until = Milliseconds() + PIXEL_TEST_BUDGET_MS;
		while (!PixelQueue.empty() && Milliseconds() < until)
		{
			const Pending pending = PixelQueue.back();
			PixelQueue.pop_back();
			if (pending.Wall < 0 || static_cast<size_t>(pending.Wall) >= Walls.size() || pending.Lip < 0 ||
				static_cast<size_t>(pending.Lip) >= Walls[pending.Wall].Lips.size())
				continue;
			Lip& lip = Walls[pending.Wall].Lips[pending.Lip];
			std::vector<uint8_t>& states = PixelStates(lip, pending.Ducked);
			if (pending.Piece < 0 || static_cast<size_t>(pending.Piece) >= states.size() || pending.Piece >= lip.Pieces || states[pending.Piece] != Untested)
				continue;
			const uint8_t result = TryPixelPiece(lip, pending.Piece, pending.Ducked, w, until);
			if (result == Untested)
			{
				PixelQueue.push_back(pending);
				break;
			}
			states[pending.Piece] = result;
			if (result == Carries)
				PixelDirty = true;
		}
	}

	bool BuildPixelLines(const Vector3D& origin, bool duckedNow)
	{
		if (!PixelWanted())
			return false;
		const Vector3D eye(origin.x, origin.y, origin.z + 62.f);
		const double until = Milliseconds() + PIXEL_LINE_BUDGET_MS;
		if (!PixelBuilding.Active || PixelBuilding.Version != static_cast<size_t>(WallsVersion))
		{
			PixelBuilding = PixelRound{};
			PixelBuilding.Active = true;
			PixelBuilding.Version = static_cast<size_t>(WallsVersion);
		}
		std::vector<Line>& lines = PixelBuilding.Lines;
		size_t& carrying = PixelBuilding.Carrying;
		const float reach = PixelDistance();
		for (; PixelBuilding.Wall < Walls.size(); ++PixelBuilding.Wall, PixelBuilding.Lip = 0)
		{
			const Wall& wall = Walls[PixelBuilding.Wall];
			for (; PixelBuilding.Lip < wall.Lips.size(); ++PixelBuilding.Lip, PixelBuilding.Piece = 0)
			{
				const Lip& lip = wall.Lips[PixelBuilding.Lip];
				if (std::fabs(lip.Lean) > 0.001f || !HaveGround || lip.A.z < GroundZ - PIXEL_BELOW || lip.A.z > GroundZ + DRAW_ABOVE)
					continue;
				const auto kind = [&](int piece) -> int
					{
						const float at = (std::min)((static_cast<float>(piece) + 0.5f) * PIECE, lip.Length);
						for (int ducked = 0; ducked < (duckedNow ? 2 : 1); ++ducked)
						{
							const std::vector<uint8_t>& states = PixelStates(lip, ducked != 0);
							if (static_cast<int>(states.size()) != lip.Pieces || states[piece] != Carries)
								continue;
							const Vector3D place = Add(Add(lip.A, lip.Dir, at), lip.Normal, 0.3f);
							if (Length(Sub(place, origin)) > reach)
								return 0;
							if (SeenFrom(eye, place, 1.5f))
								return ducked + 1;
						}
						return 0;
					};
				std::vector<uint8_t>& kinds = PixelBuilding.Kinds;
				if (PixelBuilding.Piece == 0)
					kinds.assign(lip.Pieces, 0);
				for (; PixelBuilding.Piece < lip.Pieces; ++PixelBuilding.Piece)
				{
					if (Milliseconds() > until)
						return false;
					kinds[PixelBuilding.Piece] = static_cast<uint8_t>(kind(PixelBuilding.Piece));
				}
				for (int piece = 0; piece < lip.Pieces;)
				{
					const int what = kinds[piece];
					const int first = piece;
					while (piece < lip.Pieces && kinds[piece] == what)
						++piece;
					if (!what || piece - first < LEAST_PIXEL_PIECES)
						continue;
					++carrying;
					Line line;
					line.From = Add(Add(lip.A, lip.Dir, static_cast<float>(first) * PIECE), lip.Normal, 0.3f);
					line.To = Add(Add(lip.A, lip.Dir, (std::min)(static_cast<float>(piece) * PIECE, lip.Length)), lip.Normal, 0.3f);
					line.Ducked = what == 2;
					lines.push_back(line);
				}
			}
		}
		AcquireSRWLockExclusive(&LinesLock);
		PixelDrawn.swap(lines);
		ReleaseSRWLockExclusive(&LinesLock);
		PixelBuilding = PixelRound{};
		PixelDirty = false;
		return true;
	}

	// ---- precomputed full-map pixel surf lines ----
	// Bakes every vertical wall edge of the map's decoded collision geometry once, with the same leg surf
	// fall recipes as the live scan (no distance / budget limits), stores the carries in
	// C:\botox-cs2\maps\<map>.pxlines and draws them instead of the live scan when the cache is present.

	constexpr double BAKE_SLICE_MS = 3.0;
	constexpr double BAKE_PIECE_MS = 20.0;
	constexpr uint32_t PIXMAP_VERSION = 4; // v4: playable-area filter from map entities
	constexpr uint32_t PIXMAP_MAX_LINES = 2000000;
	constexpr float PIXMAP_OFFSET = 0.3f;

	std::shared_ptr<const mg::PreparedGeometry> MapPrepared;
	uint64_t MapGeoHash = 0;
	std::string MapStem;
	bool MapLoaded = false;
	bool MapCacheTried = false;
	std::vector<Line> MapDrawn;

	struct BakeEdge
	{
		Lip LipData;
		std::vector<uint8_t> Stand;
		std::vector<uint8_t> Duck;
		int NextPiece = 0;
		bool Oriented = false;
	};

	struct BakeKey
	{
		int32_t v[8];
		bool operator==(const BakeKey&) const = default;
	};

	struct BakeKeyHash
	{
		size_t operator()(const BakeKey& key) const noexcept
		{
			uint64_t h = 14695981039346656037ull;
			for (int i = 0; i < 8; ++i)
			{
				h ^= static_cast<uint32_t>(key.v[i]);
				h *= 1099511628211ull;
			}
			return static_cast<size_t>(h);
		}
	};

	std::vector<BakeEdge> BakeEdges;
	std::vector<Line> BakeLines;
	size_t BakeEdgeIndex = 0;
	bool BakeActive = false;
	bool BakeWaiting = false;
	ULONGLONG BakeStartedAt = 0;
	ULONGLONG BakeLogAt = 0;
	int BakeSkippedEdges = 0;
	std::atomic<bool> BakeRequested{ false };
	std::atomic<bool> BakeRunningAtomic{ false };
	std::atomic<bool> BakeWaitingAtomic{ false };
	std::atomic<int> BakeEdgesDoneAtomic{ 0 };
	std::atomic<int> BakeEdgesTotalAtomic{ 0 };
	std::atomic<int> BakePiecesDoneAtomic{ 0 };
	std::atomic<bool> MapLoadedAtomic{ false };
	std::atomic<int> MapLineCountAtomic{ 0 };

	// ---- playable-area filter (bake) ----
	// Map entities give the playable volumes: C_CSMinimapBoundary / CBombTarget bounds and the
	// team select / intro spawn positions as anchors. Collision geometry outside them (out-of-map
	// buildings, skybox, far props) is dropped before the fall recipes are tried.

	struct PlayRegion
	{
		float minx = 0.f, miny = 0.f, minz = 0.f, maxx = 0.f, maxy = 0.f, maxz = 0.f;
	};
	std::vector<PlayRegion> PlayRegions;
	std::vector<Vector3D> PlayAnchors;
	bool PlayFilterActive = false;
	int PlayMinimapCount = 0, PlayBombCount = 0, PlayAnchorEntityCount = 0, PlayRegionCount = 0;
	size_t BakeCandidateEdges = 0, BakeOutsidePlayable = 0;

	bool ReadPlayBox(C_BaseEntity* entity, PlayRegion& out)
	{
		if (!entity)
			return false;
		CGameSceneNode* node = entity->GetSceneNode();
		if (!node)
			return false;
		const Vector3D origin = node->GetAbsOrigin();
		Vector3D mins(0.f, 0.f, 0.f), maxs(0.f, 0.f, 0.f);
		if (CCollisionProperty* col = entity->GetCollisionProperty())
		{
			mins = col->GetMins();
			maxs = col->GetMaxs();
		}
		if (!Finite(origin) || !Finite(mins) || !Finite(maxs))
			return false;
		const float ax = (std::min)(mins.x, maxs.x), ay = (std::min)(mins.y, maxs.y), az = (std::min)(mins.z, maxs.z);
		const float bx = (std::max)(mins.x, maxs.x), by = (std::max)(mins.y, maxs.y), bz = (std::max)(mins.z, maxs.z);
		out.minx = origin.x + ax;
		out.miny = origin.y + ay;
		out.minz = origin.z + az;
		out.maxx = origin.x + bx;
		out.maxy = origin.y + by;
		out.maxz = origin.z + bz;
		return true;
	}

	bool PlayBoxBig(const PlayRegion& b)
	{
		return b.maxx - b.minx > 2.f || b.maxy - b.miny > 2.f || b.maxz - b.minz > 2.f;
	}

	void AddPlayRegion(const PlayRegion& box, float margin)
	{
		PlayRegions.push_back({ box.minx - margin, box.miny - margin, box.minz - margin, box.maxx + margin, box.maxy + margin, box.maxz + margin });
		++PlayRegionCount;
	}

	// generous margin: walls/props at the edge of a playable volume are still kept, far out-of-map geometry is not
	constexpr float PLAY_VOLUME_MARGIN = 256.f;
	constexpr float PLAY_ANCHOR_RADIUS = 384.f;

	bool ClassIs(const char* name, const char* want)
	{
		return name && std::strcmp(name, want) == 0;
	}

	bool ClassHas(const char* name, const char* part)
	{
		if (!name)
			return false;
		const size_t n = std::strlen(part);
		if (!n)
			return false;
		for (const char* p = name; *p; ++p)
		{
			size_t i = 0;
			while (i < n && p[i] == part[i])
				++i;
			if (i == n)
				return true;
		}
		return false;
	}

	void CollectPlayableFilter()
	{
		PlayRegions.clear();
		PlayAnchors.clear();
		PlayFilterActive = false;
		PlayMinimapCount = PlayBombCount = PlayAnchorEntityCount = PlayRegionCount = 0;

		const auto entities = Cache::GetEntitiesFromCache();
		for (const Cache::Entities& entry : entities)
		{
			C_BaseEntity* entity = entry.pBaseEntity;
			if (!entity)
				continue;
			const char* cls = entry.ClassName;
			const bool minimap = ClassIs(cls, "C_CSMinimapBoundary");
			const bool bomb = ClassIs(cls, "CBombTarget");
			const bool anchor = ClassHas(cls, "TeamSelect") || ClassHas(cls, "TeamIntro") || ClassHas(cls, "WingmanIntro") || ClassHas(cls, "PlayerStart") ||
				ClassHas(cls, "InfoPlayer") || ClassHas(cls, "Hostage");
			if (!minimap && !bomb && !anchor)
				continue;

			PlayRegion box;
			if (!ReadPlayBox(entity, box))
				continue;
			if (minimap)
			{
				++PlayMinimapCount;
				if (PlayBoxBig(box))
					AddPlayRegion(box, PLAY_VOLUME_MARGIN);
				else
					PlayAnchors.push_back(Vector3D((box.minx + box.maxx) * 0.5f, (box.miny + box.maxy) * 0.5f, (box.minz + box.maxz) * 0.5f));
			}
			else if (bomb)
			{
				++PlayBombCount;
				if (PlayBoxBig(box))
					AddPlayRegion(box, PLAY_VOLUME_MARGIN);
				else
					PlayAnchors.push_back(Vector3D((box.minx + box.maxx) * 0.5f, (box.miny + box.maxy) * 0.5f, (box.minz + box.maxz) * 0.5f));
			}
			else
			{
				++PlayAnchorEntityCount;
				CGameSceneNode* node = entity->GetSceneNode();
				if (node)
				{
					const Vector3D o = node->GetAbsOrigin();
					if (Finite(o))
						PlayAnchors.push_back(o);
				}
			}
		}

		// fallback when a map has no usable minimap/bomb volumes: bounds around the spawn anchors
		if (PlayRegions.empty() && !PlayAnchors.empty())
		{
			PlayRegion b{ FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (const Vector3D& p : PlayAnchors)
			{
				b.minx = (std::min)(b.minx, p.x);
				b.miny = (std::min)(b.miny, p.y);
				b.minz = (std::min)(b.minz, p.z);
				b.maxx = (std::max)(b.maxx, p.x);
				b.maxy = (std::max)(b.maxy, p.y);
				b.maxz = (std::max)(b.maxz, p.z);
			}
			AddPlayRegion(b, 1200.f);
		}
		PlayFilterActive = !PlayRegions.empty() || !PlayAnchors.empty();

		if (PlayFilterActive)
		{
			PlayRegion b{ FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (const PlayRegion& r : PlayRegions)
			{
				b.minx = (std::min)(b.minx, r.minx);
				b.miny = (std::min)(b.miny, r.miny);
				b.minz = (std::min)(b.minz, r.minz);
				b.maxx = (std::max)(b.maxx, r.maxx);
				b.maxy = (std::max)(b.maxy, r.maxy);
				b.maxz = (std::max)(b.maxz, r.maxz);
			}
			for (const Vector3D& p : PlayAnchors)
			{
				b.minx = (std::min)(b.minx, p.x - PLAY_ANCHOR_RADIUS);
				b.miny = (std::min)(b.miny, p.y - PLAY_ANCHOR_RADIUS);
				b.minz = (std::min)(b.minz, p.z - PLAY_ANCHOR_RADIUS);
				b.maxx = (std::max)(b.maxx, p.x + PLAY_ANCHOR_RADIUS);
				b.maxy = (std::max)(b.maxy, p.y + PLAY_ANCHOR_RADIUS);
				b.maxz = (std::max)(b.maxz, p.z + PLAY_ANCHOR_RADIUS);
			}
			MESSAGE_INFO("[pixelsurf] playable filter: minimap %d, bomb %d, anchors %d -> %d regions / %zu anchors; bounds x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f",
				PlayMinimapCount, PlayBombCount, PlayAnchorEntityCount, PlayRegionCount, PlayAnchors.size(), b.minx, b.maxx, b.miny, b.maxy, b.minz, b.maxz);
		}
		else
		{
			MESSAGE_INFO("[pixelsurf] playable filter unavailable (no map entity anchors) - no filter");
		}
	}

	bool PointPlayable(const Vector3D& p)
	{
		if (!PlayFilterActive)
			return true;
		for (const PlayRegion& r : PlayRegions)
			if (p.x >= r.minx && p.x <= r.maxx && p.y >= r.miny && p.y <= r.maxy && p.z >= r.minz && p.z <= r.maxz)
				return true;
		for (const Vector3D& a : PlayAnchors)
			if (std::fabs(p.x - a.x) <= PLAY_ANCHOR_RADIUS && std::fabs(p.y - a.y) <= PLAY_ANCHOR_RADIUS && std::fabs(p.z - a.z) <= PLAY_ANCHOR_RADIUS)
				return true;
		return false;
	}

	void ClearMapLines()
	{
		AcquireSRWLockExclusive(&LinesLock);
		MapDrawn.clear();
		MapDrawn.shrink_to_fit();
		ReleaseSRWLockExclusive(&LinesLock);
		MapLoaded = false;
		MapLoadedAtomic.store(false);
		MapLineCountAtomic.store(0);
	}

	void AbortBake(const char* why)
	{
		if (BakeActive || BakeWaiting)
			MESSAGE_INFO("[pixelsurf] bake aborted: %s", why);
		BakeActive = false;
		BakeWaiting = false;
		BakeWaitingAtomic.store(false);
		BakeEdges.clear();
		BakeLines.clear();
		BakeEdgeIndex = 0;
		BakeRunningAtomic.store(false);
		BakeEdgesDoneAtomic.store(0);
		BakeEdgesTotalAtomic.store(0);
		BakePiecesDoneAtomic.store(0);
	}

	uint64_t HashGeometry(const mg::Geometry& g)
	{
		uint64_t h = 14695981039346656037ull;
		const auto mix = [&](const void* data, size_t bytes)
			{
				const uint8_t* p = static_cast<const uint8_t*>(data);
				for (size_t i = 0; i < bytes; ++i)
				{
					h ^= p[i];
					h *= 1099511628211ull;
				}
			};
		const uint64_t nv = g.vertices.size();
		mix(&nv, sizeof(nv));
		for (const mg::Vec3& v : g.vertices)
		{
			const float f[3] = { v.x, v.y, v.z };
			mix(f, sizeof(f));
		}
		const uint64_t nt = g.triangles.size();
		mix(&nt, sizeof(nt));
		for (const mg::Triangle& t : g.triangles)
		{
			const uint32_t d[4] = { t.a, t.b, t.c, t.flags };
			mix(d, sizeof(d));
		}
		return h;
	}

	std::string CacheStem(const std::string& map)
	{
		std::string s = map;
		for (char& c : s)
			if (c == '\\')
				c = '/';
		if (s.rfind("maps/", 0) == 0)
			s.erase(0, 5);
		const std::string suffix = "/world_physics.vmdl_c";
		if (s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0)
			s.resize(s.size() - suffix.size());
		for (char& c : s)
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
				c = '_';
		if (s.empty())
			s = "unknown";
		if (s.size() > 128)
			s.resize(128);
		return s;
	}

	std::string CachePath()
	{
		return "C:\\botox-cs2\\maps\\" + MapStem + ".pxlines";
	}

	bool WriteMapCache(const std::vector<Line>& lines)
	{
		CreateDirectoryA("C:\\botox-cs2", nullptr);
		CreateDirectoryA("C:\\botox-cs2\\maps", nullptr);
		const std::string path = CachePath();
		FILE* f = nullptr;
		if (fopen_s(&f, path.c_str(), "wb") != 0 || !f)
		{
			MESSAGE_INFO("[pixelsurf] map cache write failed: %s", path.c_str());
			return false;
		}
		bool ok = true;
		const char magic[4] = { 'B', 'X', 'P', 'X' };
		const uint32_t version = PIXMAP_VERSION;
		const uint32_t nameLen = static_cast<uint32_t>(MapStem.size());
		const uint32_t count = static_cast<uint32_t>((std::min)(lines.size(), static_cast<size_t>(PIXMAP_MAX_LINES)));
		const auto wr = [&](const void* p, size_t n)
			{
				if (ok)
					ok = fwrite(p, 1, n, f) == n;
			};
		wr(magic, 4);
		wr(&version, sizeof(version));
		wr(&MapGeoHash, sizeof(MapGeoHash));
		wr(&nameLen, sizeof(nameLen));
		wr(MapStem.data(), MapStem.size());
		wr(&count, sizeof(count));
		for (uint32_t i = 0; i < count && ok; ++i)
		{
			const float d[6] = { lines[i].From.x, lines[i].From.y, lines[i].From.z, lines[i].To.x, lines[i].To.y, lines[i].To.z };
			const uint8_t ducked = lines[i].Ducked ? 1 : 0;
			wr(d, sizeof(d));
			wr(&ducked, 1);
		}
		fclose(f);
		if (ok)
		{
			MESSAGE_INFO("[pixelsurf] map cache saved: %s (%u lines, hash %016llX)", path.c_str(), count, static_cast<unsigned long long>(MapGeoHash));
		}
		else
		{
			MESSAGE_INFO("[pixelsurf] map cache write failed: %s", path.c_str());
		}
		return ok;
	}

	bool ReadMapCache()
	{
		ClearMapLines();
		if (!MapPrepared || !MapGeoHash || MapStem.empty() || !Variables::Misc::PixelSurfMap)
			return false;
		const std::string path = CachePath();
		FILE* f = nullptr;
		if (fopen_s(&f, path.c_str(), "rb") != 0 || !f)
		{
			MESSAGE_INFO("[pixelsurf] no map cache for %s (%s) - live scan / bake", MapStem.c_str(), path.c_str());
			return false;
		}
		char magic[4] = {};
		uint32_t version = 0, nameLen = 0, count = 0;
		uint64_t hash = 0;
		bool ok = fread(magic, 1, 4, f) == 4 && std::memcmp(magic, "BXPX", 4) == 0;
		ok = ok && fread(&version, sizeof(version), 1, f) == 1 && version == PIXMAP_VERSION;
		ok = ok && fread(&hash, sizeof(hash), 1, f) == 1;
		ok = ok && fread(&nameLen, sizeof(nameLen), 1, f) == 1 && nameLen <= 128;
		std::string stem;
		if (ok)
		{
			stem.resize(nameLen);
			ok = fread(stem.data(), 1, nameLen, f) == nameLen;
		}
		ok = ok && stem == MapStem && hash == MapGeoHash;
		ok = ok && fread(&count, sizeof(count), 1, f) == 1 && count <= PIXMAP_MAX_LINES;
		std::vector<Line> lines;
		if (ok)
		{
			lines.reserve(count);
			for (uint32_t i = 0; i < count && ok; ++i)
			{
				float d[6];
				uint8_t ducked = 0;
				ok = fread(d, sizeof(d), 1, f) == 1 && fread(&ducked, 1, 1, f) == 1;
				if (ok)
				{
					Line line;
					line.From = Vector3D(d[0], d[1], d[2]);
					line.To = Vector3D(d[3], d[4], d[5]);
					line.Ducked = ducked != 0;
					lines.push_back(line);
				}
			}
		}
		fclose(f);
		if (!ok)
		{
			MESSAGE_INFO("[pixelsurf] map cache stale/invalid for %s (hash mismatch or corrupt) - live scan / bake", MapStem.c_str());
			return false;
		}
		AcquireSRWLockExclusive(&LinesLock);
		MapDrawn.swap(lines);
		ReleaseSRWLockExclusive(&LinesLock);
		MapLoaded = true;
		MapLoadedAtomic.store(true);
		MapLineCountAtomic.store(static_cast<int>(MapDrawn.size()));
		MESSAGE_INFO("[pixelsurf] map cache loaded: %s (%zu lines, hash %016llX)", path.c_str(), MapDrawn.size(), static_cast<unsigned long long>(MapGeoHash));
		return true;
	}

	void EnsureMapCacheInternal()
	{
		if (!PixelWanted())
			return;
		const auto snapshot = mg::ResourceSnapshotNow();
		const std::shared_ptr<const mg::PreparedGeometry> prepared =
			snapshot && snapshot->status == mg::RuntimeStatus::Ready ? snapshot->prepared : nullptr;
		if (prepared == MapPrepared)
		{
			if (Variables::Misc::PixelSurfMap && !MapLoaded && !MapCacheTried && !BakeActive && !BakeWaiting && MapPrepared)
			{
				MapCacheTried = true;
				ReadMapCache();
			}
			return;
		}

		if (BakeActive)
			AbortBake("map geometry changed");

		MapPrepared = prepared;
		MapGeoHash = 0;
		MapStem.clear();
		MapCacheTried = false;
		ClearMapLines();
		if (!prepared || !prepared->geometry)
			return;

		MapGeoHash = HashGeometry(*prepared->geometry);
		MapStem = CacheStem(snapshot->map);
		MESSAGE_INFO("[pixelsurf] map geometry %s: %zu tris, hash %016llX", MapStem.c_str(), prepared->geometry->triangles.size(),
			static_cast<unsigned long long>(MapGeoHash));
		if (Variables::Misc::PixelSurfMap)
		{
			MapCacheTried = true;
			ReadMapCache();
		}
	}

	int32_t Quantize(float value, float scale)
	{
		return static_cast<int32_t>(std::lround(static_cast<double>(value) * static_cast<double>(scale)));
	}

	void BuildBakeEdges(const mg::Geometry& g)
	{
		BakeEdges.clear();
		BakeEdgeIndex = 0;
		BakeSkippedEdges = 0;
		BakeCandidateEdges = 0;
		BakeOutsidePlayable = 0;
		const size_t reserve_edges = (std::min)(g.triangles.size() / 2 + 16, static_cast<size_t>(200000));
		BakeEdges.reserve(reserve_edges);
		std::unordered_set<BakeKey, BakeKeyHash> seen;
		seen.reserve(reserve_edges);

		for (const mg::Triangle& t : g.triangles)
		{
			if (!(t.flags & (mg::Solid | mg::PlayerClip)) || (t.flags & mg::Approximation))
				continue;
			if (t.a >= g.vertices.size() || t.b >= g.vertices.size() || t.c >= g.vertices.size())
				continue;

			Vector3D c[3] = { Vector3D(g.vertices[t.a].x, g.vertices[t.a].y, g.vertices[t.a].z),
				Vector3D(g.vertices[t.b].x, g.vertices[t.b].y, g.vertices[t.b].z),
				Vector3D(g.vertices[t.c].x, g.vertices[t.c].y, g.vertices[t.c].z) };
			Vector3D n = Cross(Sub(c[1], c[0]), Sub(c[2], c[0]));
			const float size = Length(n);
			if (!(size > 1e-6f) || !std::isfinite(size))
				continue;
			n = Vector3D(n.x / size, n.y / size, n.z / size);
			if (std::fabs(n.z) > 0.001f)
				continue;
			const float flat = std::hypot(n.x, n.y);
			if (!(flat > 0.5f))
				continue;
			n = Vector3D(n.x / flat, n.y / flat, 0.f);

			for (int i = 0; i < 3; ++i)
			{
				Vector3D a = c[i], b = c[(i + 1) % 3], third = c[(i + 2) % 3];
				if (std::fabs(a.z - b.z) > 0.02f)
					continue;
				if (!(third.z > a.z + 0.05f || third.z < a.z - 0.05f))
					continue;
				const bool top = third.z < a.z - 0.05f;
				Vector3D dir = Sub(b, a);
				dir.z = 0.f;
				const float len = Length(dir);
				if (len < PIECE)
					continue;
				dir = Vector3D(dir.x / len, dir.y / len, 0.f);

				if (b.x < a.x - 1e-4f || (std::fabs(b.x - a.x) <= 1e-4f && (b.y < a.y - 1e-4f || (std::fabs(b.y - a.y) <= 1e-4f && b.z < a.z))))
				{
					std::swap(a, b);
					dir = Vector3D(-dir.x, -dir.y, 0.f);
				}

				++BakeCandidateEdges;
				if (PlayFilterActive && !PointPlayable(Add(a, dir, len * 0.5f)))
				{
					++BakeOutsidePlayable;
					continue;
				}

				BakeKey key{ { Quantize(a.x, 100.f), Quantize(a.y, 100.f), Quantize(a.z, 100.f), Quantize(b.x, 100.f), Quantize(b.y, 100.f),
					Quantize(b.z, 100.f), Quantize(n.x, 1000.f), Quantize(n.y, 1000.f) } };
				if (!seen.insert(key).second)
					continue;

				BakeEdge edge;
				edge.LipData.A = a;
				edge.LipData.B = b;
				edge.LipData.Dir = dir;
				edge.LipData.Normal = n;
				edge.LipData.Face = static_cast<double>(n.x) * a.x + static_cast<double>(n.y) * a.y;
				edge.LipData.Lean = 0.f;
				edge.LipData.Top = top;
				edge.LipData.Length = len;
				edge.LipData.Pieces = std::clamp(static_cast<int>(std::ceil(len / PIECE)), 1, 512);
				edge.Stand.assign(edge.LipData.Pieces, Untested);
				edge.Duck.assign(edge.LipData.Pieces, Untested);
				BakeEdges.push_back(std::move(edge));
			}
		}
	}

	bool ProbeBakeLip(const Lip& lip, const LegSurf::World& w)
	{
		// a low probe box (2 u tall) just above / below the edge: enough to touch the wall face without
		// hitting the floor or a ceiling (the full 72 u hull would fail near low crates)
		const float probe_top = 2.f;
		const Vector3D mins(-HALF_WIDTH, -HALF_WIDTH, 0.f), maxs(HALF_WIDTH, HALF_WIDTH, probe_top);
		const float at = std::clamp(lip.Length * 0.5f, 0.5f, (std::max)(lip.Length - 0.5f, 0.5f));
		const float line_z = lip.A.z;
		const float z = lip.Top ? line_z - probe_top - 0.05f : line_z + 0.05f;
		Vector3D from = Beside(lip, at, 0.25f);
		Vector3D to = Beside(lip, at, -0.25f);
		from.z = to.z = z;
		CGameTrace trace{};
		if (!LegSurf::TraceHull(w, from, to, mins, maxs, trace))
			return false;
		if (StartSolid(trace) || !(trace.Fraction < 1.f))
			return false;
		if (Dot(trace.Normal, lip.Normal) < 0.5f)
			return false;
		const float gap = 0.25f - 0.5f * trace.Fraction;
		return gap >= 0.f && gap < 0.2f;
	}

	bool OrientBakeLip(Lip& lip, const LegSurf::World& w)
	{
		if (ProbeBakeLip(lip, w))
			return true;
		lip.Normal = Vector3D(-lip.Normal.x, -lip.Normal.y, 0.f);
		lip.Face = static_cast<double>(lip.Normal.x) * lip.A.x + static_cast<double>(lip.Normal.y) * lip.A.y;
		return ProbeBakeLip(lip, w);
	}

	void EmitBakeEdgeLines(const BakeEdge& edge)
	{
		const auto kindAt = [&](int piece) -> uint8_t
			{
				if (edge.Stand[piece] != Carries && edge.Duck[piece] != Carries)
					return 0;
				if (PlayFilterActive)
				{
					const float at = (std::min)((static_cast<float>(piece) + 0.5f) * PIECE, edge.LipData.Length);
					if (!PointPlayable(Add(edge.LipData.A, edge.LipData.Dir, at)))
						return 0;
				}
				if (edge.Stand[piece] == Carries)
					return 1;
				if (edge.Duck[piece] == Carries)
					return 2;
				return 0;
			};
		for (int piece = 0; piece < edge.LipData.Pieces;)
		{
			const uint8_t what = kindAt(piece);
			const int first = piece;
			while (piece < edge.LipData.Pieces && kindAt(piece) == what)
				++piece;
			if (!what)
				continue;
			Line line;
			const float fromAt = (std::min)(static_cast<float>(first) * PIECE, edge.LipData.Length);
			const float toAt = (std::min)(static_cast<float>(piece) * PIECE, edge.LipData.Length);
			line.From = Add(Add(edge.LipData.A, edge.LipData.Dir, fromAt), edge.LipData.Normal, PIXMAP_OFFSET);
			line.To = Add(Add(edge.LipData.A, edge.LipData.Dir, toAt), edge.LipData.Normal, PIXMAP_OFFSET);
			line.Ducked = what == 2;
			BakeLines.push_back(line);
		}
	}

	void FinishBake()
	{
		const ULONGLONG elapsed = GetTickCount64() - BakeStartedAt;
		const size_t edges = BakeEdges.size();
		const int pieces = BakePiecesDoneAtomic.load();
		const size_t lines = BakeLines.size();
		AcquireSRWLockExclusive(&LinesLock);
		MapDrawn.swap(BakeLines);
		ReleaseSRWLockExclusive(&LinesLock);
		BakeLines.clear();
		MapLoaded = true;
		MapCacheTried = true;
		MapLoadedAtomic.store(true);
		MapLineCountAtomic.store(static_cast<int>(lines));
		WriteMapCache(MapDrawn);
		BakeActive = false;
		BakeWaiting = false;
		BakeWaitingAtomic.store(false);
		BakeEdges.clear();
		BakeEdgeIndex = 0;
		BakeRunningAtomic.store(false);
		BakeEdgesDoneAtomic.store(static_cast<int>(edges));
		BakeEdgesTotalAtomic.store(static_cast<int>(edges));
		MESSAGE_INFO("[pixelsurf] bake done: %zu edges (%d skipped), %d pieces, %zu lines in %llu ms", edges, BakeSkippedEdges, pieces, lines,
			static_cast<unsigned long long>(elapsed));
	}

	void StartBakeNow()
	{
		const double began = Milliseconds();
		CollectPlayableFilter();
		BuildBakeEdges(*MapPrepared->geometry);
		BakeLines.clear();
		BakeEdgeIndex = 0;
		BakeActive = true;
		BakeWaiting = false;
		BakeWaitingAtomic.store(false);
		BakeStartedAt = GetTickCount64();
		BakeLogAt = 0;
		BakeRunningAtomic.store(true);
		BakeEdgesTotalAtomic.store(static_cast<int>(BakeEdges.size()));
		BakeEdgesDoneAtomic.store(0);
		BakePiecesDoneAtomic.store(0);
		MESSAGE_INFO("[pixelsurf] bake started: %s geometry %zu tris -> %zu edges (%zu candidates, %zu outside playable) (%.2f ms)",
			MapStem.c_str(), MapPrepared->geometry->triangles.size(), BakeEdges.size(), BakeCandidateEdges, BakeOutsidePlayable, Milliseconds() - began);
		if (BakeEdges.empty())
			FinishBake();
	}

	void TickBakeInternal()
	{
		if (!PixelWanted())
		{
			if (BakeActive || BakeWaiting)
				AbortBake("pixel surf lines off");
			BakeRequested.store(false);
			return;
		}
		EnsureMapCacheInternal();
		if (BakeRequested.exchange(false))
		{
			if (BakeActive || BakeWaiting)
			{
				MESSAGE_INFO("[pixelsurf] bake already running");
			}
			else
			{
				BakeWaiting = true;
				BakeWaitingAtomic.store(true);
				BakeRunningAtomic.store(true);
				MESSAGE_INFO("[pixelsurf] bake requested for %s", MapStem.empty() ? "current map" : MapStem.c_str());
			}
		}
		if (BakeWaiting)
		{
			if (!MapPrepared || !MapPrepared->geometry)
			{
				static ULONGLONG lastWaitLog = 0;
				const ULONGLONG now = GetTickCount64();
				if (now - lastWaitLog > 3000)
				{
					lastWaitLog = now;
					const auto snapshot = mg::ResourceSnapshotNow();
					if (snapshot && snapshot->status == mg::RuntimeStatus::Ready)
					{
						MESSAGE_INFO("[pixelsurf] bake waiting for map geometry (ready, no world geometry)");
					}
					else
					{
						MESSAGE_INFO("[pixelsurf] bake waiting for map geometry (status %d: %s)", snapshot ? static_cast<int>(snapshot->status) : -1,
							snapshot ? snapshot->message.c_str() : "no snapshot");
					}
				}
				return;
			}
			StartBakeNow();
			if (!BakeActive)
				return;
		}
		if (!BakeActive)
			return;

		C_CSPlayerPawn* pawn = Globals::LocalPlayerPawn;
		if (!pawn || !pawn->IsEntityAlive())
			return;
		const uintptr_t pawnBits = reinterpret_cast<uintptr_t>(pawn);
		const uintptr_t services = TrickCore::Read<uintptr_t>(pawnBits, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (!services)
			return;
		LegSurf::World w;
		if (!LegSurf::BuildWorld(pawnBits, services, w))
			return;
		w.Times = LegSurf::GameTimes{};
		w.AccelMult = 1.f;

		const double until = Milliseconds() + BAKE_SLICE_MS;
		while (BakeEdgeIndex < BakeEdges.size())
		{
			if (Milliseconds() >= until)
				break;
			BakeEdge& edge = BakeEdges[BakeEdgeIndex];
			if (!edge.Oriented)
			{
				if (!OrientBakeLip(edge.LipData, w))
				{
					++BakeSkippedEdges;
					++BakeEdgeIndex;
					BakeEdgesDoneAtomic.store(static_cast<int>(BakeEdgeIndex));
					continue;
				}
				edge.Oriented = true;
			}

			bool complete = true;
			while (edge.NextPiece < edge.LipData.Pieces)
			{
				if (Milliseconds() >= until)
				{
					complete = false;
					break;
				}
				const int piece = edge.NextPiece;
				if (edge.Stand[piece] == Untested)
				{
					const uint8_t result = TryPixelPiece(edge.LipData, piece, false, w, Milliseconds() + BAKE_PIECE_MS, true);
					if (result == Untested)
					{
						complete = false;
						break;
					}
					edge.Stand[piece] = result;
					BakePiecesDoneAtomic.fetch_add(1);
					if (result == Carries)
					{
						edge.Duck[piece] = Carries;
						++edge.NextPiece;
						continue;
					}
				}
				if (edge.Duck[piece] == Untested)
				{
					const uint8_t result = TryPixelPiece(edge.LipData, piece, true, w, Milliseconds() + BAKE_PIECE_MS, true);
					if (result == Untested)
					{
						complete = false;
						break;
					}
					edge.Duck[piece] = result;
					BakePiecesDoneAtomic.fetch_add(1);
				}
				++edge.NextPiece;
			}
			if (!complete)
				break;
			EmitBakeEdgeLines(edge);
			++BakeEdgeIndex;
			BakeEdgesDoneAtomic.store(static_cast<int>(BakeEdgeIndex));
		}

		const ULONGLONG now = GetTickCount64();
		if (now - BakeLogAt > 1000)
		{
			BakeLogAt = now;
			MESSAGE_INFO("[pixelsurf] bake: %zu / %zu edges, %d pieces, %zu lines, %.1f s", BakeEdgeIndex, BakeEdges.size(), BakePiecesDoneAtomic.load(),
				BakeLines.size(), static_cast<double>(now - BakeStartedAt) / 1000.0);
		}
		if (BakeEdgeIndex >= BakeEdges.size())
			FinishBake();
	}

	void DrawPixelLineStyled(const Line& line, bool simple)
	{
		const Colors color = simple ? Colors(255, 255, 255, 255) : line.Ducked ? Colors(90, 170, 255, 255) : Colors(91, 214, 128, 255);
		const Vector3D delta = Sub(line.To, line.From);
		const float length = Length(delta);
		if (length < 0.1f)
			return;
		const int pieces = std::clamp(static_cast<int>(length / 16.f) + 1, 1, 64);
		for (int i = 0; i < pieces; ++i)
		{
			const Vector3D a = Add(line.From, delta, static_cast<float>(i) / static_cast<float>(pieces));
			const Vector3D b = Add(line.From, delta, static_cast<float>(i + 1) / static_cast<float>(pieces));
			if (simple)
				DrawPlainLine(a, b, color, 1.5f);
			else
				DrawWorldLine(a, b, color, 3.f);
		}
	}
}

namespace HeadLips
{
	bool Lip::Good(int piece, bool ducked) const
	{
		const std::vector<uint8_t>& states = States(ducked);
		if (piece < 0 || piece >= Pieces)
			return false;
		if (states[piece] == Carries || states[piece] == Untested)
			return true;
		return states[piece] == No && piece > 0 && piece + 1 < Pieces && states[piece - 1] == Carries && states[piece + 1] == Carries;
	}

	bool Lip::Any(bool ducked) const
	{
		for (uint8_t state : States(ducked))
			if (state == Carries)
				return true;
		return false;
	}

	void Lip::Range(double position, bool ducked, double& from, double& to) const
	{
		const std::vector<uint8_t>& states = States(ducked);
		int first = std::clamp(static_cast<int>(position / PIECE), 0, (std::max)(Pieces - 1, 0));
		while (first < Pieces && (!Good(first, ducked) || states[first] == Untested))
			++first;
		if (first >= Pieces)
		{
			from = to = 0.0;
			return;
		}

		int last = first;
		while (Good(first - 1, ducked))
			--first;
		while (Good(last + 1, ducked))
			++last;

		from = static_cast<double>(first) * PIECE;
		to = (std::min)(static_cast<double>(last + 1) * PIECE, static_cast<double>(Length));
	}

	void Reset()
	{
		Walls.clear();
		Tries.clear();
		HullsRead = false;
		++WallsVersion;
		HaveGround = false;
		AcquireSRWLockExclusive(&LinesLock);
		Drawn.clear();
		PixelDrawn.clear();
		ReleaseSRWLockExclusive(&LinesLock);
		PixelBuilding = PixelRound{};
		PixelQueue.clear();
		PixelDirty = false;
	}


	bool Holds(const Lip& lip, int piece, bool ducked)
	{
		int sample = 0;
		return TryPiece(lip, piece, ducked, SAMPLES * 3, sample, DBL_MAX) == Carries;
	}

	void See(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, const Vector3D& origin)
	{
		Note(hit, start, end, HALF_WIDTH, origin);
	}

	void Update(const Vector3D& origin, bool onGround, float top, bool headWork)
	{
		if (!Finite(origin))
			return;
		if (PixelWanted())
			EnsureMapCacheInternal();

		if (onGround || !HaveGround)
		{
			HeadZ = origin.z + top;
			GroundZ = origin.z;
			GroundAt = origin;
			HaveGround = true;
		}

		const ULONGLONG now = GetTickCount64();
		for (size_t i = 0; i < Walls.size();)
		{
			if (Walls[i].Mesh != HULLS && now - Walls[i].Seen > WALL_LIFE)
			{
				Keep(Walls[i]);
				Walls.erase(Walls.begin() + i);
				++WallsVersion;
			}
			else
				++i;
		}

		const double began = Milliseconds();
		// 32 directions, at the middle, the head and where a jump brings it: overhanging walls begin there
		const Vector3D boxMin(-2.f, -2.f, -2.f), boxMax(2.f, 2.f, 2.f);
		const float heights[4] = { 40.f, 80.f, 112.f, 150.f };
		for (float height : heights)
		{
			const float angle = static_cast<float>(ScanStep % 32) * 11.25f * DEG_TO_RAD;
			const Vector3D start(origin.x, origin.y, origin.z + height);
			const float far_ = (std::max)(SCAN_REACH, ScanDistance());
			const Vector3D end(start.x + cosf(angle) * far_, start.y + sinf(angle) * far_, start.z);

			CGameTrace trace{};
			TraceHull("head surf walls", start, end, boxMin, boxMax, trace);
			Note(trace, start, end, 2.f, origin);
		}
		++ScanStep;

		const double traced = Milliseconds();
		const bool recollect = !HullsRead || std::fabs(origin.x - HullAt.x) >= HULL_RECOLLECT || std::fabs(origin.y - HullAt.y) >= HULL_RECOLLECT ||
			std::fabs(origin.z - HullAt.z) >= HULL_RECOLLECT;
		CollectHulls(origin);
		const double collected = Milliseconds();
		if (headWork)
			TestLips(origin);
		const double tested = Milliseconds();

		if (headWork && Variables::Misc::HeadSurfLines && (Building.Active || now - LinesTime > 100) && BuildLines(origin, top < 63.f))
			LinesTime = now;
		if (PixelWanted())
		{
			if (!(Variables::Misc::PixelSurfMap && MapLoaded))
			{
				TestPixels(origin);
				if (PixelBuilding.Active || PixelDirty || now - PixelLinesTime > 100)
				{
					if (BuildPixelLines(origin, top < 63.f))
						PixelLinesTime = now;
				}
			}
		}
		const double done = Milliseconds();
		static ULONGLONG told = 0;
		if (done - began > 1.5 && now - told > 250)
		{
			told = now;
			MESSAGE_INFO("[headsurf] lip scan %.2f ms: traces %.2f, hulls %.2f%s, tests %.2f, lines %.2f, %zu walls (%zu of hulls)", done - began, traced - began,
				collected - traced, recollect ? " (read again)" : "", tested - collected, done - tested, Walls.size(),
				static_cast<size_t>(std::count_if(Walls.begin(), Walls.end(), [](const Wall& wall) { return wall.Mesh == HULLS; })));
		}
	}

	void Find(float normalX, float normalY, double face, const Vector3D& origin, float top, std::vector<Rail>& rails)
	{
		rails.clear();
		const bool ducked = top < 63.f;
		std::vector<Rail> unknown;   // top edges not known to hold yet: only when nothing else is there (they split the tries)

		for (const Wall& wall : Walls)
		{
			if (wall.Normal.x * normalX + wall.Normal.y * normalY < 0.9995f)
				continue;

			for (const Lip& lip : wall.Lips)
			{
				if (std::fabs(lip.Face - face) > 0.1)
					continue;

				// a leaning face's lip is in its own wall and in the level one of the contact at its edge
				if (lip.Lean > 0.f && std::any_of(rails.begin(), rails.end(), [&](const Rail& other)
					{ return other.pLip->Lean > 0.f && Length(Sub(other.pLip->A, lip.A)) < 0.01f && Length(Sub(other.pLip->B, lip.B)) < 0.01f; }))
					continue;

				Rail rail;
				rail.pLip = &lip;
				rail.Inside = static_cast<double>(origin.z) + top - lip.A.z;
				rail.Position = (static_cast<double>(origin.x) - lip.A.x) * lip.Dir.x + (static_cast<double>(origin.y) - lip.A.y) * lip.Dir.y + ContactAlong(lip);

				// the hull overlaps it
				if (rail.Inside < -64.0 || rail.Inside > 72.0 || rail.Position < -HALF_WIDTH || rail.Position > lip.Length + HALF_WIDTH)
					continue;

				const int piece = std::clamp(static_cast<int>(rail.Position / PIECE), 0, (std::max)(lip.Pieces - 1, 0));
				if (lip.States(ducked)[piece] == Blocked)
					continue;

				if (lip.Top && !lip.Any(ducked))
					unknown.push_back(rail);
				else
					rails.push_back(rail);
			}
		}

		if (rails.empty())
			rails.swap(unknown);
		std::sort(rails.begin(), rails.end(), [](const Rail& a, const Rail& b) { return a.Inside < b.Inside; });
	}

	void Near(const Vector3D& origin, float top, std::vector<Side>& sides)
	{
		sides.clear();
		const bool ducked = top < 63.f;

		for (const Wall& wall : Walls)
		{
			const double support = (std::fabs(static_cast<double>(wall.Normal.x)) + std::fabs(static_cast<double>(wall.Normal.y))) * HALF_WIDTH;
			const double level = static_cast<double>(wall.Normal.x) * origin.x + static_cast<double>(wall.Normal.y) * origin.y;
			for (const Lip& lip : wall.Lips)
			{
				const double gap = level - lip.Face - support;
				if (gap < 0.0003 || gap > 0.25)
					continue;

				const double inside = static_cast<double>(origin.z) + top - lip.A.z;
				if (inside < -0.03 || inside > 6.0)
					continue;

				const double position = (static_cast<double>(origin.x) - lip.A.x) * lip.Dir.x + (static_cast<double>(origin.y) - lip.A.y) * lip.Dir.y + ContactAlong(lip);
				if (position < -2.0 || position > lip.Length + 2.0)
					continue;

				const int piece = std::clamp(static_cast<int>(position / PIECE), 0, lip.Pieces - 1);
				if (!lip.Good(piece, ducked))
					continue;

				Side side;
				side.NormalX = wall.Normal.x;
				side.NormalY = wall.Normal.y;
				side.Face = lip.Face + support;
				side.Lean = lip.Lean;
				sides.push_back(side);
				break;
			}
		}
	}

	bool Coming(const Vector3D& origin, const Vector3D& velocity, float top, float gravity, Side& side)
	{
		constexpr int TICKS = 32;
		const bool ducked = top < 63.f;
		double best = 1e9;

		for (const Wall& wall : Walls)
		{
			const double support = (std::fabs(static_cast<double>(wall.Normal.x)) + std::fabs(static_cast<double>(wall.Normal.y))) * HALF_WIDTH;
			const double level = static_cast<double>(wall.Normal.x) * origin.x + static_cast<double>(wall.Normal.y) * origin.y;
			for (const Lip& lip : wall.Lips)
			{
				const double gap = level - lip.Face - support;
				if (gap < -0.02 || gap > COMING_REACH || !lip.Any(ducked))
					continue;

				double inside = static_cast<double>(origin.z) + top - lip.A.z;
				if (inside < -64.0 || inside > 160.0)
					continue;

				double position = (static_cast<double>(origin.x) - lip.A.x) * lip.Dir.x + (static_cast<double>(origin.y) - lip.A.y) * lip.Dir.y + ContactAlong(lip);
				const double along = static_cast<double>(velocity.x) * lip.Dir.x + static_cast<double>(velocity.y) * lip.Dir.y;
				const double across = static_cast<double>(velocity.x) * wall.Normal.x + static_cast<double>(velocity.y) * wall.Normal.y;
				double up = velocity.z;

				for (int tick = 1; tick <= TICKS; ++tick)
				{
					const double before = inside;
					up -= gravity * TICK_F;
					inside += (up + gravity * TICK_F * 0.5) * TICK_F;
					position += along * TICK_F;
					if (!(before >= 0.0 && inside < 0.0))
						continue;

					// only to a place that is known to hold
					{
						const int piece = std::clamp(static_cast<int>(position / PIECE), 0, lip.Pieces - 1);
						const std::vector<uint8_t>& states = lip.States(ducked);
						bool known = false;
						for (int k = (std::max)(piece - 2, 0); k <= (std::min)(piece + 2, lip.Pieces - 1); ++k)
							known = known || states[k] == Carries;
						if (!known)
							break;
					}

					// the place it comes to, or one the player can still be slowed down or sped up to
					const double slack = 4.0 + (std::min)(0.25 * tick * tick, 24.0);
					double from, to;
					lip.Range(std::clamp(position, 0.0, static_cast<double>(lip.Length)), ducked, from, to);
					if (to > from && position > from - slack && position < to + slack)
					{
						// what a key brings toward the wall in that time
						const double reach = 0.05 + (std::max)(-across * TICK_F * tick, 0.0) + (std::min)(0.36 * tick, 0.09 * tick * tick + 0.2);
						const double cost = tick + gap * 2.0;
						if (gap < reach && cost < best)
						{
							best = cost;
							side.NormalX = wall.Normal.x;
							side.NormalY = wall.Normal.y;
							side.Face = lip.Face + support;
							side.Lean = lip.Lean;
						}
					}
					break;
				}
			}
		}

		return best < 1e8;
	}

	void Draw()
	{
		std::vector<Line> lines;
		AcquireSRWLockShared(&LinesLock);
		lines = Drawn;
		ReleaseSRWLockShared(&LinesLock);

		for (const Line& line : lines)
		{
			const bool simple = Variables::Misc::HeadSurfSimple;
			Colors color = simple ? Colors(255, 255, 255, 255) : line.Ducked ? Colors(90, 170, 255, 255) : Colors(91, 214, 128, 255);

			// in short pieces: one that leaves the screen does not take the rest with it
			const Vector3D delta = Sub(line.To, line.From);
			const float length = Length(delta);
			if (length < 0.1f)
				continue;

			const int pieces = std::clamp(static_cast<int>(length / 16.f) + 1, 1, 64);
			for (int i = 0; i < pieces; ++i)
			{
				const Vector3D a = Add(line.From, delta, static_cast<float>(i) / static_cast<float>(pieces));
				const Vector3D b = Add(line.From, delta, static_cast<float>(i + 1) / static_cast<float>(pieces));
				if (simple)
					DrawPlainLine(a, b, color, 1.5f);
				else
					DrawWorldLine(a, b, color, 3.f);
			}
		}
	}

	void DrawPixel()
	{
		if (!Variables::Misc::PixelSurf || !Variables::Misc::PixelSurfLines)
			return;
		const bool simple = Variables::Misc::PixelSurfSimple;
		if (Variables::Misc::PixelSurfMap && MapLoaded)
		{
			AcquireSRWLockShared(&LinesLock);
			for (const Line& line : MapDrawn)
				DrawPixelLineStyled(line, simple);
			ReleaseSRWLockShared(&LinesLock);
			return;
		}
		std::vector<Line> lines;
		AcquireSRWLockShared(&LinesLock);
		lines = PixelDrawn;
		ReleaseSRWLockShared(&LinesLock);
		for (const Line& line : lines)
			DrawPixelLineStyled(line, simple);
	}

	bool PixelMapActive()
	{
		return Variables::Misc::PixelSurfMap && MapLoaded && PixelWanted();
	}

	void EnsureMapCache() { EnsureMapCacheInternal(); }
	void TickBake() { TickBakeInternal(); }
	void RequestPixelBake() { BakeRequested.store(true); }

	PixelMapStatus GetPixelMapStatus()
	{
		PixelMapStatus status;
		status.Loaded = MapLoadedAtomic.load();
		status.Baking = BakeRunningAtomic.load();
		status.Waiting = BakeWaitingAtomic.load();
		status.EdgesDone = BakeEdgesDoneAtomic.load();
		status.EdgesTotal = BakeEdgesTotalAtomic.load();
		status.Lines = MapLineCountAtomic.load();
		return status;
	}
}
