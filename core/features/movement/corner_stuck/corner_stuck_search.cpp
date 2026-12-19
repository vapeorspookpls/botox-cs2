#include "corner_stuck_search.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace LegSurf;

namespace
{
	constexpr float VERTICAL_NZ = 0.01f;   // a wall triangle's normal z at most
	constexpr float SAME_XY = 0.01f;       // an edge is vertical when its ends are this close flat
	constexpr float MIN_EDGE = 1.f;
	constexpr float MIN_OVERLAP = 4.f;     // corner edge and hull share this much height
	constexpr float FACES_APART = 0.95f;   // normal dot: two faces, not one face cut in two (nor a sheet's two sides at -0.95)

	LegSurf::Plan Press(float yaw, bool duck, int cut)
	{
		LegSurf::Plan p;
		p.Type = cut ? 2 : 1;
		p.N = cut;
		p.Fwd0 = true;
		p.Fwd1 = false;
		p.Yaw0 = p.Yaw1 = Norm180(yaw);
		p.Duck = duck;
		return p;
	}

	bool Late(double untilMs)
	{
		return untilMs > 0.0 && AirModel::Clock() >= untilMs;
	}

	// inside corners: the walls that stop the hull (flat sweeps all round), every two of them that hold, the place where it touches both
	void FindInner(const World& w, const Body& b, float reach, std::vector<CornerStuck::Corner>& out)
	{
		constexpr int SWEEPS = 16, TESTED = 12, KEPT = 4;
		constexpr float SKIN = 1.f / 32.f;     // the cast stops the hull this far off a wall
		struct Wall
		{
			float Nx, Ny, D;                   // hull origin . n while it touches
		};
		const Vector3D& o = b.P.Origin;
		const Vector3D& v = b.P.Velocity;
		// the lock needs the tick's middle vz under this share of the speed into the walls; falling, it only gets worse
		const float speed = (std::max)(w.Rules.AirWishSpeed, std::hypot(v.x, v.y));
		const auto canLock = [&](float cosine) { return CornerStuck::InnerHolds(w, b.P.Ducked, cosine) && v.z - w.Rules.Gravity / 128.f >= -speed * std::sqrt(0.5f * cosine * (1.f - cosine)); };
		if (!canLock(0.5f))
			return;
		const Vector3D mins(-w.HullHalf, -w.HullHalf, 0.f), maxs(w.HullHalf, w.HullHalf, b.P.Ducked ? 54.f : w.Rules.Maxs.z);
		const size_t before = out.size();
		Wall walls[SWEEPS];
		int count = 0;
		const auto sweep = [&](const Vector3D& from, float dx, float dy, Wall& hit)
			{
				CGameTrace tr{};
				if (!TraceHull(w, from, Vector3D(from.x + dx, from.y + dy, from.z), mins, maxs, tr) || !(tr.Fraction < 1.f) || TrickCore::StartSolid(tr) || std::fabs(tr.Normal.z) > VERTICAL_NZ)
					return false;
				const float flat = std::hypot(tr.Normal.x, tr.Normal.y);
				hit.Nx = tr.Normal.x / flat;
				hit.Ny = tr.Normal.y / flat;
				hit.D = (from.x + dx * tr.Fraction) * hit.Nx + (from.y + dy * tr.Fraction) * hit.Ny - SKIN;
				return true;
			};
		for (int i = 0; i < SWEEPS; ++i)
		{
			const float a = 6.2831853f / SWEEPS * i;
			Wall hit;
			if (sweep(o, std::cos(a) * reach, std::sin(a) * reach, hit) &&
				std::none_of(walls, walls + count, [&](const Wall& k) { return k.Nx * hit.Nx + k.Ny * hit.Ny > 0.999f && std::fabs(k.D - hit.D) < 0.1f; }))
				walls[count++] = hit;
		}

		// where the hull touches both walls
		const auto corner = [&](const Wall& A, const Wall& B)
			{
				const float det = A.Nx * B.Ny - A.Ny * B.Nx, len = std::hypot(A.Nx + B.Nx, A.Ny + B.Ny);
				const auto meet = [&](float a, float e) { return Vector3D((a * B.Ny - e * A.Ny) / det, (A.Nx * e - B.Nx * a) / det, o.z); };
				const auto support = [&](const Wall& k) { return w.HullHalf * (std::fabs(k.Nx) + std::fabs(k.Ny)); };
				const Vector3D touch = meet(A.D, B.D), line = meet(A.D - support(A), B.D - support(B));
				CornerStuck::Corner c;
				c.Inner = true;
				c.P = line;
				c.NAx = A.Nx; c.NAy = A.Ny;
				c.NBx = B.Nx; c.NBy = B.Ny;
				c.ZLo = o.z; c.ZHi = o.z + maxs.z;
				c.Bx = (A.Nx + B.Nx) / len;
				c.By = (A.Ny + B.Ny) / len;
				c.Vx = line.x - touch.x;
				c.Vy = line.y - touch.y;
				c.Dist = CornerStuck::EdgeDist(o, c);
				return c;
			};
		std::vector<CornerStuck::Corner> found;
		for (int i = 0; i < count; ++i)
			for (int j = i + 1; j < count; ++j)
			{
				if (!canLock(walls[i].Nx * walls[j].Nx + walls[i].Ny * walls[j].Ny))
					continue;
				const CornerStuck::Corner c = corner(walls[i], walls[j]);
				if (c.Dist <= reach)
					found.push_back(c);
			}
		std::sort(found.begin(), found.end(), [](const CornerStuck::Corner& x, const CornerStuck::Corner& y) { return x.Dist < y.Dist; });
		for (size_t i = 0; i < found.size() && i < TESTED && out.size() < before + KEPT; ++i)
		{
			// room for the hull there, and each wall still in front of it half a unit along, away from the other one (an outer bend has air there).
			// Their places again from these: a hull within SKIN of a wall reads it up to SKIN too far
			const CornerStuck::Corner& c = found[i];
			const Vector3D at(c.P.x - c.Vx + c.Bx * 0.1f, c.P.y - c.Vy + c.By * 0.1f, o.z);
			const auto wall = [&](float nx, float ny, float ox, float oy, Wall& hit)
				{
					const float s = -ny * ox + nx * oy > 0.f ? 0.5f : -0.5f;
					return sweep(Vector3D(at.x - ny * s, at.y + nx * s, at.z), nx * -0.25f, ny * -0.25f, hit) && hit.Nx * nx + hit.Ny * ny > 0.999f;
				};
			CGameTrace tr{};
			Wall A, B;
			if (TraceHull(w, at, at, mins, maxs, tr) && !TrickCore::StartSolid(tr) && wall(c.NAx, c.NAy, c.NBx, c.NBy, A) && wall(c.NBx, c.NBy, c.NAx, c.NAy, B))
				out.push_back(corner(A, B));
		}
	}

	bool SameState(const Body& a, const Body& b)
	{
		return std::fabs(a.P.Origin.x - b.P.Origin.x) < 1e-4f && std::fabs(a.P.Origin.y - b.P.Origin.y) < 1e-4f && a.P.Origin.z == b.P.Origin.z &&
			std::fabs(a.P.Velocity.x - b.P.Velocity.x) < 1e-2f && std::fabs(a.P.Velocity.y - b.P.Velocity.y) < 1e-2f;
	}
}

namespace CornerStuck
{
	float EdgeDist(const Vector3D& o, const Corner& c)
	{
		return std::hypot(o.x + c.Vx - c.P.x, o.y + c.Vy - c.P.y);
	}

	bool Held(const Body& b, const TickRec& r)
	{
		return r.Ok && !r.Ended && r.Origin.z == b.P.Origin.z && std::hypot(r.Origin.x - b.P.Origin.x, r.Origin.y - b.P.Origin.y) < 0.01f;
	}

	int Slips::Find(float x, float y) const
	{
		for (int i = 0; i < (std::min)(Count, 8); ++i)
			if (std::fabs(Places[i].X - x) < 1.f / 1024.f && std::fabs(Places[i].Y - y) < 1.f / 1024.f)
				return i;
		return -1;
	}

	void Slips::Note(const Vector3D& at, bool held)
	{
		if (held)
		{
			++Row;
			HeldX = at.x;
			HeldY = at.y;
			return;
		}
		if (Row > 0 && Row < 16)
		{
			int i = Find(HeldX, HeldY);
			if (i < 0)
			{
				i = Count++ % 8;
				Places[i] = { HeldX, HeldY, 0 };
			}
			++Places[i].Times;
		}
		Row = 0;
	}

	bool Slips::Bad(const Vector3D& at) const
	{
		const int i = Find(at.x, at.y);
		return i >= 0 && Places[i].Times >= 2;
	}

	Brake::Brake(const World& w, bool ducked)
		: Full((ducked ? w.Rules.MaxSpeed * DUCK_WISH : w.Rules.MaxSpeed) * w.Rules.AirAccelerate / 64.f), Fall(w.Rules.Gravity / 64.f)
	{
	}

	bool InnerHolds(const World& w, bool ducked, float cosine)
	{
		const float press = (std::min)(0.5f * Brake(w, ducked).Full, w.Rules.AirWishSpeed), fall = w.Rules.Gravity / 128.f;
		return press * press * 0.5f * cosine * (1.f - cosine) > 1.05f * fall * fall;
	}

	float Brake::Run(float& speed, float& vz, float most) const
	{
		float gone = 0.f;
		for (int tick = 0; tick < 128 && speed > 0.f && Full > 0.f; ++tick)
		{
			const float b = Step(vz), next = (std::max)(0.f, speed - b), go = (speed * speed - next * next) / (128.f * b);
			if (gone + go >= most)
			{
				speed = std::sqrt((std::max)(0.f, speed * speed - 128.f * b * (most - gone)));
				return most;
			}
			gone += go;
			speed = next;
			vz -= Fall;
		}
		return gone;
	}

	void AddWallEdges(const Vector3D c[3], const Vector3D* inside, std::vector<WallEdge>& out)
	{
		Vector3D n = PhysicsMesh::Cross(PhysicsMesh::Sub(c[1], c[0]), PhysicsMesh::Sub(c[2], c[0]));
		const float len = PhysicsMesh::Length(n);
		if (!(len > 0.001f) || std::fabs(n.z / len) > VERTICAL_NZ)
			return;
		if (inside && PhysicsMesh::Dot(n, PhysicsMesh::Sub(*inside, c[0])) > 0.f)
			n = Vector3D(-n.x, -n.y, -n.z);
		const float flat = std::hypot(n.x, n.y);
		for (int i = 0; i < 3; ++i)
		{
			const Vector3D& a = c[i];
			const Vector3D& e = c[(i + 1) % 3];
			if (std::fabs(a.x - e.x) > SAME_XY || std::fabs(a.y - e.y) > SAME_XY || std::fabs(a.z - e.z) < MIN_EDGE)
				continue;
			out.push_back({ a.x, a.y, (std::min)(a.z, e.z), (std::max)(a.z, e.z), n.x / flat, n.y / flat, (c[0].x + c[1].x + c[2].x) / 3.f, (c[0].y + c[1].y + c[2].y) / 3.f, inside != nullptr });
		}
	}

	bool FindCorners(const World& w, const Body& b, float reach, std::vector<Corner>& out, int& edgesRead)
	{
		out.clear();
		const Vector3D& o = b.P.Origin;
		const float half = w.HullHalf, h = b.P.Ducked ? 54.f : w.Rules.Maxs.z;
		const Vector3D lo(o.x - half - reach, o.y - half - reach, o.z - 64.f), hi(o.x + half + reach, o.y + half + reach, o.z + h + 8.f);
		std::vector<WallEdge> edges;
		if (!MapEdges(lo, hi, edges))
		{
			// the map file is not decoded: only the meshes the probes happen to hit (lab 12-15: 31 % of places next to a mesh corner see nothing,
			// convex hulls never: live de_nuke pillar 1408 -800 unseen from inside its pocket)
			std::vector<std::array<Vector3D, 3>> list;
			bool nonMesh = false;
			if (!QueryTris(w, lo, hi, list, nonMesh))
				return false;
			for (const auto& t : list)
				AddWallEdges(t.data(), nullptr, edges);
			// QueryTris probes from the box's middle: the hull swept flat out to the reach finds the walls around it
			uintptr_t seen[8] = {};
			for (int i = 0; i < 8; ++i)
			{
				const float a = 0.7853982f * i;
				CGameTrace tr{};
				if (!TraceHull(w, o, Vector3D(o.x + std::cos(a) * reach, o.y + std::sin(a) * reach, o.z), Vector3D(-half, -half, 0.f), Vector3D(half, half, h), tr) || !(tr.Fraction < 1.f) ||
					TrickCore::StartSolid(tr))
					continue;
				const uintptr_t mesh = PhysicsMesh::MeshOf(tr);
				if (!mesh || std::find(std::begin(seen), std::end(seen), mesh) != std::end(seen))
					continue;
				seen[i] = mesh;
				PhysicsMesh::ForTriangles(mesh, lo, hi, [&](int, const Vector3D c[3]) -> bool
					{
						AddWallEdges(c, nullptr, edges);
						return true;
					});
			}
		}
		edgesRead = static_cast<int>(edges.size());

		std::map<std::pair<long, long>, std::vector<const WallEdge*>> cols;
		for (const WallEdge& e : edges)
			cols[{ std::lround(e.X * 16.f), std::lround(e.Y * 16.f) }].push_back(&e);

		// two faces on one vertical edge, both at the hull's height, each one's middle behind the other's plane (outer corner)
		struct Pair
		{
			Corner C;
			float From, To;                  // the height the two faces and the hull share
			size_t Column;
			float Bend;
		};
		std::vector<Pair> pairs;
		size_t column = 0;
		for (const auto& [key, col] : cols)
		{
			const size_t first = pairs.size();
			++column;
			for (size_t i = 0; i < col.size(); ++i)
				for (size_t j = i + 1; j < col.size(); ++j)
				{
					const WallEdge& A = *col[i];
					const WallEdge& B = *col[j];
					const float bend = A.Nx * B.Nx + A.Ny * B.Ny, from = (std::max)({ A.Z0, B.Z0, o.z }), to = (std::min)({ A.Z1, B.Z1, o.z + h });
					if (!(bend < FACES_APART) || !(bend > -FACES_APART) || to - from < MIN_OVERLAP ||
						!((A.MidX - A.X) * B.Nx + (A.MidY - A.Y) * B.Ny < 0.f && (B.MidX - A.X) * A.Nx + (B.MidY - A.Y) * A.Ny < 0.f))
						continue;
					const float zlo = (std::max)(A.Z0, B.Z0), zhi = (std::min)(A.Z1, B.Z1);
					const auto same = [](float ax, float ay, float bx, float by) { return ax * bx + ay * by > 0.999f; };
					const auto known = std::find_if(pairs.begin() + first, pairs.end(), [&](const Pair& p)
						{
							return (same(p.C.NAx, p.C.NAy, A.Nx, A.Ny) && same(p.C.NBx, p.C.NBy, B.Nx, B.Ny)) || (same(p.C.NAx, p.C.NAy, B.Nx, B.Ny) && same(p.C.NBx, p.C.NBy, A.Nx, A.Ny));
						});
					if (known != pairs.end())
					{
						known->C.ZLo = known->C.P.z = (std::min)(known->C.ZLo, zlo);
						known->C.ZHi = (std::max)(known->C.ZHi, zhi);
						if (to - from > known->To - known->From)
						{
							known->From = from;
							known->To = to;
						}
						continue;
					}
					const float bl = std::hypot(A.Nx + B.Nx, A.Ny + B.Ny);
					Corner c;
					c.P = Vector3D(A.X, A.Y, zlo);
					c.NAx = A.Nx; c.NAy = A.Ny;
					c.NBx = B.Nx; c.NBy = B.Ny;
					c.ZLo = zlo; c.ZHi = zhi;
					c.Convex = A.Convex && B.Convex;
					c.Bx = (A.Nx + B.Nx) / bl;
					c.By = (A.Ny + B.Ny) / bl;
					c.Vx = c.Bx > 0.f ? -half : half;
					c.Vy = c.By > 0.f ? -half : half;
					c.Dist = EdgeDist(o, c);
					if (c.Dist <= reach)
						pairs.push_back({ c, from, to, column, bend });
				}
		}
		std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) { return x.C.Dist < y.C.Dist || (x.C.Dist == y.C.Dist && x.Bend < y.Bend); });

		// a small box from here to there: free the whole way
		const auto clear = [&](const Vector3D& from, const Vector3D& to)
			{
				CGameTrace tr{};
				return TraceHull(w, from, to, Vector3D(-0.25f, -0.25f, -0.25f), Vector3D(0.25f, 0.25f, 0.25f), tr) && !TrickCore::StartSolid(tr) && !(tr.Fraction < 1.f);
			};
		std::vector<size_t> taken;
		int tested = 0, open = 0;
		for (Pair& p : pairs)
		{
			if (open >= MAX_CORNERS || tested >= MAX_TESTED)
				break;
			if (std::find(taken.begin(), taken.end(), p.Column) != taken.end())
				continue;
			++tested;
			// a real one at the middle of the shared height: solid at the edge, free from just outside it to in front of both faces (a block flush
			// with one of them makes it a flat wall). Sweeps, and the box on the edge: map meshes are shells, a box inside one touches nothing.
			// 0.25 u along the faces (lab 12-15, 124 corners that catch / 34 that never do: kept 97 / 29 %; 3 u 79 / 26 %: door frames, 2 u
			// steps gone; the hull itself 0.5 u over each face 71 / 5 %)
			Corner& c = p.C;
			const float z = 0.5f * (p.From + p.To), off = (std::min)(0.7f / (c.Bx * c.NAx + c.By * c.NAy), 3.f);
			const float sa = c.NBx * -c.NAy + c.NBy * c.NAx > 0.f ? -0.25f : 0.25f, sb = c.NAx * -c.NBy + c.NAy * c.NBx > 0.f ? -0.25f : 0.25f;  // away from the edge
			const Vector3D edge(c.P.x - c.Bx * 0.1f, c.P.y - c.By * 0.1f, z), outside(c.P.x + c.Bx * off, c.P.y + c.By * off, z);
			if (clear(edge, edge) || !clear(outside, Vector3D(c.P.x + c.NAx - c.NAy * sa, c.P.y + c.NAy + c.NAx * sa, z)) ||
				!clear(outside, Vector3D(c.P.x + c.NBx - c.NBy * sb, c.P.y + c.NBy + c.NBx * sb, z)))
				continue;
			// the pocket itself open: the hull with its edge on the corner, 0.05 u out, over the height it shares with the corner; shut = sorted
			// last. Not dropped: a real corner shut at this height opens lower (lab: dropping lost 4 catches)
			const Vector3D at(c.P.x - c.Vx + c.Bx * 0.05f, c.P.y - c.Vy + c.By * 0.05f, p.From);
			CGameTrace pt{};
			c.Blocked = !TraceHull(w, at, at, Vector3D(-half, -half, 0.f), Vector3D(half, half, p.To - p.From), pt) || TrickCore::StartSolid(pt);
			open += !c.Blocked;
			taken.push_back(p.Column);
			out.push_back(c);
		}
		FindInner(w, b, reach, out);
		std::sort(out.begin(), out.end(), [](const Corner& a, const Corner& c) { return a.Blocked != c.Blocked ? c.Blocked : a.Dist < c.Dist; });
		return !out.empty();
	}

	bool Search(const World& w, const Body& b, const Corner& c, const Hint& hint, float snapRange, double untilMs, Found& out, float riseRange)
	{
		out = Found{};
		const float toward = std::atan2(-c.By, -c.Bx) * 57.29577951f;
		const bool duck = b.P.Ducked;
		// "does it hold" needs no end: most presses fail at their first sweep (1 trace instead of ~4)
		World probe = w;
		probe.Rules.HoldOnly = true;

		// the bend's points for both faces, as places of the hull's edge next to the corner's
		static_assert(std::size(AIMS) == std::size(AIMS_SLOW) && std::size(AIMS) == std::size(AIMS_SHALLOW) && std::size(AIMS) == std::size(AIMS_CONVEX) && std::size(AIMS) == std::size(AIMS_INNER));
		constexpr int AIM_N = 2 * static_cast<int>(std::size(AIMS));
		const float bend = c.NAx * c.NBx + c.NAy * c.NBy;
		const bool slow = std::fabs(b.P.Velocity.z) < SLOW_FALL;
		const auto& points = c.Inner ? AIMS_INNER : c.Convex ? AIMS_CONVEX : bend > 0.61f && bend < 0.86f ? AIMS_SHALLOW : slow ? AIMS_SLOW : AIMS;
		const auto bad = [&](const Vector3D& o) { return slow && hint.Slipped && hint.Slipped->Bad(o); };
		float aimX[AIM_N], aimY[AIM_N];
		for (int i = 0; i < AIM_N; ++i)
		{
			const bool onB = i & 1;
			const float nx = onB ? c.NBx : c.NAx, ny = onB ? c.NBy : c.NAy, ox = onB ? c.NAx : c.NBx, oy = onB ? c.NAy : c.NBy;
			if (c.Inner)
			{
				const float det = (nx * oy - ny * ox) * 256.f;
				aimX[i] = (points[i / 2][0] * oy - points[i / 2][1] * ny) / det;
				aimY[i] = (points[i / 2][1] * nx - points[i / 2][0] * ox) / det;
				continue;
			}
			const float side = ox * -ny + oy * nx < 0.f ? -1.f : 1.f;  // along the face, off its end
			aimX[i] = (points[i / 2][0] * nx - points[i / 2][1] * ny * side) / 256.f;
			aimY[i] = (points[i / 2][0] * ny + points[i / 2][1] * nx * side) / 256.f;
		}
		const auto aimDist = [&](const Vector3D& o)
			{
				float d = FLT_MAX;
				for (int i = 0; i < AIM_N; ++i)
					d = (std::min)(d, std::hypot(o.x + c.Vx - c.P.x - aimX[i], o.y + c.Vy - c.P.y - aimY[i]));
				return d;
			};

		// rising: the steer's reach is the wider riseRange, the pocket wanted before the apex (lab jump 16 u at range 10: 26.4 -> 33.9 %).
		// Steer option: + how far the closing speed carries under full brake, the brake must start that far out (lab side 48 u back,
		// 150-450 u/s, range 10, 6 ms: touching the face 30.7 -> 65.6 %, 4 u off it 16.1 -> 66.2 %)
		const Brake air(w, duck);
		const float brake = air.Step(b.P.Velocity.z);
		const float tx = c.P.x - (b.P.Origin.x + c.Vx), ty = c.P.y - (b.P.Origin.y + c.Vy);
		const float tl = std::hypot(tx, ty), vc = tl > 1e-3f ? (tx * b.P.Velocity.x + ty * b.P.Velocity.y) / tl : 0.f;
		const float plainRange = b.P.Velocity.z > 0.f ? (std::max)(snapRange, riseRange) : snapRange;
		float range = plainRange + (riseRange > 0.f && vc > 0.f ? air.Stop(vc, b.P.Velocity.z) : 0.f);
		if (riseRange > 0.f && hint.Valid && std::fabs(hint.KeptX - c.P.x) < 0.1f && std::fabs(hint.KeptY - c.P.y) < 0.1f)
			range = (std::max)(range, KEEP_RANGE + air.Stop(std::hypot(b.P.Velocity.x, b.P.Velocity.y), b.P.Velocity.z));
		out.Range = range;
		// the press fan also out of the steer's reach: only when one tick can carry the hull to the corner (flat speed + 30 u/s of air accel)
		// and it moves there or is in the plain reach
		const float carry = (std::hypot(b.P.Velocity.x, b.P.Velocity.y) + 30.f) / 64.f + TOUCH;
		const bool closing = c.Dist < carry && (tx * b.P.Velocity.x + ty * b.P.Velocity.y > 0.f || c.Dist < plainRange);

		// one press that holds: the cmd's plan. Depth = ticks the same press keeps the hull held from here, up to HOLD_DEPTH; the deepest
		// wins, a full one ends the search (user 12-14 "hold longer once stuck": live chains of 1..10 cmd hangs, the pick held a tick
		// or two, then the hull slipped / drifted out of its cell)
		int bestDepth = 0;
		const auto consider = [&](float yaw, int cut) -> bool
			{
				const LegSurf::Plan p = Press(yaw, duck, cut);
				Body cur = b, next;
				TickRec first;
				int n = 0;
				for (; n < HOLD_DEPTH; ++n)
				{
					const TickRec r = SimPlan(probe, cur, p, &next);
					++out.Sims;
					if (!Held(cur, r))
						break;
					if (n == 0)
						first = r;
					cur = next;
				}
				if (n > bestDepth)
				{
					bestDepth = n;
					out.Type = Kind::Hold;
					out.P = p;
					out.Pred = first;
					out.Dist = 0.f;
					out.Look = out.Ahead = 0;
					out.Window = 1;
					out.WindowLo = out.WindowHi = p.Yaw0;
				}
				return n >= HOLD_DEPTH;
			};

		// can a press from there end in a lock at all: it runs into the 1/32 u skin of the face it is in front of within its first 1/32 u
		// (lab 12-19: 57 % of the presses do not, 2 % of the locks)
		const float halfPress = 0.5f * Brake(w, duck).Full;
		const auto canLock = [&](const Body& at, float yaw)
			{
				if (c.Inner)
					return true;
				const Vector3D& v = at.P.Velocity;
				const float cs = std::cos(yaw * 0.017453292f), sn = std::sin(yaw * 0.017453292f);
				const float add = std::clamp(w.Rules.AirWishSpeed - (v.x * cs + v.y * sn), 0.f, halfPress);
				const float vx = v.x + cs * add, vy = v.y + sn * add, vz = v.z - w.Rules.Gravity / 128.f;
				const float ex = at.P.Origin.x + c.Vx - c.P.x, ey = at.P.Origin.y + c.Vy - c.P.y;
				const float ga = ex * c.NAx + ey * c.NAy, gb = ex * c.NBx + ey * c.NBy, va = vx * c.NAx + vy * c.NAy, vb = vx * c.NBx + vy * c.NBy;
				if ((ga > gb ? va : vb) >= 0.f)
					return false;
				constexpr float SKIN = 8.2f / 256.f;
				const float t = (std::min)(1.f / 64.f, 1.f / 32.f / std::sqrt(vx * vx + vy * vy + vz * vz));
				return (ga < SKIN || ga + va * t < SKIN) && (gb < SKIN || gb + vb * t < SKIN);
			};
		// the n-th yaw out from the middle one, 1 deg apart: 0, +1, -1, +2 ..
		const auto outward = [](int n) { return static_cast<float>((n & 1) ? (n + 1) / 2 : -(n / 2)); };

		// a held tick leaves speed 0: from there the place holds on or not, whatever press got it. Ticks it goes on, any yaw each.
		// Caught rising, the jump's apex step is still to come: the game splits the next tick's move (AirModel::Tick), no press holds in it. Live
		// 12-18 every catch on the way up let go after 1 cmd (lab: 1619 of 1626). One tick without a key takes it, 0.1 u down, then it is like any other
		LegSurf::Plan coastPlan = Press(0.f, duck, 0);
		coastPlan.Fwd0 = false;
		const auto lasts = [&](Body at, float yaw)
			{
				if (at.P.ApexPending)
				{
					Body next;
					const TickRec r = SimPlan(w, at, coastPlan, &next);
					++out.Sims;
					if (!r.Ok || r.Ended)
						return false;
					at = next;
				}
				const auto stays = [&](float y)
					{
						if (!canLock(at, y))
							return false;
						Body next;
						++out.Sims;
						if (!Held(at, SimPlan(probe, at, Press(y, duck, 0), &next)))
							return false;
						at = next;
						yaw = y;
						return true;
					};
				for (int n = 0; n < LAST; ++n)
				{
					const float last = yaw;
					bool on = stays(last);
					for (int k = 1; k <= 2 * NEAR_YAWS && !on && !Late(untilMs); ++k)
						on = stays(last + outward(k));
					for (int k = 0; k < YAWS && !on && !Late(untilMs); ++k)
						on = stays(toward - 90.f + YAW_STEP * k);
					if (!on)
						return false;
				}
				return true;
			};
		const bool rising = b.P.Velocity.z > 0.f;
		// rising, a lock that does not last costs the rest of the jump (live 12-18: 1 cmd held, then down to the floor): the search does not go for
		// one. One the fan finds where the hull is anyway is taken, the slow fall after it finds the next

		// caught on the way up last cmd: the tick without a key
		if (hint.Valid && hint.Held && b.P.ApexPending && !rising && c.Dist < TOUCH && lasts(b, hint.P.Yaw0))
		{
			out.Type = Kind::Commit;
			out.P = coastPlan;
			out.Pred = SimPlan(w, b, coastPlan);
			out.Dist = c.Dist;
			out.Look = 2;
			out.Ahead = 1;
			return true;
		}

		// held last cmd: the same press (HOLD_DEPTH sims while the hull hangs), else the window moved a little with the speed the held
		// tick left: out from the last yaw half a degree at a time, both press kinds (lab: flickers 381 -> 221, catches 16.5 -> 25.9 %)
		if (hint.Valid && hint.Held && c.Dist < TOUCH)
		{
			if (consider(hint.P.Yaw0, hint.P.Type == 2 ? hint.P.N : 0))
				return true;
			for (int i = 1; i <= 12 && !out.OutOfTime; ++i)
				for (int sgn = -1; sgn <= 1 && !out.OutOfTime; sgn += 2)
					for (int cut = 0; cut <= 1; ++cut)
					{
						if (Late(untilMs))
						{
							out.OutOfTime = true;
							break;
						}
						if (consider(hint.P.Yaw0 + sgn * 0.5f * i, cut))
							return true;
					}
			if (bestDepth > 0 && out.OutOfTime)
				return true;
		}

		// the steer aims where a full air brake after the press stops the hull, not where the press ends (live 12-14: 250+ u/s side
		// approaches flew past a 10 u steer). Near the corner the plain stop point (speed left = no hold); further out the stop line
		// meets the corner's faces (planes through its edge, solid behind both): the speed into a face dies there, the rest slides on
		// (plain stop point everywhere: fast runs straight in braked instead of hitting the faces, lab 37.6 -> 19.5 %)
		const auto stopDist = [&](const Vector3D& o, float vx, float vy, float vz)
			{
				if (c.Dist < STOP_NEAR)
				{
					const float sp = std::hypot(vx, vy), k = sp > 1e-3f ? air.Stop(sp, vz) / sp : 0.f;
					return EdgeDist(Vector3D(o.x + vx * k, o.y + vy * k, o.z), c);
				}
				float px = o.x + c.Vx - c.P.x, py = o.y + c.Vy - c.P.y;
				for (int leg = 0, last = -1; leg < 3; ++leg)
				{
					const float sp = std::hypot(vx, vy);
					if (!(sp > 1e-3f))
						break;
					const float ux = vx / sp, uy = vy / sp;
					float hit = air.Stop(sp, vz);
					int face = -1;
					for (int f = 0; f < 2; ++f)
					{
						const float nx = f ? c.NBx : c.NAx, ny = f ? c.NBy : c.NAy, ox = f ? c.NAx : c.NBx, oy = f ? c.NAy : c.NBy;
						const float d0 = px * nx + py * ny, dv = ux * nx + uy * ny;
						if (f == last || d0 < 0.f || !(dv < 0.f))
							continue;
						const float t = -d0 / dv;
						if (t < hit && ((px + ux * t) * ox + (py + uy * t) * oy < 0.f) != c.Inner)   // inside: each wall is in front of the other one
						{
							hit = t;
							face = f;
						}
					}
					px += ux * hit;
					py += uy * hit;
					if (face < 0)
						break;
					last = face;
					float left = sp;
					air.Run(left, vz, hit);
					const float nx = face ? c.NBx : c.NAx, ny = face ? c.NBy : c.NAy, un = ux * nx + uy * ny;
					vx = (ux - un * nx) * left;
					vy = (uy - un * ny) * left;
				}
				return std::hypot(px, py);
			};

		// out of hold, commit and steer reach: nothing below can pick a press (a far corner the speed reach found costs no fan)
		if (c.Dist >= TOUCH && !closing && !(c.Dist < range))
			return false;

		const auto coastDist = [&](const Body& at)
			{
				LegSurf::Plan coast = Press(0.f, duck, 0);
				coast.Fwd0 = false;
				const TickRec r = SimPlan(w, at, coast);
				++out.Sims;
				return r.Ok && !r.Ended ? aimDist(r.Origin) : 1.f;
			};

		// out of the glue zone the fan goes all the way round: past the corner along a face the brake / the way back is up to 135 deg off
		// "toward" (lab 12-15: 5 ticks on the fan's edge, sliding on). One coast there instead of the 1/64 presses
		const bool away = c.Dist >= GLUE_NEAR;
		const float step = away ? 360.f / YAWS : YAW_STEP;
		const auto yawAt = [&](int k) { return toward + step * static_cast<float>(k - YAWS / 2); };
		const auto yaws = [&](int cut) { return away && cut ? 1 : YAWS; };

		// a press that leaves the hull hanging where it is, off the corner's edge: never the steer's pick (it would hang there for good)
		const auto pinned = [&](const Vector3D& o)
			{
				return c.Dist >= TOUCH && o.z == b.P.Origin.z && std::hypot(o.x - b.P.Origin.x, o.y - b.P.Origin.y) < 0.01f;
			};

		// every yaw, whole-tick press then 1/64 press: held ones by kind; each press's end, for the commit look
		bool ok[2][YAWS] = {};
		Body ends[2][YAWS];
		bool alive[2][YAWS] = {};
		float minD = FLT_MAX, snapD = FLT_MAX, snapZ = -FLT_MAX, snapEnd = 0.f;
		float snapYaw = 0.f;
		int snapCut = 0;
		for (int cut = 0; cut <= 1 && !out.OutOfTime; ++cut)
			for (int k = 0; k < yaws(cut); ++k)
			{
				if (Late(untilMs))
				{
					out.OutOfTime = true;
					break;
				}
				const LegSurf::Plan p = Press(yawAt(k), duck, cut);
				const TickRec r = SimPlan(w, b, p, &ends[cut][k]);
				++out.Sims;
				if (!r.Ok || r.Ended)
					continue;
				alive[cut][k] = true;
				ok[cut][k] = Held(b, r);
				const float end = EdgeDist(r.Origin, c);
				minD = (std::min)(minD, end);
				if (pinned(r.Origin))
					continue;
				// near the corner the steer's score is how far from AIMS the end + a coast tick after it put the hull (speed left over drifts it
				// out again). The coast tick already charges that speed: stop point + coast counted it twice
				float d = c.Dist < GLUE_NEAR ? aimDist(r.Origin) : stopDist(r.Origin, r.Vx, r.Vy, r.Vz);
				if (c.Dist < GLUE_NEAR && d <= snapD + 1e-4f)
					d += coastDist(ends[cut][k]);
				if (d < snapD - 1e-4f || (std::fabs(d - snapD) <= 1e-4f && r.Origin.z > snapZ))
				{
					snapD = d;
					snapEnd = end;
					snapZ = r.Origin.z;
					snapYaw = yawAt(k);
					snapCut = cut;
				}
			}

		// hold: the fan's holding yaws (whole-tick press first), each run from its middle out (margin both ways for the game's own
		// bits; an even run's middle falls between two yaws that hold); the deepest
		int winLen = 0;
		float winLo = 0.f, winHi = 0.f;
		for (int cut = 0; cut <= 1 && c.Dist < TOUCH; ++cut)
			for (int at = 0; at < YAWS;)
			{
				if (!ok[cut][at])
				{
					++at;
					continue;
				}
				int len = 0;
				while (at + len < YAWS && ok[cut][at + len])
					++len;
				const float lo = toward - 90.f + YAW_STEP * at, hi = lo + YAW_STEP * (len - 1);
				if (len > winLen)
				{
					winLen = len;
					winLo = Norm180(lo);
					winHi = Norm180(hi);
				}
				bool full = (len & 1) == 0 && consider(0.5f * (lo + hi), cut);
				for (int i = 0; i < len && !full; ++i)
				{
					const int k = at + len / 2 + ((i & 1) ? (i + 1) / 2 : -(i / 2));
					full = k >= at && k < at + len && consider(toward - 90.f + YAW_STEP * k, cut);
				}
				if (full)
				{
					out.Window = len;
					out.WindowLo = Norm180(lo);
					out.WindowHi = Norm180(hi);
					return true;
				}
				at += len;
			}
		if (bestDepth > 0)
		{
			if (winLen > 0)
			{
				out.Window = winLen;
				out.WindowLo = winLo;
				out.WindowHi = winHi;
			}
			if (!bad(b.P.Origin))
				return true;
		}

		// presses solved for AIMS: the speed change that ends this tick there = its yaw and length (N/64 of the tick); the model's miss fed
		// back twice. A face in the way keeps some off: then the steer swings the hull round its end first
		Body aimed[AIM_N];
		float aimedYaw[AIM_N];
		int aimedN[AIM_N], nAimed = 0;
		for (int i = 0; i < AIM_N && c.Dist < GLUE_NEAR && brake > 0.f && !out.OutOfTime; ++i)
		{
			const float wantX = c.P.x - c.Vx + aimX[i], wantY = c.P.y - c.Vy + aimY[i];
			float goX = wantX, goY = wantY, best = FLT_MAX;
			for (int pass = 0; pass < 3 && best > 1.f / 512.f; ++pass)
			{
				if (Late(untilMs))
				{
					out.OutOfTime = true;
					break;
				}
				// the press builds the speed up over its length: that part of the tick moves at half of it
				float dx = 0.f, dy = 0.f, share = 1.f;
				for (int k = 0; k < 3; ++k)
				{
					dx = ((goX - b.P.Origin.x) * 64.f - b.P.Velocity.x) / share;
					dy = ((goY - b.P.Origin.y) * 64.f - b.P.Velocity.y) / share;
					share = 1.f - 0.5f * (std::min)(1.f, std::hypot(dx, dy) / brake);
				}
				const int n = std::clamp(static_cast<int>(std::lround(64.f * std::hypot(dx, dy) / brake)), 1, 64) % 64;  // 0 = whole tick
				const float yaw = std::atan2(dy, dx) * 57.29577951f;
				Body next;
				const TickRec r = SimPlan(w, b, Press(yaw, duck, n), &next);
				++out.Sims;
				if (!r.Ok || r.Ended)
					break;
				const float ex = wantX - r.Origin.x, ey = wantY - r.Origin.y;
				if (std::hypot(ex, ey) < best)
				{
					best = std::hypot(ex, ey);
					aimed[nAimed] = next;
					aimedYaw[nAimed] = yaw;
					aimedN[nAimed] = n;
				}
				goX += ex;
				goY += ey;
			}
			if (!(best < FLT_MAX))
				continue;
			const float d = aimDist(aimed[nAimed].P.Origin) + coastDist(aimed[nAimed]);
			if (d < snapD - 1e-4f && !pinned(aimed[nAimed].P.Origin))
			{
				snapD = d;
				snapEnd = EdgeDist(aimed[nAimed].P.Origin, c);
				snapYaw = aimedYaw[nAimed];
				snapCut = aimedN[nAimed];
			}
			++nAimed;
		}

		// the press that ends this tick near a place in the pocket (one solve, no correction)
		const auto pressTo = [&](float x, float y, LegSurf::Plan& p, TickRec& r, Body& next)
			{
				float dx = 0.f, dy = 0.f, share = 1.f;
				for (int k = 0; k < 3; ++k)
				{
					dx = ((x - b.P.Origin.x) * 64.f - b.P.Velocity.x) / share;
					dy = ((y - b.P.Origin.y) * 64.f - b.P.Velocity.y) / share;
					share = 1.f - 0.5f * (std::min)(1.f, std::hypot(dx, dy) / brake);
				}
				const float len = 64.f * std::hypot(dx, dy) / brake;
				if (len > 66.f)
					return false;
				p = Press(std::atan2(dy, dx) * 57.29577951f, duck, std::clamp(static_cast<int>(std::lround(len)), 1, 64) % 64);
				r = SimPlan(w, b, p, &next);
				++out.Sims;
				return r.Ok && !r.Ended && !pinned(r.Origin) && EdgeDist(r.Origin, c) <= TOUCH;
			};

		// round a place that holds but lets go soon: holds come in patches, presses within 1.5 / 256 u and 12 deg of one hold too (40-65 % of the
		// places), one of them may last
		const auto dig = [&](const Vector3D& at, float yaw)
			{
				for (int q = 0; q < DIG_PLACES && brake > 0.f && !Late(untilMs); ++q)
				{
					const float a = 2.3999632f * q, rad = std::sqrt((q + 0.5f) / DIG_PLACES) * 1.5f / 256.f;
					LegSurf::Plan p;
					TickRec r;
					Body next, held;
					if (!pressTo(at.x + rad * std::cos(a), at.y + rad * std::sin(a), p, r, next) || bad(r.Origin))
						continue;
					for (int k = 0; k <= 2 * NEAR_YAWS && !Late(untilMs); ++k)
					{
						const float y = yaw + outward(k);
						if (!canLock(next, y))
							continue;
						++out.Sims;
						if (!Held(next, SimPlan(probe, next, Press(y, duck, 0), &held)))
							continue;
						if (!lasts(held, y))
							break;       // rest there does not depend on the press that got it
						out.Type = Kind::Commit;
						out.P = p;
						out.Pred = r;
						out.Dist = EdgeDist(r.Origin, c);
						out.Look = 2;
						out.Ahead = 1;
						return true;
					}
				}
				return false;
			};

		// commit: one press whose end has a hold after it. The press goes out this cmd only; the next cmd finds the hold. Ends nearest AIMS get
		// the hold fan
		struct End
		{
			float D, Yaw;
			int Cut;
			const Body* At;
		};
		std::vector<End> cands;
		// and presses solved for a grid of places in the pocket (one solve each: near is enough, more places = more locks found)
		std::vector<Body> cells;
		std::vector<std::pair<float, int>> cellPress;
		if (c.Dist < GLUE_NEAR && brake > 0.f && !c.Inner && !out.OutOfTime)
		{
			const float det = (c.NAx * c.NBy - c.NAy * c.NBx) * 256.f;
			for (int i = -8; i <= 12; i += CELL_STEP)
				for (int j = -8; j <= 12; j += CELL_STEP)
				{
					if ((i < 0 && j < 0) || Late(untilMs))
						continue;
					const float ax = (i * c.NBy - j * c.NAy) / det, ay = (j * c.NAx - i * c.NBx) / det;
					if (std::hypot(ax, ay) > TOUCH)
						continue;
					LegSurf::Plan p;
					TickRec r;
					Body next;
					if (!pressTo(c.P.x - c.Vx + ax, c.P.y - c.Vy + ay, p, r, next))
						continue;
					cells.push_back(next);
					cellPress.push_back({ p.Yaw0, p.N });
				}
		}
		for (int cut = 0; cut <= 1; ++cut)
			for (int k = 0; k < yaws(cut); ++k)
				if (alive[cut][k] && EdgeDist(ends[cut][k].P.Origin, c) <= TOUCH)
					cands.push_back({ aimDist(ends[cut][k].P.Origin), yawAt(k), cut, &ends[cut][k] });
		for (int i = 0; i < nAimed; ++i)
			if (EdgeDist(aimed[i].P.Origin, c) <= TOUCH)
				cands.push_back({ aimDist(aimed[i].P.Origin), aimedYaw[i], aimedN[i], &aimed[i] });
		for (size_t i = 0; i < cells.size(); ++i)
			cands.push_back({ aimDist(cells[i].P.Origin), cellPress[i].first, cellPress[i].second, &cells[i] });
		std::sort(cands.begin(), cands.end(), [](const End& x, const End& y) { return x.D < y.D; });

		int looks = 0, digs = 0;
		for (size_t i = 0; i < cands.size() && looks < LOOKS && !out.OutOfTime; ++i)
		{
			const End& e = cands[i];
			if (std::any_of(cands.begin(), cands.begin() + i, [&](const End& x) { return SameState(*x.At, *e.At); }) || bad(e.At->P.Origin))
				continue;
			++looks;
			bool holds = false;
			Body held;
			float heldYaw = 0.f;
			for (int k = 0; k < YAWS && !holds; ++k)
			{
				if (Late(untilMs))
				{
					out.OutOfTime = true;
					break;
				}
				heldYaw = toward - 90.f + YAW_STEP * k;
				if (!canLock(*e.At, heldYaw))
					continue;
				++out.Sims;
				holds = Held(*e.At, SimPlan(probe, *e.At, Press(heldYaw, duck, 0), &held));
			}
			if (!holds)
				continue;
			const bool lasting = lasts(held, heldYaw);
			if (!lasting && digs < DIGS && (++digs, dig(e.At->P.Origin, heldYaw)))
				return true;
			// a short one only to stop a fast fall: falling slowly it just lets go again (lab 12-19: let-goes 1.9 -> 1.4 a run, caught as often)
			if (!lasting && (b.P.Velocity.z > -SHORT_FALL || out.Look > 0))
				continue;
			const LegSurf::Plan p = Press(e.Yaw, duck, e.Cut);
			const TickRec first = SimPlan(w, b, p);
			++out.Sims;
			if (!first.Ok || first.Ended)
				continue;
			out.Type = Kind::Commit;
			out.P = p;
			out.Pred = first;
			out.Dist = EdgeDist(e.At->P.Origin, c);
			out.Look = lasting ? 2 : 1;
			out.Ahead = 1;
			if (lasting)
				break;
		}

		// on the corner already (a press ends on its edge) but no fan yaw holds: windows narrower than 3 deg, 1 deg steps. A hold now beats
		// the commit. After the first looks: before them it ate a slow corner's whole allowance (lab 12-15, 2 ms: 53.6 vs 75.4 % caught)
		if (minD < 0.1f && c.Dist < TOUCH && !bad(b.P.Origin))
		{
			for (int k = 1; k < (YAWS - 1) * 3 && !out.OutOfTime; ++k)
			{
				if (k % 3 == 0)
					continue;
				if (Late(untilMs))
					out.OutOfTime = true;
				else if (canLock(b, toward - 90.f + k) && consider(toward - 90.f + k, 0))
					return true;
			}
			if (bestDepth > 0)
				return true;
		}
		if (out.Look > 0 || bestDepth > 0)
			return true;

		// magnet: the hull's edge within snapRange of the corner's (SNAP: the user brought it there; steer option: wider, rising wider
		// still, + the closing speed's stop distance) -> the press whose stop point is nearest it (the pocket is ~0.05 u: only small steps
		// reach it). Further out the cmd stays the user's
		// not to a Blocked corner (the hull does not fit its pocket at this height: live 12-14 1400 -792, a corner inside a prop, steered
		// into the prop's face 8 u off it for 5 jumps; lab: no catch lost)
		if (!c.Blocked && c.Dist < range && snapD < FLT_MAX)
		{
			const TickRec first = SimPlan(w, b, Press(snapYaw, duck, snapCut));
			++out.Sims;
			if (!first.Ok || first.Ended)
				return false;
			out.Type = Kind::Snap;
			out.P = Press(snapYaw, duck, snapCut);
			out.Pred = first;
			out.Dist = snapEnd;
			return true;
		}
		return false;
	}
}
