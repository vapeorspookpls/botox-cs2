#pragma once

// Corner stuck: hang in the air at a wall's outer corner, mid-wall, no floor under the feet (lab 12-14, docs\corner_stuck.md).
// Hull pressed a whole tick into a convex vertical corner: bump 1 clips on a face, bump 2 meets the corner edge within 1/32 with the
// cast's slanted edge normal, that clip turns the flat speed back and dot(v, primal) <= 0 (client TryPlayerMove 0x1808e9528) zeroes
// the move with its late halves -> the tick ends where it began, v = 0, airborne; same press next tick, same again.

#include "../leg_surf/leg_surf_internal.h"

#include <vector>

namespace CornerStuck
{
	constexpr int YAWS = 61;          // the press yaws tried: "toward the corner" -90 .. +90 every 3 deg (GLUE_NEAR; further out: all round)
	constexpr float YAW_STEP = 3.f;
	// where in the pocket the hull holds, 1/256 u: { gap to one face, past that face's end (- = still over it) }. Lab map 12-15, 2700 falling
	// ticks: these spots hold at 30-80 % of heights, edge on edge (0, 0) at ~0; 98 % of ticks have a holding spot somewhere
	constexpr float AIMS[][2] = { { 3.f, -1.5f }, { 5.f, -1.f }, { 1.5f, -0.5f }, { 3.f, -4.f }, { 2.f, -2.5f } };
	// the fall gone already (slower than SLOW_FALL): the places that hold for long from rest (lab, de_nuke 1024 -1537: 2 / -1 at 30-40 % of heights)
	constexpr float AIMS_SLOW[][2] = { { 2.f, -1.f }, { 4.f, -1.f }, { 3.f, -1.f }, { 2.f, 0.f }, { 4.f, -5.f } };
	constexpr float SLOW_FALL = 40.f;
	// bends of ~30..52 deg (normals' dot 0.61 .. 0.86) hold elsewhere and more seldom (lab, dot 0.73-0.78: 35 -> 175 of 249 caught)
	constexpr float AIMS_SHALLOW[][2] = { { 0.f, 1.f }, { 2.f, -6.f }, { 1.f, -3.f }, { 2.f, -2.f }, { 1.f, -7.f } };
	// corners of convex hulls: the game casts them another way, the hull holds a little off both faces, in a wider place
	constexpr float AIMS_CONVEX[][2] = { { 3.f, 2.f }, { 2.f, 4.f }, { 4.f, 4.f }, { 5.f, 2.f }, { 1.f, 6.f } };
	// inside corners: { gap to one wall, gap to the other } (lab 12-16: 5 / 256 u and more off both walls hold at 99 % of heights)
	constexpr float AIMS_INNER[][2] = { { 6.f, 6.f }, { 8.f, 8.f }, { 6.f, 9.f }, { 7.f, 7.f }, { 9.f, 9.f } };
	constexpr float SNAP = 4.f;       // magnet: hull edge this close to the corner edge -> small steps onto the pocket
	constexpr int LOOKS = 64;         // ends a tick that get the hold fan
	constexpr int DIGS = 3;           // short holds a cmd whose surroundings are searched for a lasting one
	constexpr int DIG_PLACES = 12;
	constexpr int NEAR_YAWS = 12;     // presses this many degrees each side of one that held, 1 deg apart
	constexpr float SHORT_FALL = 35.f;    // a hold that will not last is taken only when falling faster than this
	constexpr int LAST = 4;           // a lock that goes on this many ticks from rest (any yaw each tick) nearly always stays
	constexpr int CELL_STEP = 2;      // 1/256 u: the places in the pocket a press is solved for besides AIMS, -8 .. 12 off each face
	constexpr int HOLD_DEPTH = 8;     // hold pick: ticks the same press must keep holding to end the search (deepest wins)
	constexpr float GLUE_NEAR = 1.f;  // this close presses are solved for AIMS and the steer scores a press by its end + one coast tick after
	constexpr float RISE_RANGE = 20.f; // rising (a jump): the steer reaches this far whatever the steer range
	constexpr float TOUCH = 1.f / 16.f;   // a hold counts only with the hull's edge on the corner's: within this (lab: 30000 held ticks, all < 3/64 u)
	constexpr float KEEP_RANGE = 20.f;    // a corner steered to last cmd: steered to from this far too, + the stop distance (flew past it: back)
	constexpr float STOP_NEAR = 4.f;  // steer aim inside this: the plain stop point (speed left = no hold); outside it slides on the faces

	struct Corner
	{
		Vector3D P;                   // the edge's foot (x, y; z = its lowest)
		float NAx = 0.f, NAy = 0.f;   // the two faces' flat outward normals
		float NBx = 0.f, NBy = 0.f;
		float ZLo = 0.f, ZHi = 0.f;
		float Bx = 0.f, By = 0.f;     // out of the corner (between the normals)
		float Vx = 0.f, Vy = 0.f;     // from the hull's middle to its vertical edge that meets the corner (Inner: to P while it touches both walls)
		float Dist = 0.f;             // hull edge to corner edge (2D) when found
		bool Convex = false;          // of a convex hull (prop, crate, beam), not of a map mesh: holds in other places
		bool Blocked = false;         // the hull does not fit in its pocket at this height (sorted last)
		bool Inner = false;           // the inside of a corner: both walls in front of the hull
	};

	enum class Kind : int { None = 0, Hold = 1, Commit = 2, Snap = 3 };

	// places (this attempt) the hull slipped from after a short hold. Twice from one: the search looks elsewhere while the fall is slow (live
	// 12-15: 10 one-cmd holds in a row; lab: the same press into the same place for a whole second)
	class Slips
	{
	public:
		// after every cmd: where the hull was, held there or not
		void Note(const Vector3D& at, bool held);
		bool Bad(const Vector3D& at) const;
		void Clear() { *this = Slips{}; }

	private:
		struct Place
		{
			float X = 0.f, Y = 0.f;
			int Times = 0;
		};
		int Find(float x, float y) const;
		Place Places[8];
		int Count = 0, Row = 0;       // Row: cmds held now
		float HeldX = 0.f, HeldY = 0.f;
	};

	// the last cmd's press, for the quick hold
	struct Hint
	{
		const Slips* Slipped = nullptr;
		bool Valid = false;
		bool Held = false;            // that press held the hull
		float KeptX = 0.f, KeptY = 0.f;   // the corner it was for
		LegSurf::Plan P;
	};

	struct Found
	{
		Kind Type = Kind::None;
		LegSurf::Plan P;
		LegSurf::TickRec Pred;
		int Window = 0;               // hold: yaws in the longest run that hold
		float WindowLo = 0.f, WindowHi = 0.f;
		float Dist = 0.f;             // commit: hull edge to corner edge where the press ends (2D)
		int Look = 0;                 // commit: 1 = a press holds after it, 2 = and goes on holding
		int Ahead = 0;                // commit: ticks of the press before the hold
		float Range = 0.f;            // steer reach this cmd: range (rising: riseRange if wider) + stop distance of the closing speed
		int Sims = 0;
		bool OutOfTime = false;
	};

	// a vertical edge of a wall triangle: where, its height, the wall's flat outward normal, the triangle's middle, of a convex hull
	struct WallEdge
	{
		float X, Y, Z0, Z1, Nx, Ny, MidX, MidY;
		bool Convex;
	};

	// the vertical edges of one triangle if it is a wall. inside: a point behind the wall (convex hulls), null: the winding tells
	void AddWallEdges(const Vector3D corners[3], const Vector3D* inside, std::vector<WallEdge>& out);

	// the map file's wall edges that meet the box: meshes and convex hulls (props, crates, beams), corner_stuck.cpp. False: not decoded
	bool MapEdges(const Vector3D& lo, const Vector3D& hi, std::vector<WallEdge>& out);

	constexpr int MAX_CORNERS = 6;    // FindCorners: open ones kept, nearest first
	constexpr int MAX_TESTED = 24;    // and candidates traced for it (4 short traces each)

	// the inside of a corner with this cosine between the walls' normals holds from rest: a whole-tick press into both walls is clipped on
	// one, then the other, what is left against the press = vz^2 - press^2 * cos * sin^2(bend / 2), and <= 0 = the game zeroes the tick.
	// At 250 u/s, airaccelerate 12: bends of 35 .. 79 deg. Square ones (90 deg) never: they would need the tick cut into 38+ pieces, the
	// server drops every sub-tick step of a cmd with more than 32 (server 0x180c7d840). Ducked: never
	bool InnerHolds(const LegSurf::World& w, bool ducked, float cosine);

	// the outer corners (two wall faces on one vertical edge, proven by traces) whose hull-side edge is within reach and spans the hull's
	// height, and the inside ones that can still lock at this fall speed: open ones first, nearest first, every cmd anew (lab: keeping the last one lost catches). edgesRead: for the log. False: none
	bool FindCorners(const LegSurf::World& w, const LegSurf::Body& b, float reach, std::vector<Corner>& out, int& edgesRead);

	// the press that holds the hull where it is, the one that keeps holding the most ticks (last cmd's press or one within 6 deg of it, else
	// the fan's holding yaws, else a 1 deg fan; hull's edge on the corner's, TOUCH), else a commit: the press that ends this tick
	// where a hold follows (a lasting one; falling fast a short one too), the ones nearest AIMS first, else within snapRange (riseRange while rising, if wider; steer option: + the
	// closing speed's stop distance; the corner of the last cmd: KEEP_RANGE) the press that brings the hull nearest AIMS / whose full-brake stop point is nearest the corner. False: none (the cmd stays
	// the user's: no steering). untilMs: AirModel::Clock() deadline, 0 = none. riseRange 0 = snapRange always (no steer option)
	bool Search(const LegSurf::World& w, const LegSurf::Body& b, const Corner& c, const Hint& hint, float snapRange, double untilMs, Found& out,
		float riseRange = RISE_RANGE);

	// a full air brake, tick by tick (wish straight back: the 30 u/s air cap never bites): Full u/s a tick, a quarter of it while vz is in
	// 0..140 (the game's surface friction, AirModel FrictionOf): a jump brakes hard to vz 140, then hardly for 11 ticks, then hard again
	struct Brake
	{
		float Full = 0.f, Fall = 12.5f;   // flat speed, vz a tick
		Brake(const LegSurf::World& w, bool ducked);
		float Step(float vz) const { return vz > 0.f && vz <= 140.f ? 0.25f * Full : Full; }
		// how far it carries the hull from this speed and vz, `most` at most: speed and vz = what is left there
		float Run(float& speed, float& vz, float most) const;
		float Stop(float speed, float vz) const { return Run(speed, vz, FLT_MAX); }
	};

	// the hull's vertical edge to the corner's, flat
	float EdgeDist(const Vector3D& origin, const Corner& c);

	// the plan's tick held the hull: no ground, z bit-equal, flat move < 0.01 (speed may be left: the next tick zeroes it again)
	bool Held(const LegSurf::Body& b, const LegSurf::TickRec& r);
}
