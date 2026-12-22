#pragma once

// The lips a head surf holds on: the level lower edges of the walls around the player.
// What holds is the hull's top passing under such an edge while the command goes through the face above it, the same as the
// risebug's slanted edges (wall_edges). Read from the mesh, tried with the game's trace, drawn as lines at the edge itself.

#include "../shared/physics_mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace HeadLips
{
	constexpr float PIECE = 8.f;

	enum State : uint8_t
	{
		Untested,
		No,
		Carries,
		Blocked   // no room for the hull
	};

	struct Lip
	{
		Vector3D A, B;         // the same z
		Vector3D Dir;          // along it
		Vector3D Normal;       // out of the wall, level
		double Face = 0.0;     // Normal . the edge: where the hull's side meets it (a wall leaning back: only at the edge)
		float Lean = 0.f;      // how far the face goes back a unit up (0: a wall)
		bool Top = false;      // a top edge: the face below it, open above (crates, props, wall tops; Interium head lines)
		float Length = 0.f;
		int Pieces = 0;
		std::vector<uint8_t> Standing;
		std::vector<uint8_t> Ducked;
		std::vector<uint8_t> LegStanding; // pixel surf hold at the feet (pixel surf lines)
		std::vector<uint8_t> LegDucked;
		uint64_t Since = 0;    // its first try, ms (0: none yet)
		mutable std::vector<uint8_t> FloorStanding; // a floor under it that a jump goes from (Carries / No)
		mutable std::vector<uint8_t> FloorDucked;

		const std::vector<uint8_t>& States(bool ducked) const { return ducked ? Ducked : Standing; }
		std::vector<uint8_t>& States(bool ducked) { return ducked ? Ducked : Standing; }

		// it holds there, as far as it is known
		bool Good(int piece, bool ducked) const;
		bool Any(bool ducked) const;

		// the good part around a place along it (from >= to: none)
		void Range(double position, bool ducked, double& from, double& to) const;
	};

	// a lip of the wall the player is at
	struct Rail
	{
		const Lip* pLip = nullptr;
		double Inside = 0.0;     // how far the hull's top is above the edge (below 0: under it)
		double Position = 0.0;   // the hull's middle along it
	};

	// once a command: looks for walls and tries their lips. head: how high the head is over the ground (or was, where the player
	// last stood). headWork: run the head surf lip tries / lines (false = pixel surf lines only).
	void Update(const Vector3D& origin, bool onGround, float top, bool headWork = true);
	void Reset();

	// one piece tried now, as long as it takes (up to 180 traces): the hull's top carries on it (pixel finder)
	bool Holds(const Lip& lip, int piece, bool ducked);

	// the wall a trace hit
	void See(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, const Vector3D& origin);

	// lower edges of faces leaning back this far (normal z; playerclip slope of de_nuke A over the pipes: 0.115) are lips too: the
	// edge sticks out, the face above goes back. 0.65 = surf ramps too (de_nuke roller door clip 0.511), under walkable 0.7
	constexpr float MAX_LEAN = 0.65f;
	// hull faces stay at 0.35: each hull triangle is its own wall, 0.65 would add every pipe's 22.5 deg facet (scan cost, no lab)
	constexpr float MAX_LEAN_HULL = 0.35f;

	// the lips of the wall with this normal and face (normal . a point of it), the nearest to the top first
	void Find(float normalX, float normalY, double face, const Vector3D& origin, float top, std::vector<Rail>& rails);

	// a wall with lips as Find takes it: the flat normal, where the hull's middle touches it
	struct Side
	{
		float NormalX = 0.f;
		float NormalY = 0.f;
		double Face = 0.0;
		float Lean = 0.f;      // the lip's face goes back this far a unit up: the hull's top passes the edge's line by that much
	};

	// the walls the hull is next to (a quarter of a unit) with a lip at its top that holds there
	void Near(const Vector3D& origin, float top, std::vector<Side>& sides);

	// the wall with the lip the player's top comes onto next by its fall, from up to COMING_REACH away
	constexpr double COMING_REACH = 12.0;
	bool Coming(const Vector3D& origin, const Vector3D& velocity, float top, float gravity, Side& side);

	// the lines: where a head surf can be held, never lower than the head of the player standing where he last stood. Bright: a
	// jump from there reaches it.
	void Draw();

	// pixel surf lines: the edges the leg surf holds at the feet (same wall scan, own test / budget / style)
	void DrawPixel();

	// precomputed full-map pixel surf lines (cache C:\botox-cs2\maps\<map>.pxlines)
	struct PixelMapStatus
	{
		bool Loaded = false;
		bool Baking = false;
		bool Waiting = false;
		int EdgesDone = 0;
		int EdgesTotal = 0;
		int Lines = 0;
	};
	void RequestPixelBake();
	PixelMapStatus GetPixelMapStatus();
	bool PixelMapActive();      // cache loaded for the current map and map lines enabled
	void EnsureMapCache();      // call on the game thread (loads / invalidates the cache for the current geometry)
	void TickBake();            // call on the game thread (e.g. Movement::Paint): advances an in-progress bake
}

namespace head_continuation
{
// Collect calls this on fresh, untested lips from ONE collision mesh/face.
// Connectivity is required: proximity along an infinite line cannot bridge a gap.
template<class Lip> unsigned stitch(std::vector<Lip>& lips)
{
    constexpr unsigned limit=256;
    if(lips.size()<2||lips.size()>limit)return 0;
    struct Span{double x,y,z,bx,by,nx,ny;unsigned parent,parts;};
    std::array<Span,limit> spans;const auto count=unsigned(lips.size());
    for(unsigned i=0;i<count;++i){const auto& l=lips[i];spans[i]={l.A.x,l.A.y,l.A.z,l.B.x,l.B.y,l.Normal.x,l.Normal.y,i,1};}
    const auto root=[&](unsigned i){while(spans[i].parent!=i)i=spans[i].parent;return i;};
    unsigned joins=0;
    for(unsigned i=0;i<count;++i)for(unsigned j=i+1;j<count;++j)
    {
        auto a=root(i),b=root(j);if(a==b)continue;if(std::abs(lips[a].A.z-lips[a].B.z)>.001||std::abs(lips[b].A.z-lips[b].B.z)>.001)continue;if(a>b)std::swap(a,b);
        auto& s=spans[a];const auto& t=spans[b];
        if(std::abs(s.z-t.z)>.001||s.nx*t.nx+s.ny*t.ny<.999999)continue;
        const double dx=s.bx-s.x,dy=s.by-s.y,length=std::hypot(dx,dy);
        const double tx=t.bx-t.x,ty=t.by-t.y,other=std::hypot(tx,ty);
        if(length<.001||other<.001||std::abs((dx*tx+dy*ty)/(length*other))<.999999)continue;
        const double ux=dx/length,uy=dy/length;
        const double ax=t.x-s.x,ay=t.y-s.y,bx=t.bx-s.x,by=t.by-s.y;
        if(std::abs(ax*uy-ay*ux)>.001||std::abs(bx*uy-by*ux)>.001)continue;
        const double p=ax*ux+ay*uy,q=bx*ux+by*uy;
        const double lo=(std::min)(p,q),hi=(std::max)(p,q);
        if(lo>length+.0001||hi<-.0001)continue;
        const double from=(std::min)(0.,lo),to=(std::max)(length,hi);
        s.bx=s.x+ux*to;s.by=s.y+uy*to;s.x+=ux*from;s.y+=uy*from;
        s.parts+=t.parts;spans[b].parent=a;++joins;
    }
    if(!joins)return 0;
    std::vector<Lip> merged;merged.reserve(count-joins);
    for(unsigned i=0;i<count;++i)if(root(i)==i)
    {
        auto lip=std::move(lips[i]);const auto& s=spans[i];
        if(s.parts>1)
        {
            const double length=std::hypot(s.bx-s.x,s.by-s.y);
            lip.A.x=float(s.x);lip.A.y=float(s.y);lip.A.z=float(s.z);
            lip.B.x=float(s.bx);lip.B.y=float(s.by);lip.B.z=float(s.z);
            lip.Dir.x=float((s.bx-s.x)/length);lip.Dir.y=float((s.by-s.y)/length);lip.Dir.z=0;
            lip.Length=float(length);
            lip.Pieces=std::clamp(int(std::ceil(length/8.)),1,512);
            lip.Standing.assign(lip.Pieces,0);lip.Ducked.assign(lip.Pieces,0);
            lip.FloorStanding.clear();lip.FloorDucked.clear();
        }
        merged.push_back(std::move(lip));
    }
    lips=std::move(merged);return joins;
}

struct Range {double from{},to{};bool valid{};};
// A failed probabilistic catch sample is not a physical endpoint. Keep the
// finite connected mesh span, stopping at actual start-solid observations.
// Every selected command still runs through the existing native catch checks.
template<class Lip> Range travel(const Lip& lip,double position,bool ducked)
{
    Range result;const auto& states=lip.States(ducked);
    if(lip.Pieces<=0||states.size()!=unsigned(lip.Pieces)||!std::isfinite(position))return result;
    int first=std::clamp(int(position/8.),0,lip.Pieces-1),last=first;
    if(states[first]==3){return result;}
    while(first>0&&states[first-1]!=3)--first;
    while(last+1<lip.Pieces&&states[last+1]!=3)++last;
    result.from=first*8.;result.to=last+1==lip.Pieces?lip.Length:(std::min)((last+1)*8.,double(lip.Length));
    result.valid=result.to>result.from;return result;
}
}
